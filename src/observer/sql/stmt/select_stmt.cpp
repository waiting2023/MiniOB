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
// Created by Wangyunlai on 2022/6/6.
//

#include <unordered_set>
#include <algorithm>

#include "sql/stmt/select_stmt.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "sql/stmt/filter_stmt.h"
#include "storage/db/db.h"
#include "storage/table/table.h"
#include "sql/parser/expression_binder.h"

using namespace std;
using namespace common;

SelectStmt::~SelectStmt()
{
  if (nullptr != filter_stmt_) {
    delete filter_stmt_;
    filter_stmt_ = nullptr;
  }
}

RC SelectStmt::create(Db *db, SelectSqlNode &select_sql, Stmt *&stmt, const BinderContext *parent_context)
{
  if (nullptr == db) {
    LOG_WARN("invalid argument. db is null");
    return RC::INVALID_ARGUMENT;
  }

  BinderContext binder_context(parent_context);

  // collect tables in `from` statement (implicit joins)
  vector<Table *>                tables;
  vector<string>                 table_aliases;
  unordered_map<string, Table *> table_map;
  table_aliases.reserve(select_sql.relations.size() + select_sql.joins.size());
  std::unordered_set<string> alias_guard;
  alias_guard.reserve(select_sql.relations.size() + select_sql.joins.size());

  auto ensure_unique_alias = [&](const string &alias) -> RC {
    if (alias.empty()) {
      return RC::SUCCESS;
    }
    string normalized = alias;
    str_to_lower(normalized);
    if (!alias_guard.insert(normalized).second) {
      LOG_WARN("duplicate table alias detected: %s", alias.c_str());
      return RC::INVALID_ARGUMENT;
    }
    return RC::SUCCESS;
  };

  for (size_t i = 0; i < select_sql.relations.size(); i++) {
    const RelationSqlNode &relation_node = select_sql.relations[i];
    const char *table_name = relation_node.relation_name.c_str();
    if (nullptr == table_name) {
      LOG_WARN("invalid argument. relation name is null. index=%d", i);
      return RC::INVALID_ARGUMENT;
    }

    Table *table = db->find_table(table_name);
    if (nullptr == table) {
      LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name);
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    RC rc = ensure_unique_alias(relation_node.alias);
    if (OB_FAIL(rc)) {
      return rc;
    }

    binder_context.add_table(table, relation_node.alias);
    tables.push_back(table);
    table_aliases.push_back(relation_node.alias);
    table_map.insert({table_name, table});
    if (!relation_node.alias.empty()) {
      table_map[relation_node.alias] = table;
    }
  }

  // collect tables in `INNER JOIN` statements
  // 注意：joins中可能包含没有ON条件的表（混合语法中的逗号分隔表）
  vector<vector<unique_ptr<Expression>>> join_conditions;
  size_t implicit_join_from_mixed_syntax = 0;  // 混合语法中的隐式连接数量
  
  if (select_sql.joins.size() > 1) {
    std::reverse(select_sql.joins.begin(), select_sql.joins.end());
  }
  LOG_INFO("SelectStmt: Processing %zu joins", select_sql.joins.size());
  for (size_t i = 0; i < select_sql.joins.size(); i++) {
    const string &table_name = select_sql.joins[i].table_name;
    if (table_name.empty()) {
      LOG_WARN("invalid argument. join table name is empty. index=%d", i);
      return RC::INVALID_ARGUMENT;
    }

    Table *table = db->find_table(table_name.c_str());
    if (nullptr == table) {
      LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name.c_str());
      return RC::SCHEMA_TABLE_NOT_EXIST;
    }

    RC rc = ensure_unique_alias(select_sql.joins[i].alias);
    if (OB_FAIL(rc)) {
      return rc;
    }

    binder_context.add_table(table, select_sql.joins[i].alias);
    tables.push_back(table);
    table_aliases.push_back(select_sql.joins[i].alias);
    table_map.insert({table_name, table});
    if (!select_sql.joins[i].alias.empty()) {
      table_map[select_sql.joins[i].alias] = table;
    }

    // 检查是否有ON条件
    LOG_INFO("SelectStmt: Join %zu has %zu on_conditions", i, select_sql.joins[i].on_conditions.size());
    if (select_sql.joins[i].on_conditions.empty()) {
      // 没有ON条件，这是混合语法中的隐式连接
      implicit_join_from_mixed_syntax++;
      // 添加一个空的条件列表来保持索引对应关系
      join_conditions.push_back(vector<unique_ptr<Expression>>());
      LOG_INFO("SelectStmt: Join %zu is implicit (no ON conditions)", i);
    } else {
      // 有ON条件，绑定JOIN条件表达式
      vector<unique_ptr<Expression>> bound_join_conditions;
      ExpressionBinder expression_binder(binder_context, db);
      for (unique_ptr<Expression> &expression : select_sql.joins[i].on_conditions) {
        RC rc = expression_binder.bind_expression(expression, bound_join_conditions);
        if (OB_FAIL(rc)) {
          LOG_INFO("bind join condition expression failed. rc=%s", strrc(rc));
          return rc;
        }
      }
      LOG_INFO("SelectStmt: Join %zu has %zu bound conditions", i, bound_join_conditions.size());
      join_conditions.push_back(std::move(bound_join_conditions));
    }
  }

  for (const auto &join_condition_list : join_conditions) {
    for (const auto &expr : join_condition_list) {
      if (expr != nullptr && expr->value_type() == AttrType::BOOLEANS) {
        ConditionSqlNode join_condition;
        join_condition.left_is_attr  = 0;
        join_condition.right_is_attr = 0;
        join_condition.comp          = NO_OP;
        join_condition.expression    = expr->copy().release();
        select_sql.conditions.push_back(std::move(join_condition));
      }
    }
  }

  // collect query fields in `select` statement
  vector<unique_ptr<Expression>> bound_expressions;
  ExpressionBinder expression_binder(binder_context, db);
  
  for (unique_ptr<Expression> &expression : select_sql.expressions) {
    RC rc = expression_binder.bind_expression(expression, bound_expressions);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind expression failed. rc=%s", strrc(rc));
      return rc;
    }
  }

  vector<unique_ptr<Expression>> group_by_expressions;
  for (unique_ptr<Expression> &expression : select_sql.group_by) {
    RC rc = expression_binder.bind_expression(expression, group_by_expressions);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind expression failed. rc=%s", strrc(rc));
      return rc;
    }
  }

  vector<unique_ptr<Expression>> having_expressions;
  for (ConditionSqlNode &condition : select_sql.having_conditions) {
    if (condition.expression == nullptr) {
      LOG_WARN("having clause currently only supports expression predicates");
      return RC::UNSUPPORTED;
    }

    unique_ptr<Expression> expr(condition.expression);
    condition.expression = nullptr;
    vector<unique_ptr<Expression>> bound_having_exprs;
    RC rc = expression_binder.bind_expression(expr, bound_having_exprs);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind having expression failed. rc=%s", strrc(rc));
      return rc;
    }

    if (bound_having_exprs.size() != 1) {
      LOG_WARN("invalid having expression count: %d", bound_having_exprs.size());
      return RC::INVALID_ARGUMENT;
    }

    having_expressions.emplace_back(bound_having_exprs[0].release());
  }

  vector<SelectStmt::OrderByExpr> order_by_expressions;
  for (OrderBySqlNode &order_by_node : select_sql.order_bys) {
    if (order_by_node.expression == nullptr) {
      LOG_WARN("order by expression is null");
      return RC::INVALID_ARGUMENT;
    }

    vector<unique_ptr<Expression>> bound_order_exprs;
    RC rc = expression_binder.bind_expression(order_by_node.expression, bound_order_exprs);
    if (OB_FAIL(rc)) {
      LOG_INFO("bind order by expression failed. rc=%s", strrc(rc));
      return rc;
    }

    if (bound_order_exprs.size() != 1) {
      LOG_WARN("order by expression expands to %d expressions", bound_order_exprs.size());
      return RC::INVALID_ARGUMENT;
    }

    SelectStmt::OrderByExpr order_expr;
    order_expr.expression = std::move(bound_order_exprs[0]);
    order_expr.asc        = order_by_node.asc;
    order_by_expressions.emplace_back(std::move(order_expr));
  }

  Table *default_table = nullptr;
  if (tables.size() == 1) {
    default_table = tables[0];
  }

  // create filter statement in `where` statement
  FilterStmt *filter_stmt = nullptr;
  RC          rc          = FilterStmt::create(db,
      default_table,
      &table_map,
      &binder_context,
      select_sql.conditions.data(),
      static_cast<int>(select_sql.conditions.size()),
      filter_stmt);
  if (rc != RC::SUCCESS) {
    LOG_WARN("cannot construct filter stmt");
    return rc;
  }
  // everything alright
  SelectStmt *select_stmt = new SelectStmt();

  select_stmt->tables_.swap(tables);
  select_stmt->table_aliases_.swap(table_aliases);
  select_stmt->query_expressions_.swap(bound_expressions);
  select_stmt->filter_stmt_ = filter_stmt;
  select_stmt->group_by_.swap(group_by_expressions);
  select_stmt->having_expressions_.swap(having_expressions);
  select_stmt->order_bys_.swap(order_by_expressions);
  select_stmt->join_conditions_.swap(join_conditions);
  // implicit_join_count 包括FROM子句中的隐式连接和混合语法中的隐式连接
  select_stmt->implicit_join_count_ = select_sql.relations.size() + implicit_join_from_mixed_syntax;
  stmt                      = select_stmt;
  return RC::SUCCESS;
}

RC SetSelectStmt::create(
    Db *db, SetQuerySqlNode &set_query_sql, Stmt *&stmt, const BinderContext *parent_context)
{
  stmt = nullptr;
  unique_ptr<SetSelectStmt> set_stmt = make_unique<SetSelectStmt>();

  auto create_single_select = [&](SelectSqlNode &node, unique_ptr<SelectStmt> &out_select) -> RC {
    Stmt *single_stmt = nullptr;
    RC    rc          = SelectStmt::create(db, node, single_stmt, parent_context);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    out_select.reset(static_cast<SelectStmt *>(single_stmt));
    return RC::SUCCESS;
  };

  unique_ptr<SelectStmt> first_select;
  if (!set_query_sql.first) {
    LOG_WARN("set query first select is null");
    return RC::INVALID_ARGUMENT;
  }

  RC rc = create_single_select(*set_query_sql.first, first_select);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  set_stmt->selects_.emplace_back(std::move(first_select));

  size_t column_count = set_stmt->selects_.front()->query_expressions().size();
  for (SetOperatorSqlNode &op : set_query_sql.unions) {
    if (!op.select) {
      LOG_WARN("union branch select is null");
      return RC::INVALID_ARGUMENT;
    }
    unique_ptr<SelectStmt> child_select;
    rc = create_single_select(*op.select, child_select);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    set_stmt->selects_.emplace_back(std::move(child_select));
    if (set_stmt->selects_.back()->query_expressions().size() != column_count) {
      LOG_WARN("union branches have different column counts. expected=%zu, actual=%zu",
          column_count,
          set_stmt->selects_.back()->query_expressions().size());
      return RC::INVALID_ARGUMENT;
    }
    set_stmt->union_modes_.push_back(op.union_all ? SetSelectStmt::UnionMode::ALL
                                                  : SetSelectStmt::UnionMode::DISTINCT);
  }

  stmt = set_stmt.release();
  return RC::SUCCESS;
}
