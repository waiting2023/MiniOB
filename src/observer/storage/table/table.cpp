/* Copyright (c) 2021 Xie Meiyi(xiemeiyi@hust.edu.cn) and OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

//
// Created by Meiyi & Wangyunlai on 2021/5/13.
//

#include <limits.h>
#include <string.h>

#include "common/defs.h"
#include "common/lang/string.h"
#include "common/lang/span.h"
#include "common/lang/algorithm.h"
#include "common/log/log.h"
#include "common/global_context.h"
#include "storage/db/db.h"
#include "storage/buffer/disk_buffer_pool.h"
#include "storage/common/condition_filter.h"
#include "storage/common/meta_util.h"
#include "storage/index/bplus_tree_index.h"
#include "storage/index/index.h"
#include "storage/record/record_manager.h"
#include "storage/table/table.h"
#include "storage/record/text_ref.h"
#include "storage/trx/trx.h"
#include "storage/record/heap_record_scanner.h"
#include "storage/record/lsm_record_scanner.h"
#include "storage/table/heap_table_engine.h"
#include "storage/table/lsm_table_engine.h"

Table::~Table()
{
  if (lob_handler_ != nullptr) {
    delete lob_handler_;
    lob_handler_ = nullptr;
  }
}

RC Table::create(Db *db, int32_t table_id, const char *path, const char *name, const char *base_dir,
    span<const AttrInfoSqlNode> attributes, const vector<string> &primary_keys, StorageFormat storage_format, StorageEngine storage_engine)
{
  if (table_id < 0) {
    LOG_WARN("invalid table id. table_id=%d, table_name=%s", table_id, name);
    return RC::INVALID_ARGUMENT;
  }

  if (common::is_blank(name)) {
    LOG_WARN("Name cannot be empty");
    return RC::INVALID_ARGUMENT;
  }
  LOG_INFO("Begin to create table %s:%s", base_dir, name);

  if (attributes.size() == 0) {
    LOG_WARN("Invalid arguments. table_name=%s, attribute_count=%d", name, attributes.size());
    return RC::INVALID_ARGUMENT;
  }

  RC rc = RC::SUCCESS;

  // 使用 table_name.table记录一个表的元数据
  // 判断表文件是否已经存在
  int fd = ::open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    if (EEXIST == errno) {
      LOG_ERROR("Failed to create table file, it has been created. %s, EEXIST, %s", path, strerror(errno));
      return RC::SCHEMA_TABLE_EXIST;
    }
    LOG_ERROR("Create table file failed. filename=%s, errmsg=%d:%s", path, errno, strerror(errno));
    return RC::IOERR_OPEN;
  }

  close(fd);

  // 创建文件
  const vector<FieldMeta> *trx_fields = db->trx_kit().trx_fields();
  if ((rc = table_meta_.init(table_id, name, trx_fields, attributes, primary_keys, storage_format, storage_engine)) != RC::SUCCESS) {
    LOG_ERROR("Failed to init table meta. name:%s, ret:%d", name, rc);
    return rc;  // delete table file
  }

  fstream fs;
  fs.open(path, ios_base::out | ios_base::binary);
  if (!fs.is_open()) {
    LOG_ERROR("Failed to open file for write. file name=%s, errmsg=%s", path, strerror(errno));
    return RC::IOERR_OPEN;
  }

  // 记录元数据到文件中
  table_meta_.serialize(fs);
  fs.close();

  db_       = db;

  string lob_file = table_lob_file(base_dir, name);
  if (lob_handler_ != nullptr) {
    delete lob_handler_;
  }
  lob_handler_ = new LobFileHandler();
  rc           = lob_handler_->create_file(lob_file.c_str());
  if (OB_FAIL(rc)) {
    LOG_ERROR("Failed to create lob file %s. rc=%s", lob_file.c_str(), strrc(rc));
    return rc;
  }

  string             data_file = table_data_file(base_dir, name);
  BufferPoolManager &bpm       = db->buffer_pool_manager();
  rc                           = bpm.create_file(data_file.c_str());
  if (rc != RC::SUCCESS) {
    LOG_ERROR("Failed to create disk buffer pool of data file. file name=%s", data_file.c_str());
    return rc;
  }

  if (table_meta_.storage_engine() == StorageEngine::HEAP) {
    engine_ = make_unique<HeapTableEngine>(&table_meta_, db_, this);
  } else if (table_meta_.storage_engine() == StorageEngine::LSM) {
    engine_ = make_unique<LsmTableEngine>(&table_meta_, db_, this);
  } else {
    rc = RC::UNSUPPORTED;
    LOG_WARN("Unsupported storage engine type: %d", table_meta_.storage_engine());
    return rc;
  }
  rc = engine_->open();
  if (rc != RC::SUCCESS) {
    LOG_WARN("Failed to open table %s due to engine open failed.", data_file.c_str());
    return rc;
  }

  LOG_INFO("Successfully create table %s:%s", base_dir, name);
  return rc;
}

RC Table::open(Db *db, const char *meta_file, const char *base_dir)
{
  // 加载元数据文件
  fstream fs;
  string  meta_file_path = string(base_dir) + common::FILE_PATH_SPLIT_STR + meta_file;
  fs.open(meta_file_path, ios_base::in | ios_base::binary);
  if (!fs.is_open()) {
    LOG_ERROR("Failed to open meta file for read. file name=%s, errmsg=%s", meta_file_path.c_str(), strerror(errno));
    return RC::IOERR_OPEN;
  }
  if (table_meta_.deserialize(fs) < 0) {
    LOG_ERROR("Failed to deserialize table meta. file name=%s", meta_file_path.c_str());
    fs.close();
    return RC::INTERNAL;
  }
  fs.close();

  db_       = db;

  // // 加载数据文件
  // RC rc = init_record_handler(base_dir);
  // if (rc != RC::SUCCESS) {
  //   LOG_ERROR("Failed to open table %s due to init record handler failed.", base_dir);
  //   // don't need to remove the data_file
  //   return rc;
  // }
  RC rc = RC::SUCCESS;

  if (table_meta_.storage_engine() == StorageEngine::HEAP) {
    engine_ = make_unique<HeapTableEngine>(&table_meta_, db_, this);
  }  else if (table_meta_.storage_engine() == StorageEngine::LSM) {
    engine_ = make_unique<LsmTableEngine>(&table_meta_, db_, this);
  } else {
    rc = RC::UNSUPPORTED;
    LOG_ERROR("Unsupported storage engine type: %d", table_meta_.storage_engine());
    return rc;
  }

  string lob_file = table_lob_file(base_dir, table_meta_.name());
  if (lob_handler_ != nullptr) {
    delete lob_handler_;
  }
  lob_handler_ = new LobFileHandler();
  rc           = lob_handler_->open_file(lob_file.c_str());
  if (rc == RC::FILE_NOT_EXIST) {
    rc = lob_handler_->create_file(lob_file.c_str());
  }
  if (OB_FAIL(rc)) {
    LOG_ERROR("Failed to open lob file %s. rc=%s", lob_file.c_str(), strrc(rc));
    return rc;
  }

  rc = engine_->open();
  if (rc != RC::SUCCESS) {
    LOG_ERROR("Failed to open table %s due to engine open failed.", base_dir);
    return rc;
  }

  return rc;
}

RC Table::insert_record(Record &record)
{
  return engine_->insert_record(record);
}

RC Table::insert_chunk(const Chunk& chunk)
{
  return engine_->insert_chunk(chunk);
}

RC Table::visit_record(const RID &rid, function<bool(Record &)> visitor)
{
  return engine_->visit_record(rid, visitor);
}

RC Table::insert_record_with_trx(Record &record, Trx *trx)
{
  return engine_->insert_record_with_trx(record, trx);
}
RC Table::delete_record_with_trx(const Record &record, Trx *trx)
{
  return engine_->delete_record_with_trx(record, trx);
}

RC Table::update_record_with_trx(const Record &old_record, const Record &new_record, Trx* trx)
{
  return engine_->update_record_with_trx(old_record, new_record, trx);
}

RC Table::get_record(const RID &rid, Record &record)
{
  return engine_->get_record(rid, record);
}

const char *Table::name() const { return table_meta_.name(); }

const TableMeta &Table::table_meta() const { return table_meta_; }

RC Table::make_record(int value_num, const Value *values, Record &record)
{
  RC rc = RC::SUCCESS;
  // 检查字段类型是否一致
  if (value_num + table_meta_.sys_field_num() != table_meta_.field_num()) {
    LOG_WARN("Input values don't match the table's schema, table name:%s", table_meta_.name());
    return RC::SCHEMA_FIELD_MISSING;
  }

  const int normal_field_start_index = table_meta_.sys_field_num();
  // 复制所有字段的值
  int   record_size = table_meta_.record_size();
  char *record_data = (char *)malloc(record_size);
  memset(record_data, 0, record_size);

  for (int i = 0; i < value_num && OB_SUCC(rc); i++) {
    const FieldMeta *field = table_meta_.field(i + normal_field_start_index);
    const Value &    value = values[i];
    if (value.is_null() && !field->nullable()) {
      LOG_WARN("field does not allow null value. table=%s field=%s", table_meta_.name(), field->name());
      rc = RC::SCHEMA_FIELD_NOT_NULL;
      break;
    }
    if (field->type() != value.attr_type()) {
      Value real_value;
      rc = Value::cast_to(value, field->type(), real_value);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to cast value. table name:%s,field name:%s,value:%s ",
            table_meta_.name(), field->name(), value.to_string().c_str());
        break;
      }
      rc = set_value_to_record(record_data, real_value, field);
    } else {
      rc = set_value_to_record(record_data, value, field);
    }
  }
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to make record. table name:%s", table_meta_.name());
    free(record_data);
    return rc;
  }

  record.set_data_owner(record_data, record_size);
  return RC::SUCCESS;
}

RC Table::set_value_to_record(char *record_data, const Value &value, const FieldMeta *field)
{
  const size_t field_len = static_cast<size_t>(field->len());
  size_t       copy_len  = field_len;
  const size_t data_len = value.length();

  if (field->type() == AttrType::TEXTS) {
    TextRef *text_ref = reinterpret_cast<TextRef *>(record_data + field->offset());
    *text_ref = TextRef{};
    if (value.is_null()) {
      if (!field->nullable()) {
        LOG_WARN("field does not allow null value. table=%s field=%s", table_meta_.name(), field->name());
        return RC::SCHEMA_FIELD_NOT_NULL;
      }
      text_ref->offset = TextRef::INVALID_OFFSET;
      table_meta_.set_field_null(record_data, *field, true);
      return RC::SUCCESS;
    }

    Value text_value = value;
    if (!is_string_type(text_value.attr_type())) {
      Value cast_value;
      RC rc = Value::cast_to(value, AttrType::TEXTS, cast_value);
      if (OB_FAIL(rc)) {
        return rc;
      }
      text_value = std::move(cast_value);
    } else {
      text_value.set_type(AttrType::TEXTS);
    }

    RC rc = write_text_field(text_value, *text_ref);
    if (OB_FAIL(rc)) {
      return rc;
    }
    table_meta_.set_field_null(record_data, *field, false);
    return RC::SUCCESS;
  }

  if (value.is_null()) {
    if (!field->nullable()) {
      LOG_WARN("field does not allow null value. table=%s field=%s", table_meta_.name(), field->name());
      return RC::SCHEMA_FIELD_NOT_NULL;
    }
    memset(record_data + field->offset(), 0, copy_len);
    table_meta_.set_field_null(record_data, *field, true);
    return RC::SUCCESS;
  }

  if (field->type() == AttrType::CHARS && copy_len > data_len) {
    size_t desired = data_len + 1;
    if (desired > field_len) {
      desired = field_len;
    }
    copy_len = desired;
  }
  memcpy(record_data + field->offset(), value.data(), copy_len);
  if (copy_len < field_len) {
    memset(record_data + field->offset() + copy_len, 0, field_len - copy_len);
  }
  table_meta_.set_field_null(record_data, *field, false);
  return RC::SUCCESS;
}

RC Table::write_text_field(const Value &value, TextRef &text_ref)
{
  if (value.is_null()) {
    text_ref.offset = TextRef::INVALID_OFFSET;
    text_ref.length = 0;
    text_ref.reserve = 0;
    return RC::SUCCESS;
  }

  int len = value.length();
  if (len > MAX_TEXT_LENGTH) {
    LOG_WARN("text value too long. len=%d max=%d", len, MAX_TEXT_LENGTH);
    return RC::INVALID_ARGUMENT;
  }
  text_ref.length  = len;
  text_ref.reserve = 0;
  text_ref.offset  = TextRef::INVALID_OFFSET;

  if (len == 0) {
    return RC::SUCCESS;
  }

  if (lob_handler_ == nullptr) {
    LOG_WARN("lob handler not initialized for table %s", table_meta_.name());
    return RC::INTERNAL;
  }

  if (value.data() == nullptr) {
    return RC::INVALID_ARGUMENT;
  }

  int64_t offset = 0;
  RC      rc     = lob_handler_->insert_data(offset, len, value.data());
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to write text value. rc=%s", strrc(rc));
    return rc;
  }
  text_ref.offset = offset;
  return RC::SUCCESS;
}

RC Table::read_text(const TextRef &ref, std::string &text) const
{
  text.clear();
  if (ref.length == 0 || ref.offset == TextRef::INVALID_OFFSET) {
    return RC::SUCCESS;
  }
  if (ref.length > MAX_TEXT_LENGTH) {
    LOG_WARN("text length exceeds limit. len=%u", ref.length);
    return RC::INVALID_ARGUMENT;
  }
  if (lob_handler_ == nullptr) {
    LOG_WARN("lob handler not initialized for table %s", table_meta_.name());
    return RC::INTERNAL;
  }
  text.resize(ref.length);
  char *buffer = ref.length > 0 ? &text[0] : nullptr;
  if (buffer == nullptr) {
    return RC::SUCCESS;
  }
  RC rc = lob_handler_->get_data(ref.offset, ref.length, buffer);
  if (OB_FAIL(rc)) {
    LOG_WARN("failed to read text from lob. rc=%s", strrc(rc));
    text.clear();
  }
  return rc;
}

RC Table::get_record_scanner(RecordScanner *&scanner, Trx *trx, ReadWriteMode mode)
{
  return engine_->get_record_scanner(scanner, trx, mode);
}

RC Table::get_chunk_scanner(ChunkFileScanner &scanner, Trx *trx, ReadWriteMode mode)
{
  return engine_->get_chunk_scanner(scanner, trx, mode);
}

RC Table::create_index(Trx *trx, const vector<const FieldMeta *> &field_metas, const char *index_name, bool is_unique)
{
  for (const FieldMeta *field_meta : field_metas) {
    if (field_meta != nullptr && field_meta->type() == AttrType::TEXTS) {
      LOG_WARN("TEXT field does not support indexing. table=%s field=%s", name(), field_meta->name());
      return RC::UNSUPPORTED;
    }
  }
  return engine_->create_index(trx, field_metas, index_name, is_unique);
}

RC Table::drop_index(Trx *trx, const char *index_name)
{
  return engine_->drop_index(trx, index_name);
}

RC Table::delete_record(const Record &record)
{
  return engine_->delete_record(record);
}

Index *Table::find_index(const char *index_name) const
{
  return engine_->find_index(index_name);
}
Index *Table::find_index_by_field(const char *field_name) const
{
  return engine_->find_index_by_field(field_name);
}

RC Table::sync()
{
  return engine_->sync();
}

void Table::clear_buffer_pool()
{
  if (engine_ != nullptr) {
    // 只对 HeapTableEngine 清理 buffer pool
    HeapTableEngine *heap_engine = dynamic_cast<HeapTableEngine *>(engine_.get());
    if (heap_engine != nullptr) {
      heap_engine->clear_buffer_pool();
    }
  }
}
