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

#include "sql/operator/physical_operator.h"
#include "sql/expr/tuple.h"

class UnionPhysicalOperator : public PhysicalOperator
{
public:
  enum class UnionMode
  {
    DISTINCT,
    ALL
  };

  UnionPhysicalOperator()          = default;
  virtual ~UnionPhysicalOperator() = default;

  PhysicalOperatorType type() const override { return PhysicalOperatorType::UNION; }
  void add_union_mode(UnionMode mode);

  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;
  Tuple *current_tuple() override { return &current_tuple_; }
  RC tuple_schema(TupleSchema &schema) const override;

private:
  RC materialize_child(PhysicalOperator &child, vector<vector<Value>> &rows);
  void append_all(vector<vector<Value>> &&rows);
  void append_distinct(vector<vector<Value>> &&rows);
  string serialize_row(const vector<Value> &row) const;
  RC prepare_schema();

private:
  vector<UnionMode>       modes_;
  vector<vector<Value>>   result_rows_;
  size_t                  current_index_ = 0;
  TupleSchema             schema_;
  vector<TupleCellSpec>   tuple_specs_;
  ValueListTuple          current_tuple_;
};
