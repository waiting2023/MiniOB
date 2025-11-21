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

#include "storage/index/index.h"

RC Index::init(const IndexMeta &index_meta, const vector<const FieldMeta *> &field_metas)
{
  index_meta_ = index_meta;
  field_metas_ = field_metas;
  unique_ = index_meta.is_unique();
  if (!field_metas_.empty() && field_metas_[0] != nullptr) {
    field_meta_ = *(field_metas_[0]);
  }
  key_length_ = 0;
  for (const FieldMeta *field_meta : field_metas_) {
    if (field_meta != nullptr) {
      key_length_ += field_meta->len();
    }
  }
  return RC::SUCCESS;
}
