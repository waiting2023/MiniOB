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
// Created by Wangyunlai on 2024/05/29.
//

#include "sql/expr/aggregator.h"
#include "common/log/log.h"

SumAggregator::SumAggregator(AttrType input_type) : Aggregator(input_type) {}

RC SumAggregator::accumulate(const Value &value)
{
  if (value.is_null()) {
    return RC::SUCCESS;
  }
  if (!initialized_) {
    sum_        = value;
    initialized_ = true;
    return RC::SUCCESS;
  }

  ASSERT(value.attr_type() == sum_.attr_type(),
      "type mismatch. value type: %s, expected type: %s",
      attr_type_to_string(value.attr_type()),
      attr_type_to_string(sum_.attr_type()));

  RC rc = Value::add(sum_, value, sum_);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to accumulate sum. rc=%s", strrc(rc));
  }
  return rc;
}

RC SumAggregator::evaluate(Value &result)
{
  if (!initialized_) {
    result.set_null(input_type_);
  } else {
    result = sum_;
  }
  return RC::SUCCESS;
}

CountAggregator::CountAggregator() : Aggregator(AttrType::INTS) {}

RC CountAggregator::accumulate(const Value &value)
{
  if (!value.is_null()) {
    count_++;
  }
  return RC::SUCCESS;
}

RC CountAggregator::evaluate(Value &result)
{
  result.set_int(count_);
  return RC::SUCCESS;
}

AvgAggregator::AvgAggregator(AttrType input_type) : Aggregator(input_type) {}

RC AvgAggregator::accumulate(const Value &value)
{
  if (value.is_null()) {
    return RC::SUCCESS;
  }
  if (input_type_ == AttrType::FLOATS) {
    sum_ += value.get_float();
  } else {
    sum_ += value.get_int();
  }
  count_++;
  return RC::SUCCESS;
}

RC AvgAggregator::evaluate(Value &result)
{
  if (count_ == 0) {
    result.set_null(AttrType::FLOATS);
  } else {
    result.set_float(static_cast<float>(sum_ / count_));
  }
  return RC::SUCCESS;
}

MinAggregator::MinAggregator(AttrType input_type) : Aggregator(input_type) {}

RC MinAggregator::accumulate(const Value &value)
{
  if (value.is_null()) {
    return RC::SUCCESS;
  }
  if (!has_value_) {
    min_value_ = value;
    has_value_ = true;
    return RC::SUCCESS;
  }

  if (value.compare(min_value_) < 0) {
    min_value_ = value;
  }
  return RC::SUCCESS;
}

RC MinAggregator::evaluate(Value &result)
{
  if (!has_value_) {
    result.set_null(input_type_);
  } else {
    result = min_value_;
  }
  return RC::SUCCESS;
}

MaxAggregator::MaxAggregator(AttrType input_type) : Aggregator(input_type) {}

RC MaxAggregator::accumulate(const Value &value)
{
  if (value.is_null()) {
    return RC::SUCCESS;
  }
  if (!has_value_) {
    max_value_ = value;
    has_value_ = true;
    return RC::SUCCESS;
  }

  if (value.compare(max_value_) > 0) {
    max_value_ = value;
  }
  return RC::SUCCESS;
}

RC MaxAggregator::evaluate(Value &result)
{
  if (!has_value_) {
    result.set_null(input_type_);
  } else {
    result = max_value_;
  }
  return RC::SUCCESS;
}
