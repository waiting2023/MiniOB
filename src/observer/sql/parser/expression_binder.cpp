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
// Created by Wangyunlai on 2024/05/29.
//

#include "common/log/log.h"
#include "common/lang/string.h"
#include "common/lang/ranges.h"
#include "sql/parser/expression_binder.h"
#include "sql/expr/expression_iterator.h"
#include "sql/parser/select_sql_node_helper.h"
#include "sql/stmt/select_stmt.h"

using namespace common;

static SubqueryExpr::SubqueryType convert_subquery_type(UnboundSubqueryExpr::SubqueryType type)
{
  switch (type) {
    case UnboundSubqueryExpr::SubqueryType::LIST:
      return SubqueryExpr::SubqueryType::LIST;
    case UnboundSubqueryExpr::SubqueryType::SCALAR:
    default:
      return SubqueryExpr::SubqueryType::SCALAR;
  }
}

const TableBinding *BinderContext::find_table_binding(const char *table_name) const
{
  if (table_name == nullptr) {
    return nullptr;
  }

  for (const TableBinding &binding : table_bindings_) {
    if (!binding.alias.empty() && 0 == strcasecmp(table_name, binding.alias.c_str())) {
      return &binding;
    }
  }

  const TableBinding *matched_binding = nullptr;
  for (const TableBinding &binding : table_bindings_) {
    if (0 == strcasecmp(table_name, binding.table->name())) {
      if (matched_binding != nullptr) {
        return nullptr;
      }
      matched_binding = &binding;
    }
  }

  if (matched_binding != nullptr) {
    return matched_binding;
  }

  return parent_ != nullptr ? parent_->find_table_binding(table_name) : nullptr;
}

const TableBinding *BinderContext::find_table_binding_by_table(const Table *table) const
{
  if (table == nullptr) {
    return nullptr;
  }
  for (const TableBinding &binding : table_bindings_) {
    if (binding.table == table) {
      return &binding;
    }
  }
  return parent_ != nullptr ? parent_->find_table_binding_by_table(table) : nullptr;
}

Table *BinderContext::find_table(const char *table_name) const
{
  const TableBinding *binding = find_table_binding(table_name);
  return binding == nullptr ? nullptr : binding->table;
}

void BinderContext::collect_bindings(vector<TableBinding> &bindings) const
{
  if (parent_ != nullptr) {
    parent_->collect_bindings(bindings);
  }
  bindings.insert(bindings.end(), table_bindings_.begin(), table_bindings_.end());
}

void BinderContext::import_bindings(const vector<TableBinding> &bindings)
{
  for (const TableBinding &binding : bindings) {
    add_table(binding.table, binding.alias);
  }
}

////////////////////////////////////////////////////////////////////////////////
static void wildcard_fields(const TableBinding &binding, vector<unique_ptr<Expression>> &expressions)
{
  Table          *table      = binding.table;
  const TableMeta &table_meta = table->table_meta();
  const int        field_num  = table_meta.field_num();
  const std::string table_alias = binding.alias;

  for (int i = table_meta.sys_field_num(); i < field_num; i++) {
    Field      field(table, table_meta.field(i));
    if (!table_alias.empty()) {
      field.set_alias(table_alias);
    }
    FieldExpr *field_expr = new FieldExpr(field);
    if (!table_alias.empty()) {
      field_expr->set_name(table_alias + "." + field.field_name());
    } else {
      field_expr->set_name(field.field_name());
    }
    expressions.emplace_back(field_expr);
  }
}

static RC validate_function_expression(FunctionExpr &function_expr)
{
  auto &arguments = function_expr.arguments();
  switch (function_expr.function_type()) {
    case FunctionExpr::Type::LENGTH: {
      if (arguments.size() != 1) {
        LOG_WARN("length function expects exactly 1 argument");
        return RC::INVALID_ARGUMENT;
      }
      AttrType arg_type = arguments[0]->value_type();
      if (!is_string_type(arg_type)) {
        LOG_WARN("length function only supports CHAR type, but got type=%d", static_cast<int>(arg_type));
        return RC::SCHEMA_FIELD_TYPE_MISMATCH;
      }
    } break;
    case FunctionExpr::Type::ROUND: {
      if (arguments.size() < 1 || arguments.size() > 2) {
        LOG_WARN("round function expects 1 or 2 arguments");
        return RC::INVALID_ARGUMENT;
      }
      AttrType arg_type = arguments[0]->value_type();
      if (arg_type != AttrType::FLOATS) {
        LOG_WARN("round function only supports FLOAT type, but got type=%d", static_cast<int>(arg_type));
        return RC::SCHEMA_FIELD_TYPE_MISMATCH;
      }
      if (arguments.size() == 2) {
        AttrType precision_type = arguments[1]->value_type();
        if (precision_type != AttrType::INTS) {
          LOG_WARN("round precision argument only supports INT type, but got type=%d", static_cast<int>(precision_type));
          return RC::SCHEMA_FIELD_TYPE_MISMATCH;
        }
      }
    } break;
    case FunctionExpr::Type::DATE_FORMAT: {
      if (arguments.size() != 2) {
        LOG_WARN("date_format function expects exactly 2 arguments");
        return RC::INVALID_ARGUMENT;
      }
      AttrType date_type = arguments[0]->value_type();
      if (date_type != AttrType::DATES && !is_string_type(date_type)) {
        LOG_WARN("date_format function only supports DATE or CHAR as first argument, but got type=%d",
            static_cast<int>(date_type));
        return RC::SCHEMA_FIELD_TYPE_MISMATCH;
      }
      AttrType format_type = arguments[1]->value_type();
      if (!is_string_type(format_type)) {
        LOG_WARN("date_format function requires CHAR format argument, but got type=%d", static_cast<int>(format_type));
        return RC::SCHEMA_FIELD_TYPE_MISMATCH;
      }
    } break;
    default: break;
  }
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_expression(unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  switch (expr->type()) {
    case ExprType::STAR: {
      return bind_star_expression(expr, bound_expressions);
    } break;

    case ExprType::UNBOUND_FIELD: {
      return bind_unbound_field_expression(expr, bound_expressions);
    } break;

    case ExprType::UNBOUND_AGGREGATION: {
      return bind_aggregate_expression(expr, bound_expressions);
    } break;

    case ExprType::FIELD: {
      return bind_field_expression(expr, bound_expressions);
    } break;

    case ExprType::VALUE: {
      return bind_value_expression(expr, bound_expressions);
    } break;

    case ExprType::CAST: {
      return bind_cast_expression(expr, bound_expressions);
    } break;

    case ExprType::NULL_TEST: {
      return bind_null_test_expression(expr, bound_expressions);
    } break;

    case ExprType::COMPARISON: {
      return bind_comparison_expression(expr, bound_expressions);
    } break;

    case ExprType::CONJUNCTION: {
      return bind_conjunction_expression(expr, bound_expressions);
    } break;

    case ExprType::ARITHMETIC: {
      return bind_arithmetic_expression(expr, bound_expressions);
    } break;

    case ExprType::FUNCTION: {
      return bind_function_expression(expr, bound_expressions);
    } break;

    case ExprType::UNBOUND_SUBQUERY: {
      return bind_subquery_expression(expr, bound_expressions);
    } break;

    case ExprType::IN: {
      return bind_in_expression(expr, bound_expressions);
    } break;

    case ExprType::EXISTS: {
      return bind_exists_expression(expr, bound_expressions);
    } break;

    case ExprType::AGGREGATION: {
      ASSERT(false, "shouldn't be here");
    } break;

    default: {
      LOG_WARN("unknown expression type: %d", static_cast<int>(expr->type()));
      return RC::INTERNAL;
    }
  }
  return RC::INTERNAL;
}

RC ExpressionBinder::bind_star_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto star_expr = static_cast<StarExpr *>(expr.get());
  const char *alias = expr->name();
  if (alias != nullptr && alias[0] != '\0') {
    LOG_WARN("alias is not supported for star expression");
    return RC::UNSUPPORTED;
  }

  vector<const TableBinding *> tables_to_wildcard;

  const char *table_name = star_expr->table_name();
  if (!is_blank(table_name) && 0 != strcmp(table_name, "*")) {
    const TableBinding *binding = context_.find_table_binding(table_name);
    if (nullptr == binding) {
      LOG_INFO("no such table in from list: %s", table_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    tables_to_wildcard.push_back(binding);
  } else {
    const vector<TableBinding> &all_tables = context_.table_bindings();
    for (const TableBinding &binding : all_tables) {
      tables_to_wildcard.push_back(&binding);
    }
  }

  for (const TableBinding *binding : tables_to_wildcard) {
    wildcard_fields(*binding, bound_expressions);
  }

  return RC::SUCCESS;
}

RC ExpressionBinder::bind_unbound_field_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto unbound_field_expr = static_cast<UnboundFieldExpr *>(expr.get());

  const char *table_name = unbound_field_expr->table_name();
  const char *field_name = unbound_field_expr->field_name();

  const TableBinding *binding = nullptr;
  if (is_blank(table_name)) {
    const vector<TableBinding> &tables = context_.table_bindings();
    if (tables.size() != 1) {
      LOG_INFO("cannot determine table for field: %s", field_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    binding = &tables[0];
  } else {
    binding = context_.find_table_binding(table_name);
    if (nullptr == binding) {
      LOG_INFO("no such table in from list: %s", table_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }
  }

  Table *table = binding->table;

  if (0 == strcmp(field_name, "*")) {
    wildcard_fields(*binding, bound_expressions);
  } else {
    const FieldMeta *field_meta = table->table_meta().field(field_name);
    if (nullptr == field_meta) {
      LOG_INFO("no such field in table: %s.%s", table_name, field_name);
      return RC::SCHEMA_FIELD_MISSING;
    }

    Field      field(table, field_meta);
    if (!binding->alias.empty()) {
      field.set_alias(binding->alias);
    }
    FieldExpr *field_expr = new FieldExpr(field);

    const char *original_name = expr->name();
    bool        has_alias     = original_name != nullptr && original_name[0] != '\0';

    if (has_alias) {
      field_expr->set_name(original_name);
    } else if (!binding->alias.empty()) {
      field_expr->set_name(binding->alias + "." + field_name);
    } else {
      field_expr->set_name(field_name);
    }

    bound_expressions.emplace_back(field_expr);
  }

  return RC::SUCCESS;
}

RC ExpressionBinder::bind_field_expression(
    unique_ptr<Expression> &field_expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  bound_expressions.emplace_back(std::move(field_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_value_expression(
    unique_ptr<Expression> &value_expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  bound_expressions.emplace_back(std::move(value_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_cast_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto cast_expr = static_cast<CastExpr *>(expr.get());

  vector<unique_ptr<Expression>> child_bound_expressions;
  unique_ptr<Expression>        &child_expr = cast_expr->child();

  RC rc = bind_expression(child_expr, child_bound_expressions);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid children number of cast expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &child = child_bound_expressions[0];
  if (child.get() == child_expr.get()) {
    return RC::SUCCESS;
  }

  child_expr.reset(child.release());
  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_null_test_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (expr == nullptr) {
    return RC::SUCCESS;
  }
  auto null_expr = static_cast<NullTestExpr *>(expr.get());
  vector<unique_ptr<Expression>> child_bounds;
  unique_ptr<Expression>        &child_expr = null_expr->child();
  RC rc = bind_expression(child_expr, child_bounds);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  if (child_bounds.size() != 1) {
    LOG_WARN("invalid child number for null test expression: %zu", child_bounds.size());
    return RC::INVALID_ARGUMENT;
  }
  unique_ptr<Expression> &child = child_bounds[0];
  if (child.get() != child_expr.get()) {
    child_expr.reset(child.release());
  }
  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_comparison_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto comparison_expr = static_cast<ComparisonExpr *>(expr.get());

  vector<unique_ptr<Expression>> child_bound_expressions;
  unique_ptr<Expression>        &left_expr  = comparison_expr->left();
  unique_ptr<Expression>        &right_expr = comparison_expr->right();

  RC rc = bind_expression(left_expr, child_bound_expressions);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid left children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &left = child_bound_expressions[0];
  if (left.get() != left_expr.get()) {
    left_expr.reset(left.release());
  }

  child_bound_expressions.clear();
  rc = bind_expression(right_expr, child_bound_expressions);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid right children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &right = child_bound_expressions[0];
  if (right.get() != right_expr.get()) {
    right_expr.reset(right.release());
  }

  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_conjunction_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto conjunction_expr = static_cast<ConjunctionExpr *>(expr.get());

  vector<unique_ptr<Expression>>  child_bound_expressions;
  vector<unique_ptr<Expression>> &children = conjunction_expr->children();

  for (unique_ptr<Expression> &child_expr : children) {
    child_bound_expressions.clear();

    RC rc = bind_expression(child_expr, child_bound_expressions);
    if (rc != RC::SUCCESS) {
      return rc;
    }

    if (child_bound_expressions.size() != 1) {
      LOG_WARN("invalid children number of conjunction expression: %d", child_bound_expressions.size());
      return RC::INVALID_ARGUMENT;
    }

    unique_ptr<Expression> &child = child_bound_expressions[0];
    if (child.get() != child_expr.get()) {
      child_expr.reset(child.release());
    }
  }

  bound_expressions.emplace_back(std::move(expr));

  return RC::SUCCESS;
}

RC ExpressionBinder::bind_arithmetic_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto arithmetic_expr = static_cast<ArithmeticExpr *>(expr.get());

  vector<unique_ptr<Expression>> child_bound_expressions;
  unique_ptr<Expression>        &left_expr  = arithmetic_expr->left();
  unique_ptr<Expression>        &right_expr = arithmetic_expr->right();

  RC rc = bind_expression(left_expr, child_bound_expressions);
  if (OB_FAIL(rc)) {
    return rc;
  }

  if (child_bound_expressions.size() != 1) {
    LOG_WARN("invalid left children number of comparison expression: %d", child_bound_expressions.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &left = child_bound_expressions[0];
  if (left.get() != left_expr.get()) {
    left_expr.reset(left.release());
  }

  // 对于 NEGATIVE 类型，right_expr 可能为 nullptr
  if (right_expr != nullptr) {
    child_bound_expressions.clear();
    rc = bind_expression(right_expr, child_bound_expressions);
    if (OB_FAIL(rc)) {
      return rc;
    }

    if (child_bound_expressions.size() != 1) {
      LOG_WARN("invalid right children number of comparison expression: %d", child_bound_expressions.size());
      return RC::INVALID_ARGUMENT;
    }

    unique_ptr<Expression> &right = child_bound_expressions[0];
    if (right.get() != right_expr.get()) {
      right_expr.reset(right.release());
    }
  }

  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_function_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto function_expr = static_cast<FunctionExpr *>(expr.get());
  for (unique_ptr<Expression> &argument : function_expr->arguments()) {
    vector<unique_ptr<Expression>> child_bound_expressions;
    RC                           rc = bind_expression(argument, child_bound_expressions);
    if (rc != RC::SUCCESS) {
      return rc;
    }

    if (child_bound_expressions.size() != 1) {
      LOG_WARN("invalid children number of function expression: %d", child_bound_expressions.size());
      return RC::INVALID_ARGUMENT;
    }

    if (child_bound_expressions[0].get() != argument.get()) {
      argument.reset(child_bound_expressions[0].release());
    }
  }

  RC rc = validate_function_expression(*function_expr);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  bound_expressions.emplace_back(std::move(expr));
  return RC::SUCCESS;
}

RC check_aggregate_expression(AggregateExpr &expression)
{
  // 必须有一个子表达式
  Expression *child_expression = expression.child().get();
  if (nullptr == child_expression) {
    LOG_WARN("child expression of aggregate expression is null");
    return RC::INVALID_ARGUMENT;
  }

  // 校验数据类型与聚合类型是否匹配
  AggregateExpr::Type aggregate_type   = expression.aggregate_type();
  AttrType            child_value_type = child_expression->value_type();
  switch (aggregate_type) {
    case AggregateExpr::Type::SUM:
    case AggregateExpr::Type::AVG: {
      // 仅支持数值类型
      if (!is_numerical_type(child_value_type)) {
        LOG_WARN("invalid child value type for aggregate expression: %d", static_cast<int>(child_value_type));
        return RC::INVALID_ARGUMENT;
      }
    } break;

    case AggregateExpr::Type::COUNT:
    case AggregateExpr::Type::MAX:
    case AggregateExpr::Type::MIN: {
      // 任何类型都支持
    } break;
  }

  // 子表达式中不能再包含聚合表达式
  function<RC(unique_ptr<Expression>&)> check_aggregate_expr = [&](unique_ptr<Expression> &expr) -> RC {
    RC rc = RC::SUCCESS;
    if (expr->type() == ExprType::AGGREGATION) {
      LOG_WARN("aggregate expression cannot be nested");
      return RC::INVALID_ARGUMENT;
    }
    rc = ExpressionIterator::iterate_child_expr(*expr, check_aggregate_expr);
    return rc;
  };

  RC rc = ExpressionIterator::iterate_child_expr(expression, check_aggregate_expr);

  return rc;
}

RC ExpressionBinder::bind_aggregate_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (nullptr == expr) {
    return RC::SUCCESS;
  }

  auto unbound_aggregate_expr = static_cast<UnboundAggregateExpr *>(expr.get());
  const char *aggregate_name = unbound_aggregate_expr->aggregate_name();
  AggregateExpr::Type aggregate_type;
  RC rc = AggregateExpr::type_from_string(aggregate_name, aggregate_type);
  if (OB_FAIL(rc)) {
    LOG_WARN("invalid aggregate name: %s", aggregate_name);
    return rc;
  }

  auto &arguments = unbound_aggregate_expr->arguments();
  if (arguments.empty()) {
    LOG_WARN("aggregate expression needs at least one argument");
    return RC::INVALID_ARGUMENT;
  }

  if (arguments.size() != 1) {
    LOG_WARN("aggregate expression only supports single argument currently, got %zu", arguments.size());
    return RC::INVALID_ARGUMENT;
  }

  unique_ptr<Expression> &child_expr = arguments[0];
  vector<unique_ptr<Expression>> child_bound_expressions;

  if (child_expr->type() == ExprType::STAR) {
    if (aggregate_type != AggregateExpr::Type::COUNT) {
      LOG_WARN("aggregate %s does not support '*' argument", aggregate_name);
      return RC::INVALID_ARGUMENT;
    }
    child_expr.reset(new ValueExpr(Value(1)));
  } else {
    rc = bind_expression(child_expr, child_bound_expressions);
    if (OB_FAIL(rc)) {
      return rc;
    }

    if (child_bound_expressions.size() != 1) {
      LOG_WARN("invalid children number of aggregate expression: %d", child_bound_expressions.size());
      return RC::INVALID_ARGUMENT;
    }

    if (child_bound_expressions[0].get() != child_expr.get()) {
      child_expr.reset(child_bound_expressions[0].release());
    }
  }

  auto aggregate_expr = make_unique<AggregateExpr>(aggregate_type, std::move(child_expr));
  aggregate_expr->set_name(unbound_aggregate_expr->name());
  rc = check_aggregate_expression(*aggregate_expr);
  if (OB_FAIL(rc)) {
    return rc;
  }

  bound_expressions.emplace_back(std::move(aggregate_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_subquery_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (expr == nullptr) {
    return RC::SUCCESS;
  }

  if (db_ == nullptr) {
    LOG_WARN("database is null when binding subquery expression");
    return RC::INTERNAL;
  }

  auto unbound_subquery = static_cast<UnboundSubqueryExpr *>(expr.get());
  auto select_sql_clone = clone_select_sql_node(*unbound_subquery->select_sql());
  if (!select_sql_clone) {
    LOG_WARN("failed to clone select sql node for subquery binding");
    return RC::NOMEM;
  }

  Stmt *stmt = nullptr;
  RC    rc   = SelectStmt::create(db_, *select_sql_clone, stmt, &context_);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to create select stmt for subquery. rc=%s", strrc(rc));
    return rc;
  }

  unique_ptr<SelectStmt> select_stmt(static_cast<SelectStmt *>(stmt));
  auto &query_exprs = select_stmt->query_expressions();
  if (query_exprs.empty()) {
    LOG_WARN("subquery must return at least one column");
    return RC::INVALID_ARGUMENT;
  }

  if (unbound_subquery->require_single_column() && query_exprs.size() != 1) {
    LOG_WARN("subquery must return exactly one column, but got %zu", query_exprs.size());
    return RC::INVALID_ARGUMENT;
  }

  AttrType attr_type = query_exprs[0]->value_type();
  int      val_len   = query_exprs[0]->value_length();

  auto subquery_expr =
      make_unique<SubqueryExpr>(unbound_subquery->select_sql(), db_, convert_subquery_type(unbound_subquery->subquery_type()));
  subquery_expr->set_value_type(attr_type);
  subquery_expr->set_result_length(val_len);
  subquery_expr->set_name(unbound_subquery->name());
  vector<TableBinding> correlated_bindings;
  context_.collect_bindings(correlated_bindings);
  subquery_expr->set_correlated_bindings(std::move(correlated_bindings));

  bound_expressions.emplace_back(std::move(subquery_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_in_expression(unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (expr == nullptr) {
    return RC::SUCCESS;
  }

  auto in_expr = static_cast<InExpr *>(expr.get());

  vector<unique_ptr<Expression>> bound_test_exprs;
  RC rc = bind_expression(in_expr->test_expr(), bound_test_exprs);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (bound_test_exprs.size() != 1) {
    LOG_WARN("invalid bound expression count for IN lhs: %zu", bound_test_exprs.size());
    return RC::INVALID_ARGUMENT;
  }
  unique_ptr<Expression> bound_test_expr = std::move(bound_test_exprs[0]);

  vector<unique_ptr<Expression>> bound_values;
  bound_values.reserve(in_expr->value_list().size());
  for (unique_ptr<Expression> &value_expr : in_expr->value_list()) {
    vector<unique_ptr<Expression>> child_bound;
    rc = bind_expression(value_expr, child_bound);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (child_bound.size() != 1) {
      LOG_WARN("IN list expression expands to %zu expressions", child_bound.size());
      return RC::INVALID_ARGUMENT;
    }
    bound_values.emplace_back(std::move(child_bound[0]));
  }

  unique_ptr<Expression> bound_subquery;
  if (in_expr->subquery_expr()) {
    vector<unique_ptr<Expression>> subquery_bound;
    rc = bind_expression(in_expr->subquery_expr(), subquery_bound);
    if (OB_FAIL(rc)) {
      return rc;
    }
    if (subquery_bound.size() != 1) {
      LOG_WARN("subquery in IN clause expands to %zu expressions", subquery_bound.size());
      return RC::INVALID_ARGUMENT;
    }
    bound_subquery = std::move(subquery_bound[0]);
  }

  auto bound_in_expr = make_unique<InExpr>(std::move(bound_test_expr), std::move(bound_values), std::move(bound_subquery), in_expr->mode());
  bound_in_expr->set_name(in_expr->name());
  bound_expressions.emplace_back(std::move(bound_in_expr));
  return RC::SUCCESS;
}

RC ExpressionBinder::bind_exists_expression(
    unique_ptr<Expression> &expr, vector<unique_ptr<Expression>> &bound_expressions)
{
  if (expr == nullptr) {
    return RC::SUCCESS;
  }

  auto exists_expr = static_cast<ExistsExpr *>(expr.get());
  if (!exists_expr->subquery_expr()) {
    LOG_WARN("exists expression subquery is null");
    return RC::INVALID_ARGUMENT;
  }

  vector<unique_ptr<Expression>> bound_subquery;
  RC rc = bind_expression(exists_expr->subquery_expr(), bound_subquery);
  if (OB_FAIL(rc)) {
    return rc;
  }
  if (bound_subquery.size() != 1) {
    LOG_WARN("exists subquery binding produced %zu expressions", bound_subquery.size());
    return RC::INVALID_ARGUMENT;
  }

  auto bound_exists =
      make_unique<ExistsExpr>(std::move(bound_subquery[0]), exists_expr->negated());
  bound_exists->set_name(exists_expr->name());
  bound_expressions.emplace_back(std::move(bound_exists));
  return RC::SUCCESS;
}
