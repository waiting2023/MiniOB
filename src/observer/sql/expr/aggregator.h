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

#pragma once

#include "common/value.h"
#include "common/sys/rc.h"

class Aggregator
{
public:
  explicit Aggregator(AttrType input_type) : input_type_(input_type) {}
  virtual ~Aggregator() = default;

  virtual RC accumulate(const Value &value) = 0;
  virtual RC evaluate(Value &result)        = 0;
  virtual bool has_value() const            = 0;

protected:
  AttrType input_type_ = AttrType::UNDEFINED;
};

class SumAggregator : public Aggregator
{
public:
  explicit SumAggregator(AttrType input_type);
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;
  bool has_value() const override { return initialized_; }

private:
  Value sum_;
  bool  initialized_ = false;
};

class CountAggregator : public Aggregator
{
public:
  CountAggregator();
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;
  bool has_value() const override { return true; }

private:
  int count_ = 0;
};

class AvgAggregator : public Aggregator
{
public:
  explicit AvgAggregator(AttrType input_type);
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;
  bool has_value() const override { return count_ > 0; }

private:
  double sum_   = 0;
  int    count_ = 0;
};

class MinAggregator : public Aggregator
{
public:
  explicit MinAggregator(AttrType input_type);
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;
  bool has_value() const override { return has_value_; }

private:
  Value min_value_;
  bool  has_value_ = false;
};

class MaxAggregator : public Aggregator
{
public:
  explicit MaxAggregator(AttrType input_type);
  RC accumulate(const Value &value) override;
  RC evaluate(Value &result) override;
  bool has_value() const override { return has_value_; }

private:
  Value max_value_;
  bool  has_value_ = false;
};
