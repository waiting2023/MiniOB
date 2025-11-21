/* Copyright (c) 2024 OceanBase and/or its affiliates. All rights reserved.
miniob is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
         http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once

#include <string>
#include <vector>

class Table;

struct TableBinding
{
  Table       *table = nullptr;
  std::string  alias;
};

class BinderContext
{
public:
  explicit BinderContext(const BinderContext *parent = nullptr) : parent_(parent) {}
  virtual ~BinderContext() = default;

  void set_parent(const BinderContext *parent) { parent_ = parent; }

  void add_table(Table *table, const std::string &alias = std::string())
  {
    table_bindings_.push_back({table, alias});
  }

  Table *find_table(const char *table_name) const;
  const TableBinding *find_table_binding(const char *table_name) const;
  const TableBinding *find_table_binding_by_table(const Table *table) const;

  void collect_bindings(std::vector<TableBinding> &bindings) const;
  void import_bindings(const std::vector<TableBinding> &bindings);

  const std::vector<TableBinding> &table_bindings() const { return table_bindings_; }

private:
  std::vector<TableBinding> table_bindings_;
  const BinderContext      *parent_ = nullptr;
};
