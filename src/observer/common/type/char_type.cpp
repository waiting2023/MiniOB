/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "common/lang/comparator.h"
#include "common/log/log.h"
#include "common/type/char_type.h"
#include "common/value.h"

int CharType::compare(const Value &left, const Value &right) const
{
  ASSERT(is_string_type(left.attr_type()) && is_string_type(right.attr_type()), "invalid type");
  return common::compare_string(
      (void *)left.value_.pointer_value_, left.length_, (void *)right.value_.pointer_value_, right.length_);
}

RC CharType::set_value_from_str(Value &val, const string &data) const
{
  val.set_string(data.c_str());
  val.set_type(attr_type_);
  return RC::SUCCESS;
}

RC CharType::cast_to(const Value &val, AttrType type, Value &result) const
{
  switch (type) {
    case AttrType::INTS: {
      result.set_int(val.get_int());
      return RC::SUCCESS;
    }
    case AttrType::FLOATS: {
      result.set_float(val.get_double());
      return RC::SUCCESS;
    }
    case AttrType::BOOLEANS: {
      result.set_boolean(val.get_boolean());
      return RC::SUCCESS;
    }
    case AttrType::DATES: {
      // 将字符串转换为日期
      return DataType::type_instance(AttrType::DATES)->cast_to(val, type, result);
    }
    case AttrType::CHARS:
    case AttrType::TEXTS: {
      result.set_string(val.get_string().c_str());
      result.set_type(type);
      return RC::SUCCESS;
    }
    default: return RC::UNSUPPORTED;
  }
}

int CharType::cast_cost(AttrType type)
{
  if (type == attr_type_) {
    return 0;
  }
  if (is_string_type(type)) {
    return 0;
  }
  if (type == AttrType::INTS || type == AttrType::FLOATS || type == AttrType::BOOLEANS || type == AttrType::DATES) {
    return 1;
  }
  return INT32_MAX;
}

RC CharType::to_string(const Value &val, string &result) const
{
  stringstream ss;
  ss << val.value_.pointer_value_;
  result = ss.str();
  return RC::SUCCESS;
}
