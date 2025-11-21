/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sql/operator/sort_physical_operator.h"

#include <algorithm>

#include "common/log/log.h"

RC SortPhysicalOperator::open(Trx *trx)
{
  if (children_.size() != 1) {
    LOG_WARN("sort operator must have exactly one child");
    return RC::INTERNAL;
  }

  PhysicalOperator *child = children_[0].get();
  RC                rc    = child->open(trx);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to open child for sort operator. rc=%s", strrc(rc));
    return rc;
  }

  for (auto &item : order_items_) {
    rc = item.expr->init(trx);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to init order by expression. rc=%s", strrc(rc));
      return rc;
    }
  }

  rows_.clear();
  rows_.shrink_to_fit();

  while (RC::SUCCESS == (rc = child->next())) {
    Tuple *tuple = child->current_tuple();
    if (tuple == nullptr) {
      LOG_WARN("child tuple is null when sorting");
      rc = RC::INTERNAL;
      break;
    }

    SortedRow row;
    row.tuple = std::make_unique<ValueListTuple>();
    rc        = ValueListTuple::make(*tuple, *row.tuple);
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to copy tuple for sorting. rc=%s", strrc(rc));
      break;
    }

    row.order_values.reserve(order_items_.size());
    for (auto &item : order_items_) {
      Value v;
      rc = item.expr->get_value(*tuple, v);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to evaluate order by expression. rc=%s", strrc(rc));
        break;
      }
      row.order_values.push_back(v);
    }
    if (OB_FAIL(rc)) {
      break;
    }

    rows_.push_back(std::move(row));
  }

  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }
  if (OB_FAIL(rc)) {
    return rc;
  }

  auto comparator = [&](const SortedRow &lhs, const SortedRow &rhs) {
    const size_t order_count = order_items_.size();
    for (size_t i = 0; i < order_count; i++) {
      const Value &left_value  = lhs.order_values[i];
      const Value &right_value = rhs.order_values[i];
      int          cmp         = left_value.compare(right_value);
      if (cmp == 0) {
        continue;
      }
      return order_items_[i].asc ? (cmp < 0) : (cmp > 0);
    }
    return false;
  };

  std::stable_sort(rows_.begin(), rows_.end(), comparator);
  current_index_ = 0;
  current_tuple_ = nullptr;
  return RC::SUCCESS;
}

RC SortPhysicalOperator::next()
{
  if (current_index_ >= rows_.size()) {
    return RC::RECORD_EOF;
  }
  current_tuple_ = rows_[current_index_].tuple.get();
  current_index_++;
  return RC::SUCCESS;
}

RC SortPhysicalOperator::close()
{
  RC rc = RC::SUCCESS;
  if (!children_.empty()) {
    rc = children_[0]->close();
  }
  rows_.clear();
  current_tuple_ = nullptr;
  current_index_ = 0;
  return rc;
}

Tuple *SortPhysicalOperator::current_tuple()
{
  return current_tuple_;
}

RC SortPhysicalOperator::tuple_schema(TupleSchema &schema) const
{
  if (children_.empty()) {
    return RC::INTERNAL;
  }
  return children_[0]->tuple_schema(schema);
}
