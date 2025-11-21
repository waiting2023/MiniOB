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
// Created by wangyunlai.wyl on 2021/5/19.
//

#include "storage/index/bplus_tree_index.h"

#include <cstring>
#include <list>
#include <string>
#include <vector>

#include "common/log/log.h"
#include "storage/table/table.h"
#include "storage/db/db.h"

using namespace std;

namespace {

string describe_fields(const IndexMeta &index_meta)
{
  string desc;
  for (int i = 0; i < index_meta.field_num(); i++) {
    if (i != 0) {
      desc.append(",");
    }
    const char *field_name = index_meta.field(i);
    if (field_name != nullptr) {
      desc.append(field_name);
    }
  }
  return desc;
}

vector<KeyColumnDesc> build_key_columns(const vector<const FieldMeta *> &field_metas)
{
  vector<KeyColumnDesc> columns;
  columns.reserve(field_metas.size());
  for (const FieldMeta *field_meta : field_metas) {
    KeyColumnDesc column;
    column.attr_type   = field_meta->type();
    column.attr_length = field_meta->len();
    columns.push_back(column);
  }
  return columns;
}

}  // namespace

BplusTreeIndex::~BplusTreeIndex() noexcept { close(); }

RC BplusTreeIndex::create(
    Table *table, const char *file_name, const IndexMeta &index_meta, const vector<const FieldMeta *> &field_metas)
{
  if (inited_) {
    LOG_WARN("Failed to create index due to it has been initialized before. file_name:%s, index:%s",
        file_name, index_meta.name());
    return RC::RECORD_OPENNED;
  }

  Index::init(index_meta, field_metas);
  RC rc = init_key_schema(field_metas);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to init key schema for index %s. rc=%s", index_meta.name(), strrc(rc));
    return rc;
  }

  auto key_columns = build_key_columns(field_metas);

  BufferPoolManager &bpm = table->db()->buffer_pool_manager();
  rc = index_handler_.create(table->db()->log_handler(), bpm, file_name, key_columns);
  if (RC::SUCCESS != rc) {
    LOG_WARN("Failed to create index_handler, file_name:%s, index:%s, rc:%s", file_name, index_meta.name(), strrc(rc));
    return rc;
  }

  inited_ = true;
  table_  = table;
  LOG_INFO("Successfully create index, file_name:%s, index:%s, fields=%s",
      file_name, index_meta.name(), describe_fields(index_meta).c_str());
  return RC::SUCCESS;
}

RC BplusTreeIndex::open(
    Table *table, const char *file_name, const IndexMeta &index_meta, const vector<const FieldMeta *> &field_metas)
{
  if (inited_) {
    LOG_WARN("Failed to open index due to it has been initialized before. file_name:%s, index:%s",
        file_name, index_meta.name());
    return RC::RECORD_OPENNED;
  }

  Index::init(index_meta, field_metas);
  RC rc = init_key_schema(field_metas);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to init key schema for index %s. rc=%s", index_meta.name(), strrc(rc));
    return rc;
  }

  auto key_columns = build_key_columns(field_metas);

  BufferPoolManager &bpm = table->db()->buffer_pool_manager();
  rc = index_handler_.open(table->db()->log_handler(), bpm, file_name, key_columns);
  if (RC::SUCCESS != rc) {
    LOG_WARN("Failed to open index_handler, file_name:%s, index:%s, rc:%s", file_name, index_meta.name(), strrc(rc));
    return rc;
  }

  inited_ = true;
  table_  = table;
  LOG_INFO("Successfully open index, file_name:%s, index:%s, fields=%s",
      file_name, index_meta.name(), describe_fields(index_meta).c_str());
  return RC::SUCCESS;
}

RC BplusTreeIndex::close()
{
  if (inited_) {
    LOG_INFO("Begin to close index, index:%s, fields=%s",
        index_meta_.name(), describe_fields(index_meta_).c_str());
    index_handler_.close();
    inited_ = false;
  }
  LOG_INFO("Successfully close index.");
  return RC::SUCCESS;
}

RC BplusTreeIndex::insert_entry(const char *record, const RID *rid)
{
  build_key(record, key_buffer_.data());

  bool skip_unique_check = false;
  if (is_unique() && table_ != nullptr) {
    const TableMeta &table_meta = table_->table_meta();
    for (const string &field_name : index_meta_.field_names()) {
      const FieldMeta *field_meta = table_meta.field(field_name.c_str());
      if (field_meta != nullptr && field_meta->nullable() && table_meta.is_field_null(record, *field_meta)) {
        skip_unique_check = true;
        break;
      }
    }
  }

  if (is_unique() && !skip_unique_check) {
    list<RID> exist_rids;
    RC rc = index_handler_.get_entry(key_buffer_.data(), key_length_, exist_rids);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to check duplicate key for unique index %s. rc=%s", index_meta_.name(), strrc(rc));
      return rc;
    }
    if (!exist_rids.empty()) {
      LOG_WARN("duplicate key on unique index %s", index_meta_.name());
      return RC::RECORD_DUPLICATE_KEY;
    }
  }
  return index_handler_.insert_entry(key_buffer_.data(), rid);
}

RC BplusTreeIndex::delete_entry(const char *record, const RID *rid)
{
  build_key(record, key_buffer_.data());
  return index_handler_.delete_entry(key_buffer_.data(), rid);
}

IndexScanner *BplusTreeIndex::create_scanner(
    const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len, bool right_inclusive)
{
  BplusTreeIndexScanner *index_scanner = new BplusTreeIndexScanner(index_handler_);
  RC rc = index_scanner->open(left_key, left_len, left_inclusive, right_key, right_len, right_inclusive);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to open index scanner. rc=%d:%s", rc, strrc(rc));
    delete index_scanner;
    return nullptr;
  }
  return index_scanner;
}

RC BplusTreeIndex::sync() { return index_handler_.sync(); }

void BplusTreeIndex::build_key(const char *record, char *buffer) const
{
  char *write_pos = buffer;
  for (const KeyColumn &column : key_columns_) {
    memcpy(write_pos, record + column.offset, column.length);
    write_pos += column.length;
  }
}

RC BplusTreeIndex::init_key_schema(const vector<const FieldMeta *> &field_metas)
{
  key_columns_.clear();
  key_columns_.reserve(field_metas.size());
  for (const FieldMeta *field_meta : field_metas) {
    if (field_meta == nullptr) {
      LOG_WARN("invalid field meta when initializing index schema");
      return RC::INVALID_ARGUMENT;
    }
    KeyColumn column;
    column.offset = field_meta->offset();
    column.length = field_meta->len();
    key_columns_.push_back(column);
  }

  key_buffer_.assign(static_cast<size_t>(key_length_), 0);
  return RC::SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
BplusTreeIndexScanner::BplusTreeIndexScanner(BplusTreeHandler &tree_handler) : tree_scanner_(tree_handler) {}

BplusTreeIndexScanner::~BplusTreeIndexScanner() noexcept { tree_scanner_.close(); }

RC BplusTreeIndexScanner::open(
    const char *left_key, int left_len, bool left_inclusive, const char *right_key, int right_len, bool right_inclusive)
{
  return tree_scanner_.open(left_key, left_len, left_inclusive, right_key, right_len, right_inclusive);
}

RC BplusTreeIndexScanner::next_entry(RID *rid) { return tree_scanner_.next_entry(*rid); }

RC BplusTreeIndexScanner::destroy()
{
  delete this;
  return RC::SUCCESS;
}
