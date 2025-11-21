/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include "common/type/data_type.h"

/**
 * @brief 日期类型
 * @ingroup DataType
 */
class DateType : public DataType
{
public:
  DateType() : DataType(AttrType::DATES) {}
  virtual ~DateType() {}

  int compare(const Value &left, const Value &right) const override;
  int compare(const Column &left, const Column &right, int left_idx, int right_idx) const override;

  RC cast_to(const Value &val, AttrType type, Value &result) const override;

  int cast_cost(const AttrType type) override
  {
    if (type == AttrType::DATES) {
      return 0;
    }
    return INT32_MAX;
  }

  RC set_value_from_str(Value &val, const string &data) const override;

  RC to_string(const Value &val, string &result) const override;

private:
  /**
   * @brief 检查是否为闰年
   */
  static bool is_leap_year(int year);

  /**
   * @brief 获取指定年月的天数
   */
  static int days_in_month(int year, int month);

  /**
   * @brief 将日期字符串解析为从1970-01-01开始的天数
   * @param date_str 日期字符串，格式为 'YYYY-MM-DD' 或 'YYYY-M-D'
   * @param days 输出的天数
   * @return RC::SUCCESS 成功，RC::INVALID_ARGUMENT 日期格式错误或日期不合法
   */
  static RC parse_date_string(const string &date_str, int &days);

  /**
   * @brief 将天数转换为日期字符串
   * @param days 从1970-01-01开始的天数
   * @param date_str 输出的日期字符串，格式为 'YYYY-MM-DD'
   */
  static void days_to_date_string(int days, string &date_str);
};

