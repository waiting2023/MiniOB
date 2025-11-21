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
// Created by Wangyunlai on 2021/5/7.
//

#include "condition_filter.h"
#include <string>
#include "common/log/log.h"
#include "common/value.h"
#include "storage/record/record_manager.h"
#include "storage/table/table.h"
#include "storage/record/text_ref.h"
#include <math.h>
#include <stddef.h>

using namespace common;

ConditionFilter::~ConditionFilter() {}

DefaultConditionFilter::DefaultConditionFilter()
{
  left_.is_attr     = false;
  left_.attr_length = 0;
  left_.attr_offset = 0;

  right_.is_attr     = false;
  right_.attr_length = 0;
  right_.attr_offset = 0;
}
DefaultConditionFilter::~DefaultConditionFilter() {}

RC DefaultConditionFilter::init(const ConDesc &left, const ConDesc &right, AttrType attr_type, CompOp comp_op)
{
  null_bitmap_offset_ = -1;
  null_bitmap_size_   = 0;
  if (attr_type <= AttrType::UNDEFINED || attr_type >= AttrType::MAXTYPE) {
    LOG_ERROR("Invalid condition with unsupported attribute type: %d", attr_type);
    return RC::INVALID_ARGUMENT;
  }

  if (comp_op < EQUAL_TO || comp_op >= NO_OP) {
    LOG_ERROR("Invalid condition with unsupported compare operation: %d", comp_op);
    return RC::INVALID_ARGUMENT;
  }

  left_      = left;
  right_     = right;
  attr_type_ = attr_type;
  comp_op_   = comp_op;
  table_     = nullptr;
  return RC::SUCCESS;
}

RC DefaultConditionFilter::init(Table &table, const ConditionSqlNode &condition)
{
  table_ = &table;
  const TableMeta &table_meta = table.table_meta();
  ConDesc          left;
  ConDesc          right;
  null_bitmap_offset_ = table_meta.null_bitmap_offset();
  null_bitmap_size_   = table_meta.null_bitmap_size();

  AttrType type_left  = AttrType::UNDEFINED;
  AttrType type_right = AttrType::UNDEFINED;

  if (1 == condition.left_is_attr) {
    left.is_attr                = true;
    const FieldMeta *field_left = table_meta.field(condition.left_attr.attribute_name.c_str());
    if (nullptr == field_left) {
      LOG_WARN("No such field in condition. %s.%s", table.name(), condition.left_attr.attribute_name.c_str());
      return RC::SCHEMA_FIELD_MISSING;
    }
    left.attr_length = field_left->len();
    left.attr_offset = field_left->offset();
    left.field_meta  = field_left;

    type_left = field_left->type();
  } else {
    left.is_attr = false;
    left.value   = condition.left_value;  // 校验type 或者转换类型
    type_left    = condition.left_value.attr_type();

    left.attr_length = 0;
    left.attr_offset = 0;
  }

  if (1 == condition.right_is_attr) {
    right.is_attr                = true;
    const FieldMeta *field_right = table_meta.field(condition.right_attr.attribute_name.c_str());
    if (nullptr == field_right) {
      LOG_WARN("No such field in condition. %s.%s", table.name(), condition.right_attr.attribute_name.c_str());
      return RC::SCHEMA_FIELD_MISSING;
    }
    right.attr_length = field_right->len();
    right.attr_offset = field_right->offset();
    right.field_meta  = field_right;
    type_right        = field_right->type();
  } else {
    right.is_attr = false;
    right.value   = condition.right_value;
    type_right    = condition.right_value.attr_type();

    right.attr_length = 0;
    right.attr_offset = 0;
  }

  // 校验和转换
  //  if (!field_type_compare_compatible_table[type_left][type_right]) {
  //    // 不能比较的两个字段， 要把信息传给客户端
  //    return RC::SCHEMA_FIELD_TYPE_MISMATCH;
  //  }
  // NOTE：这里没有实现不同类型的数据比较，比如整数跟浮点数之间的对比
  // 但是选手们还是要实现。这个功能在预选赛中会出现
  if (type_left != type_right) {
    if (left.is_attr && !right.is_attr) {
      Value cast_value;
      RC    rc = Value::cast_to(right.value, type_left, cast_value);
      if (OB_FAIL(rc)) {
        return rc;
      }
      right.value = cast_value;
      type_right  = type_left;
    } else if (!left.is_attr && right.is_attr) {
      Value cast_value;
      RC    rc = Value::cast_to(left.value, type_right, cast_value);
      if (OB_FAIL(rc)) {
        return rc;
      }
      left.value = cast_value;
      type_left  = type_right;
    } else {
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
  }

  return init(left, right, type_left, condition.comp);
}

bool DefaultConditionFilter::filter(const Record &rec) const
{
  Value left_value;
  Value right_value;

  auto attr_is_null = [&](const ConDesc &desc) -> bool {
    if (!desc.is_attr || desc.field_meta == nullptr || null_bitmap_offset_ < 0 || null_bitmap_size_ <= 0) {
      return false;
    }
    int null_index = desc.field_meta->null_index();
    if (null_index < 0) {
      return false;
    }
    int byte_index = null_index >> 3;
    if (byte_index >= null_bitmap_size_) {
      return false;
    }
    int bit_index = null_index & 7;
    const unsigned char *bitmap = reinterpret_cast<const unsigned char *>(rec.data() + null_bitmap_offset_);
    return ((bitmap[byte_index] >> bit_index) & 0x1) != 0;
  };

  auto fill_attr_value = [&](const ConDesc &desc, AttrType type, Value &target) -> RC {
    if (type == AttrType::TEXTS) {
      if (table_ == nullptr) {
        return RC::INTERNAL;
      }
      const TextRef *text_ref = reinterpret_cast<const TextRef *>(rec.data() + desc.attr_offset);
      std::string    text_buffer;
      RC             rc = table_->read_text(*text_ref, text_buffer);
      if (OB_FAIL(rc)) {
        return rc;
      }
      target.set_string(text_buffer.c_str(), text_buffer.size());
      target.set_type(AttrType::TEXTS);
      return RC::SUCCESS;
    }
    target.set_type(type);
    target.set_data(rec.data() + desc.attr_offset, desc.attr_length);
    return RC::SUCCESS;
  };

  if (left_.is_attr) {  // value
    AttrType left_type = left_.field_meta != nullptr ? left_.field_meta->type() : attr_type_;
    if (attr_is_null(left_)) {
      left_value.set_null(left_type);
    } else {
      RC rc = fill_attr_value(left_, left_type, left_value);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to fetch left attribute value. rc=%s", strrc(rc));
        return false;
      }
    }
  } else {
    left_value.set_value(left_.value);
  }

  if (right_.is_attr) {
    AttrType right_type = right_.field_meta != nullptr ? right_.field_meta->type() : attr_type_;
    if (attr_is_null(right_)) {
      right_value.set_null(right_type);
    } else {
      RC rc = fill_attr_value(right_, right_type, right_value);
      if (OB_FAIL(rc)) {
        LOG_WARN("failed to fetch right attribute value. rc=%s", strrc(rc));
        return false;
      }
    }
  } else {
    right_value.set_value(right_.value);
  }

  if (left_value.is_null() || right_value.is_null()) {
    return false;
  }

  int cmp_result = left_value.compare(right_value);

  switch (comp_op_) {
    case EQUAL_TO: return 0 == cmp_result;
    case LESS_EQUAL: return cmp_result <= 0;
    case NOT_EQUAL: return cmp_result != 0;
    case LESS_THAN: return cmp_result < 0;
    case GREAT_EQUAL: return cmp_result >= 0;
    case GREAT_THAN: return cmp_result > 0;

    default: break;
  }

  LOG_PANIC("Never should print this.");
  return cmp_result;  // should not go here
}

CompositeConditionFilter::~CompositeConditionFilter()
{
  if (memory_owner_) {
    delete[] filters_;
    filters_ = nullptr;
  }
}

RC CompositeConditionFilter::init(const ConditionFilter *filters[], int filter_num, bool own_memory)
{
  filters_      = filters;
  filter_num_   = filter_num;
  memory_owner_ = own_memory;
  return RC::SUCCESS;
}
RC CompositeConditionFilter::init(const ConditionFilter *filters[], int filter_num)
{
  return init(filters, filter_num, false);
}

RC CompositeConditionFilter::init(Table &table, const ConditionSqlNode *conditions, int condition_num)
{
  if (condition_num == 0) {
    return RC::SUCCESS;
  }
  if (conditions == nullptr) {
    return RC::INVALID_ARGUMENT;
  }

  RC                rc                = RC::SUCCESS;
  ConditionFilter **condition_filters = new ConditionFilter *[condition_num];
  for (int i = 0; i < condition_num; i++) {
    DefaultConditionFilter *default_condition_filter = new DefaultConditionFilter();
    rc                                               = default_condition_filter->init(table, conditions[i]);
    if (rc != RC::SUCCESS) {
      delete default_condition_filter;
      for (int j = i - 1; j >= 0; j--) {
        delete condition_filters[j];
        condition_filters[j] = nullptr;
      }
      delete[] condition_filters;
      condition_filters = nullptr;
      return rc;
    }
    condition_filters[i] = default_condition_filter;
  }
  return init((const ConditionFilter **)condition_filters, condition_num, true);
}

bool CompositeConditionFilter::filter(const Record &rec) const
{
  for (int i = 0; i < filter_num_; i++) {
    if (!filters_[i]->filter(rec)) {
      return false;
    }
  }
  return true;
}
