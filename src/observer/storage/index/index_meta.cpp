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
// Created by Wangyunlai.wyl on 2021/5/18.
//

#include "storage/index/index_meta.h"
#include "common/lang/string.h"
#include "common/log/log.h"
#include "storage/field/field_meta.h"
#include "storage/table/table_meta.h"
#include "json/json.h"

const static Json::StaticString FIELD_NAME("name");
const static Json::StaticString FIELD_FIELD_NAME("field_name");
const static Json::StaticString FIELD_FIELD_NAMES("field_names");
const static Json::StaticString FIELD_UNIQUE("unique");

RC IndexMeta::init(const char *name, const std::vector<const FieldMeta *> &fields, bool is_unique)
{
  if (common::is_blank(name) || fields.empty()) {
    LOG_ERROR("Failed to init index meta. name is empty or field list empty.");
    return RC::INVALID_ARGUMENT;
  }

  name_ = name;
  is_unique_ = is_unique;
  field_names_.clear();
  field_names_.reserve(fields.size());
  for (const FieldMeta *field : fields) {
    if (field == nullptr) {
      LOG_ERROR("Invalid field meta when init index(%s)", name);
      return RC::INVALID_ARGUMENT;
    }
    field_names_.emplace_back(field->name());
  }
  return RC::SUCCESS;
}

void IndexMeta::to_json(Json::Value &json_value) const
{
  json_value[FIELD_NAME] = name_;
  if (!field_names_.empty()) {
    json_value[FIELD_FIELD_NAME] = field_names_.front();
  }

  Json::Value fields_value(Json::arrayValue);
  for (const string &field_name : field_names_) {
    fields_value.append(field_name);
  }
  json_value[FIELD_FIELD_NAMES] = std::move(fields_value);
  json_value[FIELD_UNIQUE]      = is_unique_;
}

RC IndexMeta::from_json(const TableMeta &table, const Json::Value &json_value, IndexMeta &index)
{
  const Json::Value &name_value = json_value[FIELD_NAME];
  if (!name_value.isString()) {
    LOG_ERROR("Index name is not a string. json value=%s", name_value.toStyledString().c_str());
    return RC::INTERNAL;
  }

  std::vector<string> field_names;
  const Json::Value &field_array = json_value[FIELD_FIELD_NAMES];
  if (field_array.isArray() && !field_array.empty()) {
    for (const auto &field_value : field_array) {
      if (!field_value.isString()) {
        LOG_ERROR("Field name of index [%s] is not a string. json value=%s",
            name_value.asCString(), field_value.toStyledString().c_str());
        return RC::INTERNAL;
      }
      field_names.emplace_back(field_value.asString());
    }
  } else {
    const Json::Value &field_value = json_value[FIELD_FIELD_NAME];
    if (!field_value.isString()) {
      LOG_ERROR("Field name of index [%s] is not a string. json value=%s",
          name_value.asCString(), field_value.toStyledString().c_str());
      return RC::INTERNAL;
    }
    field_names.emplace_back(field_value.asString());
  }

  std::vector<const FieldMeta *> field_metas;
  field_metas.reserve(field_names.size());
  for (const string &field_name : field_names) {
    const FieldMeta *field = table.field(field_name.c_str());
    if (nullptr == field) {
      LOG_ERROR("Deserialize index [%s]: no such field: %s", name_value.asCString(), field_name.c_str());
      return RC::SCHEMA_FIELD_MISSING;
    }
    field_metas.push_back(field);
  }

  bool is_unique = false;
  const Json::Value &unique_value = json_value[FIELD_UNIQUE];
  if (unique_value.isBool()) {
    is_unique = unique_value.asBool();
  }

  return index.init(name_value.asCString(), field_metas, is_unique);
}

const char *IndexMeta::name() const { return name_.c_str(); }

const char *IndexMeta::field(int idx) const
{
  if (idx < 0 || idx >= field_num()) {
    return nullptr;
  }
  return field_names_[idx].c_str();
}

void IndexMeta::desc(ostream &os) const
{
  os << "index name=" << name_ << ", fields=[";
  for (size_t i = 0; i < field_names_.size(); i++) {
    if (i != 0) {
      os << ",";
    }
    os << field_names_[i];
  }
  os << "], unique=" << (is_unique_ ? "true" : "false");
}
