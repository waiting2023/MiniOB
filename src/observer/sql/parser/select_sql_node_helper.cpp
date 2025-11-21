/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sql/parser/select_sql_node_helper.h"

#include "sql/expr/expression.h"

using namespace std;

namespace {

void clone_expression_vector(const vector<unique_ptr<Expression>> &src, vector<unique_ptr<Expression>> &dst)
{
  dst.reserve(src.size());
  for (const unique_ptr<Expression> &expr : src) {
    if (expr) {
      dst.emplace_back(expr->copy());
    } else {
      dst.emplace_back(nullptr);
    }
  }
}

ConditionSqlNode clone_condition(const ConditionSqlNode &condition)
{
  ConditionSqlNode cloned = condition;
  if (condition.expression != nullptr) {
    cloned.expression = condition.expression->copy().release();
  } else {
    cloned.expression = nullptr;
  }
  return cloned;
}

}  // namespace

unique_ptr<SelectSqlNode> clone_select_sql_node(const SelectSqlNode &node)
{
  auto cloned = make_unique<SelectSqlNode>();

  cloned->relations = node.relations;
  cloned->joins.reserve(node.joins.size());
  for (const JoinSqlNode &join : node.joins) {
    JoinSqlNode new_join;
    new_join.table_name = join.table_name;
    new_join.alias      = join.alias;
    clone_expression_vector(join.on_conditions, new_join.on_conditions);
    cloned->joins.emplace_back(std::move(new_join));
  }

  clone_expression_vector(node.expressions, cloned->expressions);
  clone_expression_vector(node.where_conditions, cloned->where_conditions);
  clone_expression_vector(node.group_by, cloned->group_by);

  cloned->conditions.reserve(node.conditions.size());
  for (const ConditionSqlNode &condition : node.conditions) {
    cloned->conditions.emplace_back(clone_condition(condition));
  }

  cloned->having_conditions.reserve(node.having_conditions.size());
  for (const ConditionSqlNode &condition : node.having_conditions) {
    cloned->having_conditions.emplace_back(clone_condition(condition));
  }

  return cloned;
}
