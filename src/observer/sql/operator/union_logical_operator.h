/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include "sql/operator/logical_operator.h"

class UnionLogicalOperator : public LogicalOperator
{
public:
  enum class UnionMode
  {
    DISTINCT,
    ALL
  };

  UnionLogicalOperator()          = default;
  virtual ~UnionLogicalOperator() = default;

  LogicalOperatorType type() const override { return LogicalOperatorType::UNION; }

  void add_union_child(unique_ptr<LogicalOperator> oper, UnionMode mode);

  const vector<UnionMode> &union_modes() const { return union_modes_; }

private:
  vector<UnionMode> union_modes_;
};
