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

#include "sql/stmt/update_stmt.h"
#include <functional>
#include "common/log/log.h"
#include "sql/stmt/filter_stmt.h"
#include "storage/db/db.h"
#include "storage/table/table.h"
#include "sql/parser/expression_binder.h"
#include "sql/expr/expression_iterator.h"

UpdateStmt::UpdateStmt(Table *table,
    std::vector<const FieldMeta *> &&fields,
    std::vector<std::unique_ptr<Expression>> &&expressions,
    FilterStmt *filter_stmt)
    : table_(table), fields_(std::move(fields)), expressions_(std::move(expressions)), filter_stmt_(filter_stmt)
{
}

UpdateStmt::~UpdateStmt()
{
  if (nullptr != filter_stmt_) {
    delete filter_stmt_;
    filter_stmt_ = nullptr;
  }
}

RC UpdateStmt::create(Db *db, UpdateSqlNode &update_sql, Stmt *&stmt)
{
  const char *table_name = update_sql.relation_name.c_str();
  if (nullptr == db || nullptr == table_name) {
    LOG_WARN("invalid argument. db=%p, table_name=%p", db, table_name);
    return RC::INVALID_ARGUMENT;
  }

  // check whether the table exists
  Table *table = db->find_table(table_name);
  if (nullptr == table) {
    LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name);
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }

  if (update_sql.assignments.empty()) {
    LOG_WARN("no update assignment");
    return RC::INVALID_ARGUMENT;
  }

  BinderContext binder_context;
  binder_context.add_table(table);
  ExpressionBinder expression_binder(binder_context, db);

  std::vector<const FieldMeta *>            fields;
  std::vector<std::unique_ptr<Expression>>  expressions;
  fields.reserve(update_sql.assignments.size());
  expressions.reserve(update_sql.assignments.size());

  auto contains_aggregate_expression = [&](Expression &expr) -> bool {
    if (expr.type() == ExprType::AGGREGATION) {
      return true;
    }
    bool found = false;
    std::function<RC(unique_ptr<Expression> &)> callback;
    callback = [&](unique_ptr<Expression> &child) -> RC {
      if (child == nullptr || found) {
        return RC::SUCCESS;
      }
      if (child->type() == ExprType::AGGREGATION) {
        found = true;
        return RC::SUCCESS;
      }
      return ExpressionIterator::iterate_child_expr(*child, callback);
    };

    ExpressionIterator::iterate_child_expr(expr, callback);
    return found;
  };

  for (UpdateAssignSqlNode &assignment : update_sql.assignments) {
    const FieldMeta *field_meta = table->table_meta().field(assignment.attribute_name.c_str());
    if (nullptr == field_meta) {
      LOG_WARN("no such field. db=%s, table=%s, field=%s", db->name(), table_name, assignment.attribute_name.c_str());
      return RC::SCHEMA_FIELD_NOT_EXIST;
    }

    unique_ptr<Expression> assign_expr = std::move(assignment.expression);
    if (!assign_expr) {
      LOG_WARN("assignment expression is null");
      return RC::INVALID_ARGUMENT;
    }

    vector<unique_ptr<Expression>> bound_exprs;
    RC rc = expression_binder.bind_expression(assign_expr, bound_exprs);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to bind update assignment expression. rc=%s", strrc(rc));
      return rc;
    }
    if (bound_exprs.size() != 1) {
      LOG_WARN("assignment expression expands to %zu expressions", bound_exprs.size());
      return RC::INVALID_ARGUMENT;
    }
    unique_ptr<Expression> &bound_expr = bound_exprs[0];
    if (contains_aggregate_expression(*bound_expr)) {
      LOG_WARN("aggregate expression is not allowed in UPDATE assignment");
      return RC::UNSUPPORTED;
    }

    fields.push_back(field_meta);
    expressions.emplace_back(std::move(bound_expr));
  }

  // create filter statement
  unordered_map<string, Table *> table_map;
  table_map.insert(pair<string, Table *>(string(table_name), table));

  FilterStmt *filter_stmt = nullptr;
  RC          rc          = FilterStmt::create(
      db, table, &table_map, &binder_context, update_sql.conditions.data(), static_cast<int>(update_sql.conditions.size()), filter_stmt);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to create filter statement. rc=%d:%s", rc, strrc(rc));
    return rc;
  }

  stmt = new UpdateStmt(table, std::move(fields), std::move(expressions), filter_stmt);
  return rc;
}
