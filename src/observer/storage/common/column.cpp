/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "common/log/log.h"
#include "storage/common/column.h"
#include <algorithm>

Column::Column(const FieldMeta &meta, size_t size)
    : data_(nullptr),
      count_(0),
      capacity_(0),
      own_(true),
      attr_type_(meta.type()),
      attr_len_(meta.len()),
      column_type_(Type::NORMAL_COLUMN)
{
  // TODO: optimized the memory usage if it doesn't need to allocate memory
  data_     = new char[size * attr_len_];
  memset(data_, 0, size * attr_len_);
  capacity_ = size;
  has_null_bitmap_ = false;
}

Column::Column(AttrType attr_type, int attr_len, size_t capacity)
{
  attr_type_        = attr_type;
  attr_len_         = attr_len;
  data_             = new char[capacity * attr_len_];
  memset(data_, 0, capacity * attr_len_);
  count_            = 0;
  capacity_         = capacity;
  own_              = true;
  column_type_      = Type::NORMAL_COLUMN;
  has_null_bitmap_  = false;
}

void Column::init(const FieldMeta &meta, size_t size)
{
  reset();
  data_             = new char[size * meta.len()];
  memset(data_, 0, size * meta.len());
  count_            = 0;
  capacity_         = size;
  attr_type_        = meta.type();
  attr_len_         = meta.len();
  own_              = true;
  column_type_      = Type::NORMAL_COLUMN;
  null_bitmap_.reset();
  has_null_bitmap_  = false;
}

void Column::init(AttrType attr_type, int attr_len, size_t capacity)
{
  reset();
  data_             = new char[capacity * attr_len];
  memset(data_, 0, capacity * attr_len);
  count_            = 0;
  capacity_         = capacity;
  own_              = true;
  attr_type_        = attr_type;
  attr_len_         = attr_len;
  column_type_      = Type::NORMAL_COLUMN;
  null_bitmap_.reset();
  has_null_bitmap_  = false;
}

void Column::init(const Value &value, size_t size)
{
  reset();
  attr_type_       = value.attr_type();
  attr_len_        = value.length();
  if (attr_len_ == 0) {
    // 对于非字符串类型，length 可能为 0，这里仍然分配实际类型长度
    if (attr_type_ == AttrType::INTS || attr_type_ == AttrType::FLOATS || attr_type_ == AttrType::DATES ||
        attr_type_ == AttrType::BOOLEANS) {
      attr_len_ = sizeof(int);
    } else {
      attr_len_ = 1;
    }
  }
  data_        = new char[attr_len_];
  memset(data_, 0, attr_len_);
  count_       = size;
  capacity_    = 1;
  own_         = true;
  column_type_ = Type::CONSTANT_COLUMN;
  if (!value.is_null() && value.data() != nullptr) {
    memcpy(data_, value.data(), std::min(attr_len_, value.length()));
    has_null_bitmap_ = false;
  } else {
    ensure_null_bitmap_storage();
    mark_null(0);
  }
}

void Column::reset()
{
  if (vector_buffer_ != nullptr) {
    vector_buffer_ = nullptr;
  }
  if (data_ != nullptr && own_) {
    delete[] data_;
  }
  data_             = nullptr;
  count_            = 0;
  capacity_         = 0;
  own_              = false;
  attr_type_        = AttrType::UNDEFINED;
  attr_len_         = -1;
  null_bitmap_.reset();
  has_null_bitmap_  = false;
}

RC Column::append_one(const char *data) { return append(data, 1); }

RC Column::append(const char *data, int count)
{
  if (!own_) {
    LOG_WARN("append data to non-owned column");
    return RC::INTERNAL;
  }
  if (count_ + count > capacity_) {
    LOG_WARN("append data to full column");
    return RC::INTERNAL;
  }
  // Using a larger integer type to avoid overflow
  size_t total_bytes = static_cast<size_t>(count) * static_cast<size_t>(attr_len_);

  memcpy(data_ + count_ * attr_len_, data, total_bytes);
  count_ += count;
  return RC::SUCCESS;
}

RC Column::append_value(const Value &value)
{
  if (!own_) {
    LOG_WARN("append data to non-owned column");
    return RC::INTERNAL;
  }
  if (count_ >= capacity_) {
    LOG_WARN("append data to full column");
    return RC::INTERNAL;
  }

  char *dest = data_ + count_ * attr_len_;
  if (value.is_null() || value.data() == nullptr) {
    memset(dest, 0, attr_len_);
    mark_null(count_);
  } else {
    size_t total_bytes = std::min(static_cast<size_t>(value.length()), static_cast<size_t>(attr_len_));
    memcpy(dest, value.data(), total_bytes);
    if (total_bytes < static_cast<size_t>(attr_len_)) {
      memset(dest + total_bytes, 0, attr_len_ - total_bytes);
    }
    clear_null(count_);
  }

  count_ += 1;
  return RC::SUCCESS;
}

string_t Column::add_text(const char *data, int length)
{
  if (vector_buffer_ == nullptr) {
    vector_buffer_ = make_unique<VectorBuffer>();
  }
  return vector_buffer_->add_string(data, length);
}

Value Column::get_value(int index) const
{
  if (column_type_ == Type::CONSTANT_COLUMN) {
    index  = 0;
  }
  if (index >= count_ || index < 0) {
    return Value();
  }
  if (is_null(index)) {
    Value value;
    value.set_null(attr_type_);
    return value;
  }
  return Value(attr_type_, &data_[index * attr_len_], attr_len_);
}

void Column::reference(const Column &column)
{
  if (this == &column) {
    return;
  }
  reset();

  this->data_     = column.data();
  this->capacity_ = column.capacity();
  this->count_    = column.count();
  this->own_      = false;

  this->column_type_  = column.column_type();
  this->attr_type_    = column.attr_type();
  this->attr_len_     = column.attr_len();
  this->null_bitmap_  = column.null_bitmap_;
  this->has_null_bitmap_ = column.has_null_bitmap_;
}

void Column::ensure_null_bitmap_storage()
{
  if (null_bitmap_ == nullptr) {
    size_t bytes = (std::max(capacity_, 1) + 7) / 8;
    null_bitmap_ = std::make_shared<std::vector<uint8_t>>(bytes, 0);
  } else if (null_bitmap_->size() * 8 < static_cast<size_t>(capacity_)) {
    size_t bytes = (capacity_ + 7) / 8;
    null_bitmap_->assign(bytes, 0);
  }
}

void Column::mark_null(int index)
{
  ensure_null_bitmap_storage();
  has_null_bitmap_ = true;
  int byte_index = index >> 3;
  int bit_index  = index & 7;
  if (byte_index >= static_cast<int>(null_bitmap_->size())) {
    null_bitmap_->resize((capacity_ + 7) / 8, 0);
  }
  (*null_bitmap_)[byte_index] |= (1u << bit_index);
}

void Column::clear_null(int index)
{
  if (null_bitmap_ == nullptr) {
    return;
  }
  int byte_index = index >> 3;
  if (byte_index >= static_cast<int>(null_bitmap_->size())) {
    return;
  }
  int bit_index = index & 7;
  (*null_bitmap_)[byte_index] &= ~(1u << bit_index);
}

bool Column::is_null(int index) const
{
  if (!has_null_bitmap_ || null_bitmap_ == nullptr) {
    return false;
  }
  int byte_index = index >> 3;
  if (byte_index < 0 || byte_index >= static_cast<int>(null_bitmap_->size())) {
    return false;
  }
  int bit_index = index & 7;
  return (((*null_bitmap_)[byte_index] >> bit_index) & 0x1) != 0;
}
