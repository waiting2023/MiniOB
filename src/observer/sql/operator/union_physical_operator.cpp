/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sql/operator/union_physical_operator.h"

#include "common/lang/unordered_set.h"
#include "common/log/log.h"

void UnionPhysicalOperator::add_union_mode(UnionMode mode) { modes_.push_back(mode); }

RC UnionPhysicalOperator::open(Trx *trx)
{
  RC rc = prepare_schema();
  if (rc != RC::SUCCESS) {
    return rc;
  }

  result_rows_.clear();
  current_index_ = 0;
  current_tuple_.set_cells(vector<Value>());

  if (children_.empty()) {
    return RC::SUCCESS;
  }

  for (size_t i = 0; i < children_.size(); i++) {
    unique_ptr<PhysicalOperator> &child = children_[i];
    rc = child->open(trx);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to open child operator. rc=%s", strrc(rc));
      return rc;
    }

    vector<vector<Value>> child_rows;
    rc = materialize_child(*child, child_rows);
    RC close_rc = child->close();
    if (rc == RC::SUCCESS && close_rc != RC::SUCCESS) {
      rc = close_rc;
    }
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to materialize child rows. rc=%s", strrc(rc));
      return rc;
    }

    if (i == 0) {
      result_rows_ = std::move(child_rows);
    } else {
      if (modes_.size() < i) {
        LOG_WARN("union mode meta mismatch");
        return RC::INTERNAL;
      }
      if (modes_[i - 1] == UnionMode::ALL) {
        append_all(std::move(child_rows));
      } else {
        append_distinct(std::move(child_rows));
      }
    }
  }

  return RC::SUCCESS;
}

RC UnionPhysicalOperator::next()
{
  if (current_index_ >= result_rows_.size()) {
    return RC::RECORD_EOF;
  }

  current_tuple_.set_cells(result_rows_[current_index_]);
  current_index_++;
  return RC::SUCCESS;
}

RC UnionPhysicalOperator::close()
{
  for (unique_ptr<PhysicalOperator> &child : children_) {
    child->close();
  }
  result_rows_.clear();
  current_index_ = 0;
  return RC::SUCCESS;
}

RC UnionPhysicalOperator::tuple_schema(TupleSchema &schema) const
{
  RC rc = const_cast<UnionPhysicalOperator *>(this)->prepare_schema();
  if (rc != RC::SUCCESS) {
    return rc;
  }
  schema = schema_;
  return RC::SUCCESS;
}

RC UnionPhysicalOperator::materialize_child(PhysicalOperator &child, vector<vector<Value>> &rows)
{
  RC rc = RC::SUCCESS;
  while (RC::SUCCESS == (rc = child.next())) {
    Tuple *tuple = child.current_tuple();
    if (tuple == nullptr) {
      return RC::INTERNAL;
    }
    int cell_num = tuple->cell_num();
    vector<Value> row;
    row.reserve(cell_num);
    for (int i = 0; i < cell_num; i++) {
      Value value;
      rc = tuple->cell_at(i, value);
      if (rc != RC::SUCCESS) {
        return rc;
      }
      row.emplace_back(std::move(value));
    }
    rows.emplace_back(std::move(row));
  }

  if (rc != RC::RECORD_EOF) {
    return rc;
  }
  return RC::SUCCESS;
}

void UnionPhysicalOperator::append_all(vector<vector<Value>> &&rows)
{
  result_rows_.insert(result_rows_.end(), std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
}

void UnionPhysicalOperator::append_distinct(vector<vector<Value>> &&rows)
{
  unordered_set<string> seen;
  vector<vector<Value>> new_rows;
  new_rows.reserve(result_rows_.size() + rows.size());

  for (auto &row : result_rows_) {
    string key = serialize_row(row);
    if (seen.insert(key).second) {
      new_rows.emplace_back(std::move(row));
    }
  }

  for (auto &row : rows) {
    string key = serialize_row(row);
    if (seen.insert(key).second) {
      new_rows.emplace_back(std::move(row));
    }
  }

  result_rows_.swap(new_rows);
}

string UnionPhysicalOperator::serialize_row(const vector<Value> &row) const
{
  string key;
  for (size_t i = 0; i < row.size(); i++) {
    key.append(std::to_string(static_cast<int>(row[i].attr_type())));
    key.push_back(':');
    key.append(row[i].to_string());
    key.push_back('|');
  }
  return key;
}

RC UnionPhysicalOperator::prepare_schema()
{
  if (schema_.cell_num() > 0) {
    return RC::SUCCESS;
  }
  if (children_.empty()) {
    return RC::SUCCESS;
  }

  RC rc = children_[0]->tuple_schema(schema_);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to get child schema for union operator. rc=%s", strrc(rc));
    return rc;
  }

  tuple_specs_.clear();
  for (int cell_idx = 0; cell_idx < schema_.cell_num(); cell_idx++) {
    tuple_specs_.push_back(schema_.cell_at(cell_idx));
  }
  current_tuple_.set_names(tuple_specs_);
  return RC::SUCCESS;
}
