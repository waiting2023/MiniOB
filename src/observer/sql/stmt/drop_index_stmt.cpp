/* Copyright (c) 2021 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "sql/stmt/drop_index_stmt.h"

#include "common/lang/string.h"
#include "common/log/log.h"
#include "storage/db/db.h"
#include "storage/table/table.h"

RC DropIndexStmt::create(Db *db, const DropIndexSqlNode &drop_index, Stmt *&stmt)
{
  stmt = nullptr;

  if (db == nullptr) {
    return RC::INVALID_ARGUMENT;
  }

  const string &table_name = drop_index.relation_name;
  const string &index_name = drop_index.index_name;
  if (common::is_blank(table_name.c_str()) || common::is_blank(index_name.c_str())) {
    LOG_WARN("invalid argument. table(%s) or index(%s) empty", table_name.c_str(), index_name.c_str());
    return RC::INVALID_ARGUMENT;
  }

  Table *table = db->find_table(table_name.c_str());
  if (nullptr == table) {
    LOG_WARN("no such table. db=%s, table_name=%s", db->name(), table_name.c_str());
    return RC::SCHEMA_TABLE_NOT_EXIST;
  }

  Index *index = table->find_index(index_name.c_str());
  if (nullptr == index) {
    LOG_WARN("no such index. table=%s, index=%s", table_name.c_str(), index_name.c_str());
    return RC::SCHEMA_INDEX_NOT_EXIST;
  }

  stmt = new DropIndexStmt(table, index_name);
  return RC::SUCCESS;
}

