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
#include "common/lang/sstream.h"
#include "common/log/log.h"
#include "common/type/date_type.h"
#include "common/value.h"
#include "storage/common/column.h"
#include <cstring>
#include <cstdlib>

bool DateType::is_leap_year(int year)
{
  if (year % 4 != 0) {
    return false;
  }
  if (year % 100 != 0) {
    return true;
  }
  return year % 400 == 0;
}

int DateType::days_in_month(int year, int month)
{
  static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month == 2 && is_leap_year(year)) {
    return 29;
  }
  if (month >= 1 && month <= 12) {
    return days[month - 1];
  }
  return 0;
}

RC DateType::parse_date_string(const string &date_str, int &days)
{
  // 移除引号（如果有）
  string date = date_str;
  if (!date.empty() && (date[0] == '\'' || date[0] == '"')) {
    date = date.substr(1, date.length() - 2);
  }

  // 解析日期字符串，支持 'YYYY-MM-DD' 和 'YYYY-M-D' 格式
  int year = 0, month = 0, day = 0;
  const char *str = date.c_str();
  char *endptr;

  // 解析年份
  year = strtol(str, &endptr, 10);
  if (endptr == str || *endptr != '-' || year <= 0) {
    return RC::INVALID_ARGUMENT;
  }

  // 解析月份
  str = endptr + 1;
  month = strtol(str, &endptr, 10);
  if (endptr == str || *endptr != '-') {
    return RC::INVALID_ARGUMENT;
  }

  // 解析日期
  str = endptr + 1;
  day = strtol(str, &endptr, 10);
  if (endptr == str || (*endptr != '\0' && *endptr != '\'' && *endptr != '"')) {
    return RC::INVALID_ARGUMENT;
  }

  // 验证日期合法性
  if (month < 1 || month > 12) {
    return RC::INVALID_ARGUMENT;
  }

  int max_day = days_in_month(year, month);
  if (day < 1 || day > max_day) {
    return RC::INVALID_ARGUMENT;
  }

  // 计算从1970-01-01开始的天数
  days = 0;
  
  // 计算年份贡献的天数
  for (int y = 1970; y < year; y++) {
    days += is_leap_year(y) ? 366 : 365;
  }
  for (int y = year; y < 1970; y++) {
    days -= is_leap_year(y) ? 366 : 365;
  }

  // 计算月份贡献的天数
  for (int m = 1; m < month; m++) {
    days += days_in_month(year, m);
  }

  // 加上日期
  days += (day - 1);

  return RC::SUCCESS;
}

void DateType::days_to_date_string(int days, string &date_str)
{
  int year = 1970;
  int month = 1;
  int day = 1;

  // 处理负数天数（1970年之前的日期）
  if (days < 0) {
    // 向前计算年份
    int remaining_days = -days;
    while (remaining_days > 0) {
      year--;
      int year_days = is_leap_year(year) ? 366 : 365;
      if (remaining_days >= year_days) {
        remaining_days -= year_days;
      } else {
        // 计算月份和日期
        for (int m = 12; m >= 1; m--) {
          int month_days = days_in_month(year, m);
          if (remaining_days >= month_days) {
            remaining_days -= month_days;
          } else {
            month = m;
            day = month_days - remaining_days + 1;
            remaining_days = 0;
            break;
          }
        }
        break;
      }
    }
  } else {
    // 处理正数天数（1970年之后的日期）
    int remaining_days = days;
    
    // 计算年份
    while (remaining_days >= (is_leap_year(year) ? 366 : 365)) {
      remaining_days -= (is_leap_year(year) ? 366 : 365);
      year++;
    }

    // 计算月份
    while (remaining_days >= days_in_month(year, month)) {
      remaining_days -= days_in_month(year, month);
      month++;
    }

    // 计算日期
    day = remaining_days + 1;
  }

  // 格式化为 'YYYY-MM-DD' 格式
  stringstream ss;
  ss << year << "-";
  if (month < 10) {
    ss << "0";
  }
  ss << month << "-";
  if (day < 10) {
    ss << "0";
  }
  ss << day;
  date_str = ss.str();
}

int DateType::compare(const Value &left, const Value &right) const
{
  ASSERT(left.attr_type() == AttrType::DATES, "left type is not date");
  ASSERT(right.attr_type() == AttrType::DATES, "right type is not date");
  return common::compare_int((void *)&left.value_.int_value_, (void *)&right.value_.int_value_);
}

int DateType::compare(const Column &left, const Column &right, int left_idx, int right_idx) const
{
  ASSERT(left.attr_type() == AttrType::DATES, "left type is not date");
  ASSERT(right.attr_type() == AttrType::DATES, "right type is not date");
  return common::compare_int((void *)&((int*)left.data())[left_idx],
      (void *)&((int*)right.data())[right_idx]);
}

RC DateType::cast_to(const Value &val, AttrType type, Value &result) const
{
  switch (type) {
    case AttrType::DATES: {
      // 如果源类型是字符串，尝试解析为日期
      if (is_string_type(val.attr_type())) {
        string date_str = val.get_string();
        int days = 0;
        RC rc = parse_date_string(date_str, days);
        if (rc != RC::SUCCESS) {
          return rc;
        }
        result.set_int(days);
        result.set_type(AttrType::DATES);
        return RC::SUCCESS;
      }
      // 如果已经是日期类型，直接复制
      if (val.attr_type() == AttrType::DATES) {
        result = val;
        return RC::SUCCESS;
      }
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
    }
    default:
      LOG_WARN("unsupported type %d", type);
      return RC::SCHEMA_FIELD_TYPE_MISMATCH;
  }
}

RC DateType::set_value_from_str(Value &val, const string &data) const
{
  int days = 0;
  RC rc = parse_date_string(data, days);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  val.set_int(days);  // DATE类型使用int存储天数
  val.set_type(AttrType::DATES);
  return RC::SUCCESS;
}

RC DateType::to_string(const Value &val, string &result) const
{
  ASSERT(val.attr_type() == AttrType::DATES, "value type is not date");
  int days = val.value_.int_value_;
  days_to_date_string(days, result);
  return RC::SUCCESS;
}
