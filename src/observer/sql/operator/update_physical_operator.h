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
// Created by WangYunlai on 2022/6/9.
//

#pragma once

#include "sql/operator/physical_operator.h"
#include <vector>
#include <utility>
#include <memory>
#include "storage/record/record.h"
#include "common/value.h"
#include "sql/expr/expression.h"

class Trx;
class UpdateStmt;
class FieldMeta;

/**
 * @brief 物理算子，更新
 * @ingroup PhysicalOperator
 */
class UpdatePhysicalOperator : public PhysicalOperator
{
public:
  UpdatePhysicalOperator(Table *table,
      std::vector<const FieldMeta *> &&fields,
      std::vector<std::unique_ptr<Expression>> &&expressions)
      : table_(table), fields_(std::move(fields)), expressions_(std::move(expressions))
  {
  }

  virtual ~UpdatePhysicalOperator() = default;

  PhysicalOperatorType type() const override { return PhysicalOperatorType::UPDATE; }

  OpType get_op_type() const override { return OpType::UPDATE; }

  RC open(Trx *trx) override;
  RC next() override;
  RC close() override;

  Tuple *current_tuple() override { return nullptr; }

private:
  Table      *table_ = nullptr;
  std::vector<const FieldMeta *> fields_;
  std::vector<std::unique_ptr<Expression>> expressions_;
  Trx        *trx_   = nullptr;
  std::vector<std::pair<Record, Record>> records_;  // 存储需要更新的记录对 (old_record, new_record)
};
