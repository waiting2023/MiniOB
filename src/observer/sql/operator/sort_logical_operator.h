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

/**
 * @brief 排序逻辑算子
 */
class SortLogicalOperator : public LogicalOperator
{
public:
  struct OrderItem
  {
    std::unique_ptr<Expression> expr;
    bool                        asc = true;
  };

public:
  SortLogicalOperator()          = default;
  virtual ~SortLogicalOperator() = default;

  LogicalOperatorType type() const override { return LogicalOperatorType::SORT; }

  void add_order_by(std::unique_ptr<Expression> expr, bool asc);
  vector<OrderItem> &order_items() { return order_items_; }

private:
  vector<OrderItem> order_items_;
};
