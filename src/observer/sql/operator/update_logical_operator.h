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
// Created by WangYunlai on 2022/12/26.
//

#pragma once

#include "sql/operator/logical_operator.h"
#include <vector>
#include "common/value.h"
#include <memory>
#include "sql/expr/expression.h"

class FieldMeta;

/**
 * @brief 逻辑算子，用于执行update语句
 * @ingroup LogicalOperator
 */
class UpdateLogicalOperator : public LogicalOperator
{
public:
  UpdateLogicalOperator(Table *table,
      std::vector<const FieldMeta *> &&fields,
      std::vector<std::unique_ptr<Expression>> &&expressions);
  virtual ~UpdateLogicalOperator() = default;

  LogicalOperatorType type() const override { return LogicalOperatorType::UPDATE; }
  OpType              get_op_type() const override { return OpType::LOGICALUPDATE; }
  Table              *table() const { return table_; }
  const std::vector<const FieldMeta *> &fields() const { return fields_; }
  std::vector<std::unique_ptr<Expression>> &update_expressions() { return expressions_; }
  const std::vector<std::unique_ptr<Expression>> &update_expressions() const { return expressions_; }

private:
  Table                              *table_ = nullptr;
  std::vector<const FieldMeta *>      fields_;
  std::vector<std::unique_ptr<Expression>> expressions_;
};
