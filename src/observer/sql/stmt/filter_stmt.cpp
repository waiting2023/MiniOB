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
// Created by Wangyunlai on 2022/5/22.
//

#include "sql/stmt/filter_stmt.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "common/sys/rc.h"
#include "storage/db/db.h"
#include "storage/table/table.h"
#include "sql/parser/expression_binder.h"
#include "sql/expr/expression_iterator.h"

namespace {

bool contains_aggregate_expression(Expression &expr)
{
  if (expr.type() == ExprType::AGGREGATION) {
    return true;
  }

  bool found = false;
  auto callback = [&](unique_ptr<Expression> &child) -> RC {
    if (child == nullptr || found) {
      return RC::SUCCESS;
    }
    if (contains_aggregate_expression(*child)) {
      found = true;
    }
    return RC::SUCCESS;
  };
  ExpressionIterator::iterate_child_expr(expr, callback);
  return found;
}

bool is_null_value_expression(Expression &expr)
{
  if (expr.type() != ExprType::VALUE) {
    return false;
  }
  auto &value_expr = static_cast<ValueExpr &>(expr);
  return value_expr.get_value().is_null();
}

void normalize_null_comparison(unique_ptr<Expression> &expr)
{
  if (expr == nullptr) {
    return;
  }

  if (expr->type() == ExprType::COMPARISON) {
    auto comparison_expr = static_cast<ComparisonExpr *>(expr.get());
    bool left_is_null    = comparison_expr->left() != nullptr && is_null_value_expression(*comparison_expr->left());
    bool right_is_null   = comparison_expr->right() != nullptr && is_null_value_expression(*comparison_expr->right());
    if (left_is_null || right_is_null) {
      Value bool_value;
      bool_value.set_boolean(false);
      expr.reset(new ValueExpr(bool_value));
      return;
    }
  } else if (expr->type() == ExprType::CONJUNCTION) {
    auto conjunction_expr = static_cast<ConjunctionExpr *>(expr.get());
    for (auto &child : conjunction_expr->children()) {
      normalize_null_comparison(child);
    }
  }
}

}  // namespace

FilterStmt::~FilterStmt()
{
  for (FilterUnit *unit : filter_units_) {
    delete unit;
  }
  filter_units_.clear();
}

RC FilterStmt::create(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    BinderContext *binder_context,
    const ConditionSqlNode *conditions, int condition_num, FilterStmt *&stmt)
{
  RC rc = RC::SUCCESS;
  stmt  = nullptr;

  FilterStmt *tmp_stmt = new FilterStmt();
  for (int i = 0; i < condition_num; i++) {
    // 检查是否是表达式形式的条件
    if (conditions[i].expression != nullptr) {
      // 使用 ExpressionBinder 绑定表达式
      ExpressionBinder expression_binder(*binder_context, db);
      vector<unique_ptr<Expression>> bound_expressions;
      
      // 将原始 Expression* 转换为 unique_ptr 进行绑定
      unique_ptr<Expression> expr(conditions[i].expression);
      rc = expression_binder.bind_expression(expr, bound_expressions);
      
      if (rc != RC::SUCCESS) {
        delete tmp_stmt;
        LOG_WARN("failed to bind expression. condition index=%d", i);
        return rc;
      }

      // 将绑定后的表达式添加到表达式过滤器列表
      for (auto &bound_expr : bound_expressions) {
        normalize_null_comparison(bound_expr);
        if (contains_aggregate_expression(*bound_expr)) {
          delete tmp_stmt;
          LOG_WARN("aggregate expression is not allowed in WHERE clause");
          return RC::UNSUPPORTED;
        }
        tmp_stmt->expression_filters_.push_back(std::move(bound_expr));
      }
    } else {
      // 旧格式的条件，使用 FilterUnit
      FilterUnit *filter_unit = nullptr;

      rc = create_filter_unit(db, default_table, tables, binder_context, conditions[i], filter_unit);
      if (rc != RC::SUCCESS) {
        delete tmp_stmt;
        LOG_WARN("failed to create filter unit. condition index=%d", i);
        return rc;
      }
      tmp_stmt->filter_units_.push_back(filter_unit);
    }
  }

  stmt = tmp_stmt;
  return rc;
}

RC get_table_and_field(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    const RelAttrSqlNode &attr, Table *&table, const FieldMeta *&field, string &table_alias,
    BinderContext *binder_context)
{
  table_alias.clear();
  if (common::is_blank(attr.relation_name.c_str())) {
    table = default_table;
  } else if (nullptr != tables) {
    auto iter = tables->find(attr.relation_name);
    if (iter != tables->end()) {
      table = iter->second;
    }
  }

  if (nullptr == table && binder_context != nullptr && !common::is_blank(attr.relation_name.c_str())) {
    table = binder_context->find_table(attr.relation_name.c_str());
  }

  if (nullptr == table) {
    table = db->find_table(attr.relation_name.c_str());
  }

  if (nullptr == table) {
    LOG_WARN("No such table: attr.relation_name: %s", attr.relation_name.c_str());
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }

  field = table->table_meta().field(attr.attribute_name.c_str());
  if (nullptr == field) {
    LOG_WARN("no such field in table: table %s, field %s", table->name(), attr.attribute_name.c_str());
    table = nullptr;
    return RC::SCHEMA_FIELD_NOT_EXIST;
  }

  if (!common::is_blank(attr.relation_name.c_str())) {
    if (binder_context != nullptr) {
      const TableBinding *binding = binder_context->find_table_binding(attr.relation_name.c_str());
      if (binding != nullptr) {
        table_alias = binding->alias;
      }
    }
  } else if (binder_context != nullptr) {
    const TableBinding *binding = binder_context->find_table_binding_by_table(table);
    if (binding != nullptr) {
      table_alias = binding->alias;
    }
  }

  return RC::SUCCESS;
}

RC FilterStmt::create_filter_unit(Db *db, Table *default_table, unordered_map<string, Table *> *tables,
    BinderContext *binder_context,
    const ConditionSqlNode &condition, FilterUnit *&filter_unit)
{
  RC rc = RC::SUCCESS;

  CompOp comp = condition.comp;
  if (comp < EQUAL_TO || comp >= NO_OP) {
    LOG_WARN("invalid compare operator : %d", comp);
    return RC::INVALID_ARGUMENT;
  }

  filter_unit = new FilterUnit;

  if (condition.left_is_attr) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    string           table_alias;
    rc = get_table_and_field(db, default_table, tables, condition.left_attr, table, field, table_alias, binder_context);
    if (rc != RC::SUCCESS) {
      LOG_WARN("cannot find attr");
      return rc;
    }
    FilterObj filter_obj;
    Field field_obj(table, field);
    if (!table_alias.empty()) {
      field_obj.set_alias(table_alias);
    }
    filter_obj.init_attr(field_obj);
    filter_unit->set_left(filter_obj);
  } else {
    FilterObj filter_obj;
    filter_obj.init_value(condition.left_value);
    filter_unit->set_left(filter_obj);
  }

  if (condition.right_is_attr) {
    Table           *table = nullptr;
    const FieldMeta *field = nullptr;
    string           table_alias;
    rc = get_table_and_field(db, default_table, tables, condition.right_attr, table, field, table_alias, binder_context);
    if (rc != RC::SUCCESS) {
      LOG_WARN("cannot find attr");
      return rc;
    }
    FilterObj filter_obj;
    Field field_obj(table, field);
    if (!table_alias.empty()) {
      field_obj.set_alias(table_alias);
    }
    filter_obj.init_attr(field_obj);
    filter_unit->set_right(filter_obj);
  } else {
    FilterObj filter_obj;
    filter_obj.init_value(condition.right_value);
    filter_unit->set_right(filter_obj);
  }

  filter_unit->set_comp(comp);

  // 检查两个类型是否能够比较
  return rc;
}
