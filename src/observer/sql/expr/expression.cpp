/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Wangyunlai on 2022/07/05.
//

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

#include "sql/expr/expression.h"
#include "sql/expr/tuple.h"
#include "sql/expr/arithmetic_operator.hpp"
#include "sql/expr/expression_iterator.h"
#include "common/defs.h"
#include "common/type/date_type.h"
#include "common/log/log.h"
#include "session/session.h"
#include "storage/trx/trx.h"
#include "sql/parser/select_sql_node_helper.h"
#include "sql/operator/logical_operator.h"
#include "sql/optimizer/logical_plan_generator.h"
#include "sql/optimizer/expression_rewriter.h"
#include "sql/optimizer/physical_plan_generator.h"
#include "sql/operator/physical_operator.h"
#include "sql/stmt/select_stmt.h"
#include "storage/db/db.h"

using namespace std;

thread_local vector<const Tuple *> Expression::correlated_tuples_;

void Expression::push_correlated_tuple(const Tuple *tuple)
{
  if (tuple != nullptr) {
    correlated_tuples_.push_back(tuple);
  }
}

void Expression::pop_correlated_tuple()
{
  if (!correlated_tuples_.empty()) {
    correlated_tuples_.pop_back();
  }
}

const Tuple *Expression::correlated_tuple()
{
  if (correlated_tuples_.empty()) {
    return nullptr;
  }
  return correlated_tuples_.back();
}

const vector<const Tuple *> &Expression::correlated_tuple_stack()
{
  return correlated_tuples_;
}

RC Expression::init(Trx *trx)
{
  RC rc = RC::SUCCESS;
  auto callback = [&](unique_ptr<Expression> &child) -> RC {
    if (child != nullptr) {
      child->set_session(session_);
      return child->init(trx);
    }
    return RC::SUCCESS;
  };
  rc = ExpressionIterator::iterate_child_expr(*this, callback);
  return rc;
}

void Expression::set_session(Session *session)
{
  session_ = session;
  auto callback = [&](unique_ptr<Expression> &child) -> RC {
    if (child != nullptr) {
      child->set_session(session);
    }
    return RC::SUCCESS;
  };
  ExpressionIterator::iterate_child_expr(*this, callback);
}

RC FieldExpr::get_value(const Tuple &tuple, Value &value) const
{
  TupleCellSpec spec(table_name(), field_name());
  RC rc = tuple.find_cell(spec, value);
  if (rc == RC::NOTFOUND) {
    const auto &stack = Expression::correlated_tuple_stack();
    for (auto iter = stack.rbegin(); iter != stack.rend(); ++iter) {
      const Tuple *correlated_tuple = *iter;
      if (correlated_tuple == nullptr) {
        continue;
      }
      rc = correlated_tuple->find_cell(spec, value);
      if (rc != RC::NOTFOUND) {
        break;
      }
    }
  }
  return rc;
}

bool FieldExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != ExprType::FIELD) {
    return false;
  }
  const auto &other_field_expr = static_cast<const FieldExpr &>(other);
  return table_name() == other_field_expr.table_name() && field_name() == other_field_expr.field_name();
}

// TODO: 在进行表达式计算时，`chunk` 包含了所有列，因此可以通过 `field_id` 获取到对应列。
// 后续可以优化成在 `FieldExpr` 中存储 `chunk` 中某列的位置信息。
RC FieldExpr::get_column(Chunk &chunk, Column &column)
{
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
  } else {
    column.reference(chunk.column(field().meta()->field_id()));
  }
  return RC::SUCCESS;
}

bool ValueExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != ExprType::VALUE) {
    return false;
  }
  const auto &other_value_expr = static_cast<const ValueExpr &>(other);
  return value_.compare(other_value_expr.get_value()) == 0;
}

RC ValueExpr::get_value(const Tuple &tuple, Value &value) const
{
  value = value_;
  return RC::SUCCESS;
}

RC ValueExpr::get_column(Chunk &chunk, Column &column)
{
  column.init(value_, chunk.rows());
  return RC::SUCCESS;
}

/////////////////////////////////////////////////////////////////////////////////
CastExpr::CastExpr(unique_ptr<Expression> child, AttrType cast_type) : child_(std::move(child)), cast_type_(cast_type)
{}

CastExpr::~CastExpr() {}

RC CastExpr::cast(const Value &value, Value &cast_value) const
{
  RC rc = RC::SUCCESS;
  if (this->value_type() == value.attr_type()) {
    cast_value = value;
    return rc;
  }
  rc = Value::cast_to(value, cast_type_, cast_value);
  return rc;
}

RC CastExpr::get_value(const Tuple &tuple, Value &result) const
{
  Value value;
  RC rc = child_->get_value(tuple, value);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  return cast(value, result);
}

RC CastExpr::get_column(Chunk &chunk, Column &column)
{
  Column child_column;
  RC rc = child_->get_column(chunk, child_column);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  column.init(cast_type_, child_column.attr_len());
  for (int i = 0; i < child_column.count(); ++i) {
    Value value = child_column.get_value(i);
    Value cast_value;
    rc = cast(value, cast_value);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    column.append_value(cast_value);
  }
  return rc;
}

RC CastExpr::try_get_value(Value &result) const
{
  Value value;
  RC rc = child_->try_get_value(value);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  return cast(value, result);
}

////////////////////////////////////////////////////////////////////////////////

ComparisonExpr::ComparisonExpr(CompOp comp, unique_ptr<Expression> left, unique_ptr<Expression> right)
    : comp_(comp), left_(std::move(left)), right_(std::move(right))
{
}

ComparisonExpr::~ComparisonExpr() {}

RC ComparisonExpr::compare_value(const Value &left, const Value &right, bool &result) const
{
  RC  rc         = RC::SUCCESS;
  int cmp_result = 0;

  if (left.is_null() || right.is_null()) {
    result = false;
    return rc;
  }
  
  auto is_numeric_attr = [](AttrType type) {
    switch (type) {
      case AttrType::INTS:
      case AttrType::FLOATS:
      case AttrType::DATES:
      case AttrType::BOOLEANS: return true;
      default: return false;
    }
  };

  auto numeric_rank = [](AttrType type) {
    switch (type) {
      case AttrType::FLOATS: return 3;
      case AttrType::INTS:
      case AttrType::DATES: return 2;
      case AttrType::BOOLEANS: return 1;
      default: return 0;
    }
  };

  auto cast_and_compare = [&](const Value &value_to_cast,
                              const Value &other_value,
                              bool converted_is_left,
                              AttrType target_type) -> RC {
    Value converted;
    RC    cast_rc = Value::cast_to(value_to_cast, target_type, converted);
    if (OB_FAIL(cast_rc)) {
      return cast_rc;
    }
    cmp_result = converted_is_left ? converted.compare(other_value) : other_value.compare(converted);
    return RC::SUCCESS;
  };

  // 如果两边类型不同，需要进行类型转换
  AttrType left_type  = left.attr_type();
  AttrType right_type = right.attr_type();

  if (left_type == right_type) {
    cmp_result = left.compare(right);
  } else {
    bool numeric_left  = is_numeric_attr(left_type);
    bool numeric_right = is_numeric_attr(right_type);

    if (numeric_left && numeric_right) {
      AttrType target_type = numeric_rank(left_type) >= numeric_rank(right_type) ? left_type : right_type;
      if (target_type == left_type && target_type != right_type) {
        rc = cast_and_compare(right, left, false, left_type);
      } else if (target_type == right_type && target_type != left_type) {
        rc = cast_and_compare(left, right, true, right_type);
      } else {
        rc = cast_and_compare(right, left, false, left_type);
      }

      if (OB_FAIL(rc)) {
        LOG_WARN("failed to cast numeric values for comparison. left type=%d, right type=%d", left_type, right_type);
        return rc;
      }
    } else {
      auto try_cast = [&](const Value &value_to_cast,
                          const Value &other_value,
                          bool convert_left,
                          AttrType target_type,
                          int cast_cost) -> bool {
        if (cast_cost == INT32_MAX) {
          return false;
        }
        if (value_to_cast.attr_type() == AttrType::CHARS || value_to_cast.attr_type() == AttrType::TEXTS) {
          if (cast_cost != 1) {
            return false;
          }
        }
        rc = cast_and_compare(value_to_cast, other_value, convert_left, target_type);
        return rc == RC::SUCCESS;
      };

      bool converted = false;
      int  left_to_right_cost  = DataType::type_instance(left_type)->cast_cost(right_type);
      int  right_to_left_cost  = DataType::type_instance(right_type)->cast_cost(left_type);

      if (right_to_left_cost <= left_to_right_cost && right_to_left_cost != INT32_MAX) {
        converted = try_cast(right, left, false, left_type, right_to_left_cost);
        if (!converted && left_to_right_cost != INT32_MAX) {
          converted = try_cast(left, right, true, right_type, left_to_right_cost);
        }
      } else if (left_to_right_cost != INT32_MAX) {
        converted = try_cast(left, right, true, right_type, left_to_right_cost);
        if (!converted && right_to_left_cost != INT32_MAX) {
          converted = try_cast(right, left, false, left_type, right_to_left_cost);
        }
      }

      if (!converted) {
        LOG_WARN("failed to cast values for comparison. left type=%d, right type=%d", left_type, right_type);
        return RC::UNSUPPORTED;
      }
    }
  }
  
  result = false;
  switch (comp_) {
    case EQUAL_TO: {
      result = (0 == cmp_result);
    } break;
    case LESS_EQUAL: {
      result = (cmp_result <= 0);
    } break;
    case NOT_EQUAL: {
      result = (cmp_result != 0);
    } break;
    case LESS_THAN: {
      result = (cmp_result < 0);
    } break;
    case GREAT_EQUAL: {
      result = (cmp_result >= 0);
    } break;
    case GREAT_THAN: {
      result = (cmp_result > 0);
    } break;
    default: {
      LOG_WARN("unsupported comparison. %d", comp_);
      rc = RC::INTERNAL;
    } break;
  }

  return rc;
}

RC ComparisonExpr::try_get_value(Value &cell) const
{
  if (left_->type() == ExprType::VALUE && right_->type() == ExprType::VALUE) {
    ValueExpr *  left_value_expr  = static_cast<ValueExpr *>(left_.get());
    ValueExpr *  right_value_expr = static_cast<ValueExpr *>(right_.get());
    const Value &left_cell        = left_value_expr->get_value();
    const Value &right_cell       = right_value_expr->get_value();

    bool value = false;
    RC   rc    = compare_value(left_cell, right_cell, value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to compare tuple cells. rc=%s", strrc(rc));
    } else {
      cell.set_boolean(value);
    }
    return rc;
  }

  return RC::INVALID_ARGUMENT;
}

RC ComparisonExpr::get_value(const Tuple &tuple, Value &value) const
{
  Value left_value;
  Value right_value;

  RC rc = left_->get_value(tuple, left_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }
  rc = right_->get_value(tuple, right_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
    return rc;
  }

  bool bool_value = false;

  rc = compare_value(left_value, right_value, bool_value);
  if (rc == RC::SUCCESS) {
    value.set_boolean(bool_value);
  }
  return rc;
}

RC ComparisonExpr::eval(Chunk &chunk, vector<uint8_t> &select)
{
  RC     rc = RC::SUCCESS;
  Column left_column;
  Column right_column;

  rc = left_->get_column(chunk, left_column);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }
  rc = right_->get_column(chunk, right_column);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
    return rc;
  }

  const bool left_const  = left_column.column_type() == Column::Type::CONSTANT_COLUMN;
  const bool right_const = right_column.column_type() == Column::Type::CONSTANT_COLUMN;

  auto row_compare = [&](int rows) -> RC {
    if (rows <= 0) {
      return RC::SUCCESS;
    }
    for (int i = 0; i < rows; ++i) {
      Value left_val  = left_column.get_value(left_const ? 0 : i);
      Value right_val = right_column.get_value(right_const ? 0 : i);
      bool  result    = false;
      RC    rc_cmp    = compare_value(left_val, right_val, result);
      if (rc_cmp != RC::SUCCESS) {
        return rc_cmp;
      }
      select[i] &= result ? 1 : 0;
    }
    return RC::SUCCESS;
  };

  auto need_row_compare = [&]() {
    if (left_column.attr_type() == AttrType::UNDEFINED || right_column.attr_type() == AttrType::UNDEFINED) {
      return true;
    }
    if (is_string_type(left_column.attr_type()) || is_string_type(right_column.attr_type())) {
      return true;
    }
    if (left_column.attr_type() != right_column.attr_type()) {
      return true;
    }
    return false;
  };

  int rows = static_cast<int>(select.size());
  if (rows == 0) {
    rows = std::max(left_column.count(), right_column.count());
  }

  if (need_row_compare()) {
    return row_compare(rows);
  }

  if (left_column.attr_type() == AttrType::INTS) {
    rc = compare_column<int>(left_column, right_column, select);
  } else if (left_column.attr_type() == AttrType::FLOATS) {
    rc = compare_column<float>(left_column, right_column, select);
  } else if (left_column.attr_type() == AttrType::DATES) {
    // DATE类型在内部存储为int（从1970-01-01开始的天数），因此可以像INTS一样比较
    rc = compare_column<int>(left_column, right_column, select);
  } else {
    LOG_WARN("unsupported data type %d", left_column.attr_type());
    return RC::INTERNAL;
  }
  return rc;
}

template <typename T>
RC ComparisonExpr::compare_column(const Column &left, const Column &right, vector<uint8_t> &result) const
{
  RC rc = RC::SUCCESS;

  bool left_const  = left.column_type() == Column::Type::CONSTANT_COLUMN;
  bool right_const = right.column_type() == Column::Type::CONSTANT_COLUMN;
  if (left.has_null() || right.has_null()) {
    int rows = left_const ? right.count() : left.count();
    for (int i = 0; i < rows; i++) {
      Value left_val  = left.get_value(left_const ? 0 : i);
      Value right_val = right.get_value(right_const ? 0 : i);
      bool  cmp_result = false;
      rc = compare_value(left_val, right_val, cmp_result);
      if (rc != RC::SUCCESS) {
        return rc;
      }
      result[i] &= cmp_result ? 1 : 0;
    }
    return RC::SUCCESS;
  }
  if (left_const && right_const) {
    compare_result<T, true, true>((T *)left.data(), (T *)right.data(), left.count(), result, comp_);
  } else if (left_const && !right_const) {
    compare_result<T, true, false>((T *)left.data(), (T *)right.data(), right.count(), result, comp_);
  } else if (!left_const && right_const) {
    compare_result<T, false, true>((T *)left.data(), (T *)right.data(), left.count(), result, comp_);
  } else {
    compare_result<T, false, false>((T *)left.data(), (T *)right.data(), left.count(), result, comp_);
  }
  return rc;
}

NullTestExpr::NullTestExpr(Expression *child, bool negated) : child_(child), negated_(negated) {}

NullTestExpr::NullTestExpr(unique_ptr<Expression> child, bool negated) : child_(std::move(child)), negated_(negated) {}

RC NullTestExpr::get_value(const Tuple &tuple, Value &value) const
{
  Value child_value;
  RC    rc = child_->get_value(tuple, child_value);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  bool is_null = child_value.is_null();
  value.set_boolean(negated_ ? !is_null : is_null);
  return RC::SUCCESS;
}

RC NullTestExpr::get_column(Chunk &chunk, Column &column)
{
  Column child_column;
  RC     rc = child_->get_column(chunk, child_column);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  int row_count = chunk.rows();
  if (row_count == 0) {
    row_count = child_column.count();
  }
  int capacity = std::max(1, row_count);
  if (child_column.column_type() == Column::Type::CONSTANT_COLUMN) {
    Value child_value = child_column.get_value(0);
    Value bool_value;
    bool_value.set_boolean(negated_ ? !child_value.is_null() : child_value.is_null());
    column.init(bool_value, capacity);
    return RC::SUCCESS;
  }
  column.init(AttrType::BOOLEANS, sizeof(int), capacity);
  column.set_column_type(Column::Type::NORMAL_COLUMN);
  for (int i = 0; i < row_count; i++) {
    Value child_value = child_column.get_value(i);
    Value bool_value;
    bool_value.set_boolean(negated_ ? !child_value.is_null() : child_value.is_null());
    rc = column.append_value(bool_value);
    if (rc != RC::SUCCESS) {
      return rc;
    }
  }
  column.set_count(row_count);
  return RC::SUCCESS;
}

RC NullTestExpr::try_get_value(Value &value) const
{
  Value child_value;
  RC    rc = child_->try_get_value(child_value);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  bool is_null = child_value.is_null();
  value.set_boolean(negated_ ? !is_null : is_null);
  return RC::SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
ConjunctionExpr::ConjunctionExpr(Type type, vector<unique_ptr<Expression>> &children)
    : conjunction_type_(type), children_(std::move(children))
{}

RC ConjunctionExpr::get_value(const Tuple &tuple, Value &value) const
{
  RC rc = RC::SUCCESS;
  if (children_.empty()) {
    value.set_boolean(true);
    return rc;
  }

  Value tmp_value;
  for (const unique_ptr<Expression> &expr : children_) {
    rc = expr->get_value(tuple, tmp_value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get value by child expression. rc=%s", strrc(rc));
      return rc;
    }
    bool bool_value = tmp_value.get_boolean();
    if ((conjunction_type_ == Type::AND && !bool_value) || (conjunction_type_ == Type::OR && bool_value)) {
      value.set_boolean(bool_value);
      return rc;
    }
  }

  bool default_value = (conjunction_type_ == Type::AND);
  value.set_boolean(default_value);
  return rc;
}

////////////////////////////////////////////////////////////////////////////////

ArithmeticExpr::ArithmeticExpr(ArithmeticExpr::Type type, Expression *left, Expression *right)
    : arithmetic_type_(type), left_(left), right_(right)
{}
ArithmeticExpr::ArithmeticExpr(ArithmeticExpr::Type type, unique_ptr<Expression> left, unique_ptr<Expression> right)
    : arithmetic_type_(type), left_(std::move(left)), right_(std::move(right))
{}

bool ArithmeticExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (type() != other.type()) {
    return false;
  }
  auto &other_arith_expr = static_cast<const ArithmeticExpr &>(other);
  bool left_equal = left_->equal(*other_arith_expr.left_);
  bool right_equal = true;
  if (right_ && other_arith_expr.right_) {
    right_equal = right_->equal(*other_arith_expr.right_);
  } else if (right_ || other_arith_expr.right_) {
    right_equal = false;
  }
  return arithmetic_type_ == other_arith_expr.arithmetic_type() && left_equal && right_equal;
}
AttrType ArithmeticExpr::value_type() const
{
  if (!right_) {
    return left_->value_type();
  }

  // 除法运算总是返回浮点数（即使两个操作数都是整数）
  // 这符合MySQL、Oracle等数据库的行为
  if (arithmetic_type_ == Type::DIV) {
    return AttrType::FLOATS;
  }

  // 如果两个操作数都是整数，结果也是整数
  if (left_->value_type() == AttrType::INTS && right_->value_type() == AttrType::INTS) {
    return AttrType::INTS;
  }

  // 如果任何一个操作数是浮点数，结果就是浮点数
  return AttrType::FLOATS;
}

namespace {
bool is_zero_numeric_value(const Value &value)
{
  if (value.is_null()) {
    return false;
  }
  switch (value.attr_type()) {
    case AttrType::INTS:
    case AttrType::DATES:
    case AttrType::BOOLEANS: {
      return value.get_int() == 0;
    }
    case AttrType::FLOATS: {
      double number = value.get_double();
      return number > -EPSILON && number < EPSILON;
    }
    default: return false;
  }
}
}  // namespace

RC ArithmeticExpr::calc_value(const Value &left_value, const Value &right_value, Value &value) const
{
  RC rc = RC::SUCCESS;

  const AttrType target_type = value_type();
  value.set_type(target_type);

  if (arithmetic_type_ == Type::NEGATIVE) {
    if (left_value.is_null()) {
      value.set_null(target_type);
      return RC::SUCCESS;
    }
  } else {
    if (left_value.is_null() || right_value.is_null()) {
      value.set_null(target_type);
      return RC::SUCCESS;
    }
  }

  switch (arithmetic_type_) {
    case Type::ADD: {
      rc = Value::add(left_value, right_value, value);
    } break;

    case Type::SUB: {
      rc = Value::subtract(left_value, right_value, value);
    } break;

    case Type::MUL: {
      rc = Value::multiply(left_value, right_value, value);
    } break;

    case Type::DIV: {
      if (is_zero_numeric_value(right_value)) {
        value.set_null(target_type);
        rc = RC::SUCCESS;
      } else {
        rc = Value::divide(left_value, right_value, value);
      }
    } break;

    case Type::NEGATIVE: {
      rc = Value::negative(left_value, value);
    } break;

    default: {
      rc = RC::INTERNAL;
      LOG_WARN("unsupported arithmetic type. %d", arithmetic_type_);
    } break;
  }
  return rc;
}

template <bool LEFT_CONSTANT, bool RIGHT_CONSTANT>
RC ArithmeticExpr::execute_calc(
    const Column &left, const Column &right, Column &result, Type type, AttrType attr_type) const
{
  RC rc = RC::SUCCESS;
  switch (type) {
    case Type::ADD: {
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, AddOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, AddOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
    } break;
    case Type::SUB:
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, SubtractOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, SubtractOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    case Type::MUL:
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, MultiplyOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, MultiplyOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    case Type::DIV:
      if (attr_type == AttrType::INTS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, int, DivideOperator>(
            (int *)left.data(), (int *)right.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        binary_operator<LEFT_CONSTANT, RIGHT_CONSTANT, float, DivideOperator>(
            (float *)left.data(), (float *)right.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    case Type::NEGATIVE:
      if (attr_type == AttrType::INTS) {
        unary_operator<LEFT_CONSTANT, int, NegateOperator>((int *)left.data(), (int *)result.data(), result.capacity());
      } else if (attr_type == AttrType::FLOATS) {
        unary_operator<LEFT_CONSTANT, float, NegateOperator>(
            (float *)left.data(), (float *)result.data(), result.capacity());
      } else {
        rc = RC::UNIMPLEMENTED;
      }
      break;
    default: rc = RC::UNIMPLEMENTED; break;
  }
  if (rc == RC::SUCCESS) {
    result.set_count(result.capacity());
  }
  return rc;
}

RC ArithmeticExpr::get_value(const Tuple &tuple, Value &value) const
{
  RC rc = RC::SUCCESS;

  Value left_value;
  Value right_value;

  rc = left_->get_value(tuple, left_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }

  if (right_) {
    rc = right_->get_value(tuple, right_value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
      return rc;
    }
  }

  return calc_value(left_value, right_value, value);
}

RC ArithmeticExpr::get_column(Chunk &chunk, Column &column)
{
  RC rc = RC::SUCCESS;
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
    return rc;
  }
  Column left_column;

  rc = left_->get_column(chunk, left_column);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get column of left expression. rc=%s", strrc(rc));
    return rc;
  }

  if (right_) {
    Column right_column;
    rc = right_->get_column(chunk, right_column);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get column of right expression. rc=%s", strrc(rc));
      return rc;
    }
    return calc_column(left_column, right_column, column);
  } else {
    // NEGATIVE 类型：直接处理一元负号运算
    const AttrType target_type = value_type();
    int row_count = left_column.count();
    column.init(target_type, left_column.attr_len(), row_count);
    bool left_const = left_column.column_type() == Column::Type::CONSTANT_COLUMN;
    if (left_const) {
      column.set_column_type(Column::Type::CONSTANT_COLUMN);
    } else {
      column.set_column_type(Column::Type::NORMAL_COLUMN);
    }
    
    if (target_type == AttrType::INTS) {
      if (left_const) {
        unary_operator<true, int, NegateOperator>((int *)left_column.data(), (int *)column.data(), row_count);
      } else {
        unary_operator<false, int, NegateOperator>((int *)left_column.data(), (int *)column.data(), row_count);
      }
    } else if (target_type == AttrType::FLOATS) {
      if (left_const) {
        unary_operator<true, float, NegateOperator>((float *)left_column.data(), (float *)column.data(), row_count);
      } else {
        unary_operator<false, float, NegateOperator>((float *)left_column.data(), (float *)column.data(), row_count);
      }
    } else {
      return RC::UNIMPLEMENTED;
    }
    column.set_count(row_count);
    return RC::SUCCESS;
  }
}

RC ArithmeticExpr::calc_column(const Column &left_column, const Column &right_column, Column &column) const
{
  RC rc = RC::SUCCESS;

  const AttrType target_type = value_type();
  auto append_rows = [&](int rows, bool left_const, bool right_const) -> RC {
    for (int i = 0; i < rows; i++) {
      Value left_value = left_column.get_value(left_const ? 0 : i);
      Value right_value;
      if (arithmetic_type_ != Type::NEGATIVE) {
        right_value = right_column.get_value(right_const ? 0 : i);
      }
      Value result_value;
      RC calc_rc = calc_value(left_value, right_value, result_value);
      if (calc_rc != RC::SUCCESS) {
        return calc_rc;
      }
      RC append_rc = column.append_value(result_value);
      if (append_rc != RC::SUCCESS) {
        return append_rc;
      }
    }
    column.set_count(rows);
    return RC::SUCCESS;
  };

  // 对于 NEGATIVE 类型，只使用左操作数
  if (arithmetic_type_ == Type::NEGATIVE) {
    int  row_count = left_column.count();
    bool left_const = left_column.column_type() == Column::Type::CONSTANT_COLUMN;
    column.init(target_type, left_column.attr_len(), std::max(1, row_count));
    column.set_column_type(left_const ? Column::Type::CONSTANT_COLUMN : Column::Type::NORMAL_COLUMN);
    if (left_column.has_null()) {
      return append_rows(row_count, left_const, true);
    }
    if (left_const) {
      rc = execute_calc<true, false>(left_column, right_column, column, arithmetic_type_, target_type);
    } else {
      rc = execute_calc<false, false>(left_column, right_column, column, arithmetic_type_, target_type);
    }
    if (rc == RC::SUCCESS) {
      column.set_count(row_count);
    }
    return rc;
  }

  bool left_const  = left_column.column_type() == Column::Type::CONSTANT_COLUMN;
  bool right_const = right_column.column_type() == Column::Type::CONSTANT_COLUMN;
  int  row_count   = left_const ? right_column.count() : left_column.count();
  column.init(target_type, left_column.attr_len(), std::max(1, row_count));
  column.set_column_type((left_const && right_const) ? Column::Type::CONSTANT_COLUMN : Column::Type::NORMAL_COLUMN);
  if (left_column.has_null() || right_column.has_null()) {
    return append_rows(row_count, left_const, right_const);
  }
  if (arithmetic_type_ == Type::DIV) {
    auto has_zero_divisor = [&](const Column &col) -> bool {
      const bool is_const = col.column_type() == Column::Type::CONSTANT_COLUMN;
      const int  check_count = is_const ? 1 : col.count();
      auto is_float_zero = [](float v) { return v > -EPSILON && v < EPSILON; };
      switch (col.attr_type()) {
        case AttrType::INTS:
        case AttrType::DATES:
        case AttrType::BOOLEANS: {
          const int *data = reinterpret_cast<const int *>(col.data());
          if (data == nullptr) {
            return false;
          }
          if (is_const) {
            return !col.is_null(0) && data[0] == 0;
          }
          for (int i = 0; i < check_count; i++) {
            if (col.is_null(i)) {
              continue;
            }
            if (data[i] == 0) {
              return true;
            }
          }
          return false;
        }
        case AttrType::FLOATS: {
          const float *data = reinterpret_cast<const float *>(col.data());
          if (data == nullptr) {
            return false;
          }
          if (is_const) {
            return !col.is_null(0) && is_float_zero(data[0]);
          }
          for (int i = 0; i < check_count; i++) {
            if (col.is_null(i)) {
              continue;
            }
            if (is_float_zero(data[i])) {
              return true;
            }
          }
          return false;
        }
        default: break;
      }
      for (int i = 0; i < check_count; i++) {
        Value value = col.get_value(i);
        if (value.is_null()) {
          continue;
        }
        if (is_zero_numeric_value(value)) {
          return true;
        }
      }
      return false;
    };
    if (has_zero_divisor(right_column)) {
      return append_rows(row_count, left_const, right_const);
    }
  }
  if (left_const && right_const) {
    rc = execute_calc<true, true>(left_column, right_column, column, arithmetic_type_, target_type);
  } else if (left_const && !right_const) {
    rc = execute_calc<true, false>(left_column, right_column, column, arithmetic_type_, target_type);
  } else if (!left_const && right_const) {
    rc = execute_calc<false, true>(left_column, right_column, column, arithmetic_type_, target_type);
  } else {
    rc = execute_calc<false, false>(left_column, right_column, column, arithmetic_type_, target_type);
  }
  if (rc == RC::SUCCESS) {
    column.set_count(row_count);
  }
  return rc;
}

RC ArithmeticExpr::try_get_value(Value &value) const
{
  RC rc = RC::SUCCESS;

  Value left_value;
  Value right_value;

  rc = left_->try_get_value(left_value);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get value of left expression. rc=%s", strrc(rc));
    return rc;
  }

  if (right_) {
    rc = right_->try_get_value(right_value);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get value of right expression. rc=%s", strrc(rc));
      return rc;
    }
  }

  return calc_value(left_value, right_value, value);
}

////////////////////////////////////////////////////////////////////////////////

namespace {
constexpr int DATE_FORMAT_DEFAULT_RESULT_LEN = 64;

const char *MONTH_NAMES[] = {"January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December"};
}  // namespace

FunctionExpr::FunctionExpr(Type type) : func_type_(type) {}

FunctionExpr::FunctionExpr(Type type, Expression *arg1) : func_type_(type)
{
  if (arg1 != nullptr) {
    arguments_.emplace_back(arg1);
  }
}

FunctionExpr::FunctionExpr(Type type, Expression *arg1, Expression *arg2) : func_type_(type)
{
  if (arg1 != nullptr) {
    arguments_.emplace_back(arg1);
  }
  if (arg2 != nullptr) {
    arguments_.emplace_back(arg2);
  }
}

FunctionExpr::FunctionExpr(Type type, vector<unique_ptr<Expression>> &&arguments)
    : func_type_(type), arguments_(std::move(arguments))
{}

unique_ptr<Expression> FunctionExpr::copy() const
{
  vector<unique_ptr<Expression>> copied_arguments;
  copied_arguments.reserve(arguments_.size());
  for (const auto &arg : arguments_) {
    copied_arguments.emplace_back(arg->copy());
  }
  auto expr = make_unique<FunctionExpr>(func_type_, std::move(copied_arguments));
  expr->set_name(name());
  return expr;
}

AttrType FunctionExpr::value_type() const
{
  switch (func_type_) {
    case Type::LENGTH: return AttrType::INTS;
    case Type::ROUND: return AttrType::FLOATS;
    case Type::DATE_FORMAT: return AttrType::CHARS;
    default: return AttrType::UNDEFINED;
  }
}

int FunctionExpr::value_length() const
{
  switch (func_type_) {
    case Type::LENGTH: return sizeof(int);
    case Type::ROUND: return sizeof(float);
    case Type::DATE_FORMAT: {
      if (cached_length_hint_ > 0) {
        return cached_length_hint_;
      }
      return estimate_date_format_length();
    } break;
    default: return -1;
  }
}

RC FunctionExpr::evaluate(const vector<Value> &args, Value &result) const
{
  for (const Value &arg : args) {
    if (arg.is_null()) {
      result.set_null(value_type());
      return RC::SUCCESS;
    }
  }
  switch (func_type_) {
    case Type::LENGTH:
      return eval_length(args[0], result);
    case Type::ROUND:
      return eval_round(args, result);
    case Type::DATE_FORMAT:
      return eval_date_format(args[0], args[1], result);
    default:
      return RC::UNIMPLEMENTED;
  }
}

RC FunctionExpr::get_value(const Tuple &tuple, Value &value) const
{
  vector<Value> args(arguments_.size());
  for (size_t i = 0; i < arguments_.size(); i++) {
    RC rc = arguments_[i]->get_value(tuple, args[i]);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get function argument. rc=%s", strrc(rc));
      return rc;
    }
  }
  return evaluate(args, value);
}

RC FunctionExpr::get_column(Chunk &chunk, Column &column)
{
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
    return RC::SUCCESS;
  }

  vector<Column> argument_columns;
  argument_columns.reserve(arguments_.size());
  for (size_t i = 0; i < arguments_.size(); i++) {
    Column arg_column;
    RC     rc = arguments_[i]->get_column(chunk, arg_column);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to get column of argument %zu. rc=%s", i, strrc(rc));
      return rc;
    }
    argument_columns.emplace_back(std::move(arg_column));
  }

  int row_count = chunk.rows();
  if (row_count == 0 && !argument_columns.empty()) {
    row_count = argument_columns[0].count();
  }
  const int capacity  = std::max(1, row_count);
  AttrType   result_type = value_type();

  if (func_type_ == Type::DATE_FORMAT) {
    vector<Value> args(arguments_.size());
    vector<Value> results(row_count);
    int           max_length = 1;
    for (int row = 0; row < row_count; row++) {
      for (size_t arg_idx = 0; arg_idx < arguments_.size(); arg_idx++) {
        args[arg_idx] = argument_columns[arg_idx].get_value(row);
      }
      Value result_value;
      RC    rc = evaluate(args, result_value);
      if (rc != RC::SUCCESS) {
        return rc;
      }
      if (!result_value.is_null()) {
        max_length = std::max(max_length, std::max(1, result_value.length()));
      }
      results[row] = std::move(result_value);
    }

    cached_length_hint_ = std::max(cached_length_hint_, max_length);
    int attr_len        = std::max(1, max_length);
    column.init(result_type, attr_len, capacity);
    column.set_column_type(Column::Type::NORMAL_COLUMN);
    for (int row = 0; row < row_count; row++) {
      RC rc = column.append_value(results[row]);
      if (rc != RC::SUCCESS) {
        return rc;
      }
    }
    column.set_count(row_count);
    return RC::SUCCESS;
  }

  int attr_len = 0;
  if (result_type == AttrType::INTS) {
    attr_len = sizeof(int);
  } else if (result_type == AttrType::FLOATS) {
    attr_len = sizeof(float);
  } else {
    attr_len = 4;
  }
  column.init(result_type, attr_len, capacity);
  column.set_column_type(Column::Type::NORMAL_COLUMN);

  vector<Value> args(arguments_.size());
  for (int row = 0; row < row_count; row++) {
    for (size_t arg_idx = 0; arg_idx < arguments_.size(); arg_idx++) {
      args[arg_idx] = argument_columns[arg_idx].get_value(row);
    }
    Value result_value;
    RC    rc = evaluate(args, result_value);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    rc = column.append_value(result_value);
    if (rc != RC::SUCCESS) {
      return rc;
    }
  }
  column.set_count(row_count);
  return RC::SUCCESS;
}

RC FunctionExpr::try_get_value(Value &value) const
{
  vector<Value> args(arguments_.size());
  for (size_t i = 0; i < arguments_.size(); i++) {
    RC rc = arguments_[i]->try_get_value(args[i]);
    if (rc != RC::SUCCESS) {
      return rc;
    }
  }
  return evaluate(args, value);
}

RC FunctionExpr::eval_length(const Value &arg, Value &result) const
{
  if (!is_string_type(arg.attr_type())) {
    LOG_WARN("LENGTH only supports CHARS type, but got %d", arg.attr_type());
    return RC::SCHEMA_FIELD_TYPE_MISMATCH;
  }
  string str = arg.get_string();
  result.set_int(static_cast<int>(str.size()));
  return RC::SUCCESS;
}

RC FunctionExpr::eval_round(const vector<Value> &args, Value &result) const
{
  if (args.empty()) {
    return RC::INVALID_ARGUMENT;
  }

  const Value &value_arg = args[0];
  if (value_arg.attr_type() != AttrType::FLOATS) {
    LOG_WARN("ROUND only supports FLOATS type, but got %d", value_arg.attr_type());
    return RC::SCHEMA_FIELD_TYPE_MISMATCH;
  }

  int scale = 0;
  if (args.size() >= 2) {
    const Value &scale_arg = args[1];
    if (scale_arg.attr_type() != AttrType::INTS) {
      LOG_WARN("ROUND precision only supports INTS type, but got %d", scale_arg.attr_type());
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    scale = scale_arg.get_int();
  }

  double value = static_cast<double>(value_arg.get_float());
  double factor = 1.0;
  if (scale > 0) {
    factor = std::pow(10.0, static_cast<double>(scale));
  } else if (scale < 0) {
    factor = std::pow(10.0, static_cast<double>(-scale));
  }

  double rounded = 0.0;
  if (scale >= 0) {
    rounded = std::nearbyint(value * factor) / factor;
  } else {
    rounded = std::nearbyint(value / factor) * factor;
  }

  result.set_float(static_cast<float>(rounded));
  return RC::SUCCESS;
}

RC FunctionExpr::eval_date_format(const Value &date_value, const Value &format_value, Value &result) const
{
  int days_since_epoch = 0;
  if (date_value.attr_type() == AttrType::DATES) {
    days_since_epoch = date_value.get_int();
  } else {
    Value converted;
    RC    rc = Value::cast_to(date_value, AttrType::DATES, converted);
    if (rc != RC::SUCCESS) {
      LOG_WARN("DATE_FORMAT failed to cast argument to date. rc=%s", strrc(rc));
      return rc;
    }
    days_since_epoch = converted.get_int();
  }

  if (!is_string_type(format_value.attr_type())) {
    LOG_WARN("DATE_FORMAT requires char format argument");
    return RC::SCHEMA_FIELD_TYPE_MISMATCH;
  }

  string formatted;
  RC     rc = format_date_string(days_since_epoch, format_value.get_string(), formatted);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  result.set_string(formatted.c_str());
  return RC::SUCCESS;
}

string FunctionExpr::format_day_with_suffix(int day) const
{
  int mod100 = day % 100;
  string suffix;
  if (mod100 >= 11 && mod100 <= 13) {
    suffix = "th";
  } else {
    switch (day % 10) {
      case 1: suffix = "st"; break;
      case 2: suffix = "nd"; break;
      case 3: suffix = "rd"; break;
      default: suffix = "th"; break;
    }
  }
  stringstream ss;
  ss << day << suffix;
  return ss.str();
}

RC FunctionExpr::format_date_string(int days_since_epoch, const string &format, string &output) const
{
  Value date_value;
  date_value.set_int(days_since_epoch);
  date_value.set_type(AttrType::DATES);
  string date_string;
  RC rc = DataType::type_instance(AttrType::DATES)->to_string(date_value, date_string);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to convert date to string. rc=%s", strrc(rc));
    return rc;
  }
  int year  = stoi(date_string.substr(0, 4));
  int month = stoi(date_string.substr(5, 2));
  int day   = stoi(date_string.substr(8, 2));

  output.clear();
  for (size_t i = 0; i < format.length(); i++) {
    char ch = format[i];
    if (ch != '%') {
      output.push_back(ch);
      continue;
    }

    if (i == format.length() - 1) {
      output.push_back('%');
      break;
    }

    char spec = format[++i];
    switch (spec) {
      case 'Y': {
        stringstream ss;
        ss << setw(4) << setfill('0') << year;
        output.append(ss.str());
      } break;
      case 'y': {
        stringstream ss;
        ss << setw(2) << setfill('0') << (year % 100);
        output.append(ss.str());
      } break;
      case 'm': {
        stringstream ss;
        ss << setw(2) << setfill('0') << month;
        output.append(ss.str());
      } break;
      case 'd': {
        stringstream ss;
        ss << setw(2) << setfill('0') << day;
        output.append(ss.str());
      } break;
      case 'D': {
        output.append(format_day_with_suffix(day));
      } break;
      case 'M': {
        if (month >= 1 && month <= 12) {
          output.append(MONTH_NAMES[month - 1]);
        }
      } break;
      default: {
        // 未支持的格式符：按照题意输出裸字符（去掉前缀的 '%'）
        output.push_back(spec);
      } break;
    }
  }

  return RC::SUCCESS;
}

int FunctionExpr::estimate_format_upper_bound(const string &format) const
{
  int estimated = 0;
  for (size_t i = 0; i < format.length(); i++) {
    if (format[i] != '%') {
      estimated += 1;
      continue;
    }

    if (i == format.length() - 1) {
      estimated += 1;
      break;
    }

    char spec = format[++i];
    switch (spec) {
      case 'Y': estimated += 4; break;
      case 'y': estimated += 2; break;
      case 'm': estimated += 2; break;
      case 'd': estimated += 2; break;
      case 'D': estimated += 4; break;
      case 'M': estimated += 9; break;
      default: estimated += 2; break;
    }
  }
  return std::max(estimated, 1);
}

int FunctionExpr::estimate_date_format_length() const
{
  if (func_type_ != Type::DATE_FORMAT || arguments_.size() < 2) {
    return DATE_FORMAT_DEFAULT_RESULT_LEN;
  }

  if (cached_length_hint_ > 0) {
    return cached_length_hint_;
  }

  Value format_value;
  RC    rc = arguments_[1]->try_get_value(format_value);
  if (rc == RC::SUCCESS && is_string_type(format_value.attr_type())) {
    return estimate_format_upper_bound(format_value.get_string());
  }

  int fallback = arguments_[1]->value_length();
  if (fallback > 0) {
    return fallback * 4;
  }
  return DATE_FORMAT_DEFAULT_RESULT_LEN;
}

////////////////////////////////////////////////////////////////////////////////

UnboundAggregateExpr::UnboundAggregateExpr(const char *aggregate_name, Expression *child)
    : aggregate_name_(aggregate_name)
{
  if (child != nullptr) {
    arguments_.emplace_back(child);
  }
}

UnboundAggregateExpr::UnboundAggregateExpr(const char *aggregate_name, unique_ptr<Expression> child)
    : aggregate_name_(aggregate_name)
{
  if (child != nullptr) {
    arguments_.emplace_back(std::move(child));
  }
}

UnboundAggregateExpr::UnboundAggregateExpr(const char *aggregate_name, vector<unique_ptr<Expression>> &&arguments)
    : aggregate_name_(aggregate_name), arguments_(std::move(arguments))
{}

unique_ptr<Expression> UnboundAggregateExpr::copy() const
{
  vector<unique_ptr<Expression>> copied_arguments;
  copied_arguments.reserve(arguments_.size());
  for (const auto &arg : arguments_) {
    copied_arguments.emplace_back(arg->copy());
  }
  return make_unique<UnboundAggregateExpr>(aggregate_name_.c_str(), std::move(copied_arguments));
}

AttrType UnboundAggregateExpr::value_type() const
{
  if (arguments_.empty()) {
    return AttrType::UNDEFINED;
  }
  return arguments_.front()->value_type();
}

////////////////////////////////////////////////////////////////////////////////
AggregateExpr::AggregateExpr(Type type, Expression *child) : aggregate_type_(type), child_(child) {}

AggregateExpr::AggregateExpr(Type type, unique_ptr<Expression> child) : aggregate_type_(type), child_(std::move(child))
{}

RC AggregateExpr::get_column(Chunk &chunk, Column &column)
{
  RC rc = RC::SUCCESS;
  if (pos_ != -1) {
    column.reference(chunk.column(pos_));
  } else {
    rc = RC::INTERNAL;
  }
  return rc;
}

bool AggregateExpr::equal(const Expression &other) const
{
  if (this == &other) {
    return true;
  }
  if (other.type() != type()) {
    return false;
  }
  const AggregateExpr &other_aggr_expr = static_cast<const AggregateExpr &>(other);
  return aggregate_type_ == other_aggr_expr.aggregate_type() && child_->equal(*other_aggr_expr.child());
}

unique_ptr<Aggregator> AggregateExpr::create_aggregator() const
{
  unique_ptr<Aggregator> aggregator;
  AttrType               input_type = child_->value_type();
  switch (aggregate_type_) {
    case Type::SUM: {
      aggregator = make_unique<SumAggregator>(input_type);
      break;
    }
    case Type::COUNT: {
      aggregator = make_unique<CountAggregator>();
      break;
    }
    case Type::AVG: {
      aggregator = make_unique<AvgAggregator>(input_type);
      break;
    }
    case Type::MAX: {
      aggregator = make_unique<MaxAggregator>(input_type);
      break;
    }
    case Type::MIN: {
      aggregator = make_unique<MinAggregator>(input_type);
      break;
    }
    default: {
      ASSERT(false, "unsupported aggregate type");
      break;
    }
  }
  return aggregator;
}

RC AggregateExpr::get_value(const Tuple &tuple, Value &value) const
{
  return tuple.find_cell(TupleCellSpec(name()), value);
}

RC AggregateExpr::type_from_string(const char *type_str, AggregateExpr::Type &type)
{
  RC rc = RC::SUCCESS;
  if (0 == strcasecmp(type_str, "count")) {
    type = Type::COUNT;
  } else if (0 == strcasecmp(type_str, "sum")) {
    type = Type::SUM;
  } else if (0 == strcasecmp(type_str, "avg")) {
    type = Type::AVG;
  } else if (0 == strcasecmp(type_str, "max")) {
    type = Type::MAX;
  } else if (0 == strcasecmp(type_str, "min")) {
    type = Type::MIN;
  } else {
    rc = RC::INVALID_ARGUMENT;
  }
  return rc;
}

////////////////////////////////////////////////////////////////////////////////
UnboundSubqueryExpr::UnboundSubqueryExpr(unique_ptr<SelectSqlNode> select_sql, SubqueryType type)
    : select_sql_(std::shared_ptr<SelectSqlNode>(select_sql.release())), subquery_type_(type)
{}

UnboundSubqueryExpr::UnboundSubqueryExpr(std::shared_ptr<SelectSqlNode> select_sql, SubqueryType type)
    : select_sql_(std::move(select_sql)), subquery_type_(type)
{}

unique_ptr<Expression> UnboundSubqueryExpr::copy() const
{
  return make_unique<UnboundSubqueryExpr>(select_sql_, subquery_type_);
}

////////////////////////////////////////////////////////////////////////////////
SubqueryExpr::SubqueryExpr(std::shared_ptr<SelectSqlNode> select_sql, Db *db, SubqueryType type)
    : select_sql_(std::move(select_sql)), db_(db), subquery_type_(type)
{}

RC SubqueryExpr::init(Trx *trx)
{
  trx_ = trx;
  RC rc = Expression::init(trx);
  if (OB_FAIL(rc)) {
    return rc;
  }
  evaluated_        = false;
  has_null_result_  = false;
  results_.clear();
  return RC::SUCCESS;
}

void SubqueryExpr::set_session(Session *session) { Expression::set_session(session); }

unique_ptr<Expression> SubqueryExpr::copy() const
{
  auto copied = make_unique<SubqueryExpr>(select_sql_, db_, subquery_type_);
  copied->set_value_type(value_type_);
  copied->set_result_length(value_length_);
  copied->set_correlated_bindings(correlated_bindings_);
  return copied;
}

RC SubqueryExpr::execute_subquery(const Tuple *correlated_tuple, vector<Value> &results, bool &has_null)
{
  if (db_ == nullptr) {
    LOG_WARN("subquery expression missing db");
    return RC::INTERNAL;
  }
  if (session() == nullptr) {
    LOG_WARN("subquery expression missing session");
    return RC::INTERNAL;
  }
  if (trx_ == nullptr) {
    LOG_WARN("subquery expression missing transaction");
    return RC::INTERNAL;
  }
  auto select_sql_node = clone_select_sql_node(*select_sql_);
  if (!select_sql_node) {
    LOG_WARN("failed to clone select sql node for subquery");
    return RC::NOMEM;
  }

  unique_ptr<SelectStmt> select_stmt;
  BinderContext          parent_context;
  const BinderContext   *parent_context_ptr = nullptr;
  if (!correlated_bindings_.empty()) {
    parent_context.import_bindings(correlated_bindings_);
    parent_context_ptr = &parent_context;
  }

  {
    Stmt *stmt = nullptr;
    RC    rc   = SelectStmt::create(db_, *select_sql_node, stmt, parent_context_ptr);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to create select stmt for subquery. rc=%s", strrc(rc));
      return rc;
    }
    select_stmt.reset(static_cast<SelectStmt *>(stmt));
  }

  LogicalPlanGenerator logical_plan_generator;
  unique_ptr<LogicalOperator> logical_operator;
  RC rc = logical_plan_generator.create(select_stmt.get(), logical_operator);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create logical plan for subquery. rc=%s", strrc(rc));
    return rc;
  }

  logical_operator->generate_general_child();
  ExpressionRewriter rewriter;
  bool change_made = false;
  do {
    change_made = false;
    rc          = rewriter.rewrite(logical_operator, change_made);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to rewrite logical plan for subquery. rc=%s", strrc(rc));
      return rc;
    }
  } while (change_made);

  PhysicalPlanGenerator         physical_plan_generator;
  unique_ptr<PhysicalOperator>  physical_operator;
  bool                          prev_chunk_mode = session()->used_chunk_mode();
  ExecutionMode                 prev_mode       = session()->get_execution_mode();
  session()->set_execution_mode(ExecutionMode::TUPLE_ITERATOR);
  rc = physical_plan_generator.create(*logical_operator, physical_operator, session());
  session()->set_execution_mode(prev_mode);
  session()->set_used_chunk_mode(prev_chunk_mode);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create physical plan for subquery. rc=%s", strrc(rc));
    return rc;
  }

  struct CorrelatedTupleGuard
  {
    explicit CorrelatedTupleGuard(const Tuple *tuple)
    {
      if (tuple != nullptr) {
        Expression::push_correlated_tuple(tuple);
        pushed_ = true;
      }
    }
    ~CorrelatedTupleGuard()
    {
      if (pushed_) {
        Expression::pop_correlated_tuple();
      }
    }
    bool pushed_ = false;
  } guard(correlated_tuple);

  rc = physical_operator->open(trx_);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to open subquery operator. rc=%s", strrc(rc));
    return rc;
  }

  auto close_operator = [&]() {
    if (physical_operator) {
      physical_operator->close();
    }
  };

  results.clear();
  has_null = false;

  while (RC::SUCCESS == (rc = physical_operator->next())) {
    Tuple *tuple = physical_operator->current_tuple();
    if (tuple == nullptr) {
      rc = RC::INTERNAL;
      LOG_WARN("current tuple is null when executing subquery");
      break;
    }
    Value tuple_value;
    rc = tuple->cell_at(0, tuple_value);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to get value from subquery tuple. rc=%s", strrc(rc));
      break;
    }
    if (tuple_value.is_null()) {
      has_null = true;
    }
    results.push_back(tuple_value);
    if (subquery_type_ == SubqueryType::SCALAR && results.size() > 1) {
      LOG_WARN("scalar subquery returns multiple rows");
      rc = RC::INVALID_ARGUMENT;
      break;
    }
  }

  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }

  close_operator();

  if (OB_FAIL(rc)) {
    results.clear();
    has_null = false;
  }

  return rc;
}

RC SubqueryExpr::ensure_evaluated()
{
  if (evaluated_) {
    return RC::SUCCESS;
  }

  bool has_null = false;
  RC rc = execute_subquery(nullptr, results_, has_null);
  if (OB_FAIL(rc)) {
    return rc;
  }
  has_null_result_ = has_null;
  evaluated_       = true;
  return RC::SUCCESS;
}

RC SubqueryExpr::collect_results(const Tuple *correlated_tuple, vector<Value> &results, bool &has_null)
{
  if (correlated_tuple == nullptr) {
    RC rc = ensure_evaluated();
    if (OB_FAIL(rc)) {
      return rc;
    }
    results = results_;
    has_null = has_null_result_;
    return RC::SUCCESS;
  }

  return execute_subquery(correlated_tuple, results, has_null);
}

RC SubqueryExpr::get_value(const Tuple &tuple, Value &value) const
{
  auto self = const_cast<SubqueryExpr *>(this);
  return self->evaluate_scalar(&tuple, value);
}

RC SubqueryExpr::evaluate_scalar(const Tuple *tuple, Value &value)
{
  if (subquery_type_ != SubqueryType::SCALAR) {
    LOG_WARN("subquery list cannot be converted to scalar value directly");
    return RC::INTERNAL;
  }

  vector<Value> results;
  bool          has_null = false;
  RC            rc       = collect_results(tuple, results, has_null);
  if (OB_FAIL(rc)) {
    return rc;
  }

  if (results.empty()) {
    value.set_null();
  } else {
    value = results.front();
  }
  return RC::SUCCESS;
}

RC SubqueryExpr::get_column(Chunk &chunk, Column &column)
{
  if (!correlated_bindings_.empty()) {
    return RC::UNIMPLEMENTED;
  }

  Value value;
  RC    rc = evaluate_scalar(nullptr, value);
  if (OB_FAIL(rc)) {
    return rc;
  }

  column.init(value, chunk.rows());
  return RC::SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
InExpr::InExpr(unique_ptr<Expression> test_expr,
    vector<unique_ptr<Expression>> &&value_list,
    unique_ptr<Expression> subquery_expr,
    Mode mode)
    : test_expr_(std::move(test_expr)), value_list_(std::move(value_list)), subquery_expr_(std::move(subquery_expr)),
      mode_(mode)
{}

RC InExpr::init(Trx *trx) { return Expression::init(trx); }

void InExpr::set_session(Session *session)
{
  Expression::set_session(session);
}

unique_ptr<Expression> InExpr::copy() const
{
  vector<unique_ptr<Expression>> copied_values;
  copied_values.reserve(value_list_.size());
  for (const auto &expr : value_list_) {
    copied_values.emplace_back(expr ? expr->copy() : nullptr);
  }

  unique_ptr<Expression> subquery_copy;
  if (subquery_expr_) {
    subquery_copy = subquery_expr_->copy();
  }

  return make_unique<InExpr>(test_expr_->copy(), std::move(copied_values), std::move(subquery_copy), mode_);
}

RC InExpr::compare_value(const Value &left, const Value &right, bool &result) const
{
  if (left.is_null() || right.is_null()) {
    result = false;
    return RC::SUCCESS;
  }

  RC rc = RC::SUCCESS;
  if (left.attr_type() == right.attr_type()) {
    result = (left.compare(right) == 0);
    return rc;
  }

  auto left_to_right = DataType::type_instance(left.attr_type())->cast_cost(right.attr_type());
  auto right_to_left = DataType::type_instance(right.attr_type())->cast_cost(left.attr_type());
  if (left_to_right <= right_to_left && left_to_right != INT32_MAX) {
    Value converted;
    rc = Value::cast_to(right, left.attr_type(), converted);
    if (OB_FAIL(rc)) {
      return rc;
    }
    result = (left.compare(converted) == 0);
  } else if (right_to_left < left_to_right && right_to_left != INT32_MAX) {
    Value converted;
    rc = Value::cast_to(left, right.attr_type(), converted);
    if (OB_FAIL(rc)) {
      return rc;
    }
    result = (converted.compare(right) == 0);
  } else {
    rc = RC::UNSUPPORTED;
  }
  return rc;
}

RC InExpr::compute_list_values(const Tuple &tuple, vector<Value> &values, bool &has_null) const
{
  RC rc = RC::SUCCESS;
  for (const auto &expr : value_list_) {
    if (expr == nullptr) {
      continue;
    }
    Value v;
    rc = expr->get_value(tuple, v);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (v.is_null()) {
      has_null = true;
    }
    values.emplace_back(v);
  }
  return rc;
}

RC InExpr::get_value(const Tuple &tuple, Value &value) const
{
  RC    rc = RC::SUCCESS;
  Value left_value;
  rc = test_expr_->get_value(tuple, left_value);
  if (OB_FAIL(rc)) {
    return rc;
  }

  if (left_value.is_null()) {
    value.set_boolean(false);
    return RC::SUCCESS;
  }

  vector<Value> candidates;
  bool          has_null = false;

  if (!value_list_.empty()) {
    rc = compute_list_values(tuple, candidates, has_null);
    if (OB_FAIL(rc)) {
      return rc;
    }
  } else if (subquery_expr_ != nullptr) {
    auto subquery = dynamic_cast<SubqueryExpr *>(subquery_expr_.get());
    if (subquery == nullptr) {
      LOG_WARN("IN operator expects subquery expression");
      return RC::INTERNAL;
    }
    rc = subquery->collect_results(&tuple, candidates, has_null);
    if (OB_FAIL(rc)) {
      return rc;
    }
  }

  bool matched = false;
  for (const Value &candidate : candidates) {
    if (candidate.is_null()) {
      has_null = true;
      continue;
    }
    bool equal = false;
    rc         = compare_value(left_value, candidate, equal);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (equal) {
      matched = true;
      break;
    }
  }

  bool result = false;
  if (matched) {
    result = (mode_ == Mode::IN);
  } else {
    if (has_null) {
      result = false;
    } else {
      result = (mode_ == Mode::NOT_IN);
    }
  }
  value.set_boolean(result);
  return RC::SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
ExistsExpr::ExistsExpr(unique_ptr<Expression> subquery_expr, bool negated)
    : subquery_expr_(std::move(subquery_expr)), negated_(negated)
{}

unique_ptr<Expression> ExistsExpr::copy() const
{
  unique_ptr<Expression> subquery_copy;
  if (subquery_expr_) {
    subquery_copy = subquery_expr_->copy();
  }
  return make_unique<ExistsExpr>(std::move(subquery_copy), negated_);
}

RC ExistsExpr::get_value(const Tuple &tuple, Value &value) const
{
  if (!subquery_expr_) {
    LOG_WARN("exists expression has no subquery");
    return RC::INTERNAL;
  }

  if (subquery_expr_->type() != ExprType::SUBQUERY) {
    LOG_WARN("exists expression child is not bound subquery");
    return RC::INTERNAL;
  }

  auto *subquery = static_cast<SubqueryExpr *>(subquery_expr_.get());
  vector<Value> results;
  bool          has_null = false;

  if (!correlation_checked_) {
    RC test_rc = subquery->collect_results(nullptr, results, has_null);
    if (test_rc == RC::SUCCESS) {
      correlation_checked_      = true;
      require_correlated_tuple_ = false;
      bool exists = !results.empty();
      if (negated_) {
        exists = !exists;
      }
      value.set_boolean(exists);
      return RC::SUCCESS;
    } else if (test_rc == RC::NOTFOUND) {
      correlation_checked_      = true;
      require_correlated_tuple_ = true;
    } else {
      return test_rc;
    }
    results.clear();
    has_null = false;
  }

  const Tuple *correlated_tuple = require_correlated_tuple_ ? &tuple : nullptr;
  RC           rc               = subquery->collect_results(correlated_tuple, results, has_null);
  if (OB_FAIL(rc)) {
    return rc;
  }

  bool exists = !results.empty();
  if (negated_) {
    exists = !exists;
  }
  value.set_boolean(exists);
  return RC::SUCCESS;
}
