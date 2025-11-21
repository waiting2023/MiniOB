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
// Created by Wangyunlai on 2022/6/5.
//

#pragma once

#include "common/lang/string.h"
#include "common/sys/rc.h"
#include "sql/stmt/stmt.h"
#include "storage/field/field.h"

class FieldMeta;
class FilterStmt;
class Db;
class Table;
class BinderContext;

/**
 * @brief 表示select语句
 * @ingroup Statement
 */
class SelectStmt : public Stmt
{
public:
  struct OrderByExpr
  {
    unique_ptr<Expression> expression;
    bool                   asc = true;
  };

  SelectStmt() = default;
  ~SelectStmt() override;

  StmtType type() const override { return StmtType::SELECT; }

public:
  static RC create(Db *db, SelectSqlNode &select_sql, Stmt *&stmt, const BinderContext *parent_context = nullptr);

public:
  const vector<Table *> &tables() const { return tables_; }
  const vector<string>  &table_aliases() const { return table_aliases_; }
  FilterStmt            *filter_stmt() const { return filter_stmt_; }

  vector<unique_ptr<Expression>> &query_expressions() { return query_expressions_; }
  vector<unique_ptr<Expression>> &group_by() { return group_by_; }
  vector<unique_ptr<Expression>> &having_expressions() { return having_expressions_; }
  vector<vector<unique_ptr<Expression>>> &join_conditions() { return join_conditions_; }
  vector<OrderByExpr> &order_bys() { return order_bys_; }
  const vector<OrderByExpr> &order_bys() const { return order_bys_; }
  size_t implicit_join_count() const { return implicit_join_count_; }

private:
  vector<unique_ptr<Expression>> query_expressions_;
  vector<Table *>                tables_;
  vector<string>                 table_aliases_;
  FilterStmt                    *filter_stmt_ = nullptr;
  vector<unique_ptr<Expression>> group_by_;
  vector<unique_ptr<Expression>> having_expressions_;
  vector<vector<unique_ptr<Expression>>> join_conditions_;  ///< JOIN条件，每个元素对应一个JOIN的ON条件列表
  vector<OrderByExpr>            order_bys_;
  size_t implicit_join_count_ = 0;  ///< 隐式连接的表数量（relations的数量）
};

class SetSelectStmt : public Stmt
{
public:
  enum class UnionMode
  {
    DISTINCT,
    ALL
  };

  SetSelectStmt()  = default;
  ~SetSelectStmt() override = default;

  StmtType type() const override { return StmtType::SET_SELECT; }

  static RC create(
      Db *db, SetQuerySqlNode &set_query_sql, Stmt *&stmt, const BinderContext *parent_context = nullptr);

  const vector<unique_ptr<SelectStmt>> &selects() const { return selects_; }
  const vector<UnionMode> &union_modes() const { return union_modes_; }

private:
  vector<unique_ptr<SelectStmt>> selects_;
  vector<UnionMode>              union_modes_;
};
