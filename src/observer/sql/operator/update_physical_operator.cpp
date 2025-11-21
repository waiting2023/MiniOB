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
// Created by WangYunlai on 2022/6/27.
//

#include "sql/operator/update_physical_operator.h"
#include <algorithm>
#include <cstring>
#include "common/log/log.h"
#include "storage/table/table.h"
#include "storage/trx/trx.h"
#include "sql/expr/tuple.h"
#include "common/lang/bitmap.h"

RC UpdatePhysicalOperator::open(Trx *trx)
{
  if (children_.empty()) {
    return RC::SUCCESS;
  }

  unique_ptr<PhysicalOperator> &child = children_[0];

  RC rc = child->open(trx);
  if (rc != RC::SUCCESS) {
    LOG_WARN("failed to open child operator: %s", strrc(rc));
    return rc;
  }

  trx_ = trx;

  if (fields_.size() != expressions_.size()) {
    LOG_ERROR("mismatched field/expression size for update");
    child->close();
    return RC::INTERNAL;
  }

  for (unique_ptr<Expression> &expr : expressions_) {
    RC init_rc = expr->init(trx);
    if (init_rc != RC::SUCCESS) {
      LOG_WARN("failed to init update expression. rc=%s", strrc(init_rc));
      child->close();
      return init_rc;
    }
  }

  // 先收集所有需要更新的记录
  while (OB_SUCC(rc = child->next())) {
    Tuple *tuple = child->current_tuple();
    if (nullptr == tuple) {
      LOG_WARN("failed to get current record: %s", strrc(rc));
      child->close();
      return rc;
    }

    RowTuple *row_tuple = static_cast<RowTuple *>(tuple);
    Record   &old_record = row_tuple->record();

    // 创建新记录，复制旧记录的数据
    int   record_size = table_->table_meta().record_size();
    char *new_record_data = (char *)malloc(record_size);
    memcpy(new_record_data, old_record.data(), record_size);

    for (size_t field_idx = 0; field_idx < fields_.size(); field_idx++) {
      const FieldMeta *field_meta = fields_[field_idx];
      Value            value;
      RC eval_rc = expressions_[field_idx]->get_value(*tuple, value);
      if (eval_rc != RC::SUCCESS) {
        LOG_WARN("failed to evaluate update expression. rc=%s", strrc(eval_rc));
        free(new_record_data);
        child->close();
        return eval_rc;
      }
      if (value.is_null() && !field_meta->nullable()) {
        LOG_WARN("field does not allow null value. table=%s field=%s", table_->name(), field_meta->name());
        free(new_record_data);
        child->close();
        return RC::SCHEMA_FIELD_NOT_NULL;
      }
      if (!value.is_null() && value.attr_type() != field_meta->type()) {
        Value cast_value;
        RC    cast_rc = Value::cast_to(value, field_meta->type(), cast_value);
        if (cast_rc != RC::SUCCESS) {
          LOG_WARN("failed to cast update value. rc=%s", strrc(cast_rc));
          free(new_record_data);
          child->close();
          return cast_rc;
        }
        value = std::move(cast_value);
      }

      RC set_rc = table_->set_value_to_record(new_record_data, value, field_meta);
      if (OB_FAIL(set_rc)) {
        LOG_WARN("failed to set value when updating record. rc=%s", strrc(set_rc));
        free(new_record_data);
        child->close();
        return set_rc;
      }
    }

    Record new_record;
    new_record.set_data_owner(new_record_data, record_size);
    new_record.set_rid(old_record.rid());

    // 复制记录到向量中（需要深拷贝，因为old_record会在child关闭后失效）
    Record old_record_copy;
    rc = old_record_copy.copy_data(old_record.data(), old_record.len());
    if (OB_FAIL(rc)) {
      LOG_WARN("failed to copy record data: %s", strrc(rc));
      free(new_record_data);
      child->close();
      return rc;
    }
    old_record_copy.set_rid(old_record.rid());
    
    records_.emplace_back(std::move(old_record_copy), std::move(new_record));
  }

  if (rc == RC::RECORD_EOF) {
    rc = RC::SUCCESS;
  }

  // 关闭子操作符，释放读锁
  child->close();

  // 先收集记录再更新
  // 记录的有效性由事务来保证，如果事务不保证更新的有效性，那说明此事务类型不支持并发控制，比如VacuousTrx
  for (auto &record_pair : records_) {
    rc = trx_->update_record(table_, record_pair.first, record_pair.second);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to update record: %s", strrc(rc));
      return rc;
    }
  }

  return rc;
}

RC UpdatePhysicalOperator::next()
{
  return RC::RECORD_EOF;
}

RC UpdatePhysicalOperator::close()
{
  records_.clear();
  return RC::SUCCESS;
}
