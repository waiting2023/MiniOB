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

#include <memory>
#include <vector>

#include "sql/expr/tuple.h"
#include "sql/operator/physical_operator.h"

/**
 * @brief 排序物理算子
 * @ingroup PhysicalOperator
 */
class SortPhysicalOperator : public PhysicalOperator
{
public:
  struct OrderItem
  {
    std::unique_ptr<Expression> expr;
    bool                        asc = true;
  };

public:
  SortPhysicalOperator()          = default;
  virtual ~SortPhysicalOperator() = default;

  PhysicalOperatorType type() const override { return PhysicalOperatorType::SORT; }
  string              param() const override { return "ORDER BY"; }

  void set_order_items(std::vector<OrderItem> &&order_items) { order_items_ = std::move(order_items); }

  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;

  Tuple *current_tuple() override;
  RC tuple_schema(TupleSchema &schema) const override;

private:
  struct SortedRow
  {
    std::unique_ptr<ValueListTuple> tuple;
    std::vector<Value>              order_values;
  };

  std::vector<OrderItem> order_items_;
  std::vector<SortedRow> rows_;
  size_t                 current_index_ = 0;
  ValueListTuple        *current_tuple_ = nullptr;
};
