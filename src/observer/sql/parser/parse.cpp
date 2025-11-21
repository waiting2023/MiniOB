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
// Created by Meiyi
//

#include "sql/parser/parse.h"
#include "common/log/log.h"
#include "sql/expr/expression.h"
#include "sql/expr/expression_iterator.h"
#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

bool g_text_type_pending = false;

RC parse(char *st, ParsedSqlNode *sqln);

namespace {

struct ExistsPlaceholder
{
  std::string marker;
  bool        negated = false;
  std::string subquery_sql;
};

struct PlaceholderState
{
  bool                                  negated = false;
  std::string                           marker;
  std::string                           subquery_sql;
  std::unique_ptr<SelectSqlNode>        select_sql;
  bool                                  consumed = false;
};

bool is_identifier_char(char ch)
{
  return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
}

bool is_keyword_boundary(const std::string &sql, size_t start, size_t end)
{
  if (start > 0 && is_identifier_char(sql[start - 1])) {
    return false;
  }
  if (end < sql.size() && is_identifier_char(sql[end])) {
    return false;
  }
  return true;
}

size_t skip_spaces(const std::string &sql, size_t pos)
{
  while (pos < sql.size() && std::isspace(static_cast<unsigned char>(sql[pos]))) {
    pos++;
  }
  return pos;
}

size_t find_matching_parenthesis(const std::string &sql, size_t open_pos)
{
  bool in_single_quote = false;
  bool in_double_quote = false;
  int  depth           = 0;
  for (size_t i = open_pos; i < sql.size(); ++i) {
    char ch = sql[i];
    if (ch == '\'' && !in_double_quote) {
      in_single_quote = !in_single_quote;
      continue;
    }
    if (ch == '"' && !in_single_quote) {
      in_double_quote = !in_double_quote;
      continue;
    }
    if (in_single_quote || in_double_quote) {
      continue;
    }
    if (ch == '(') {
      depth++;
    } else if (ch == ')') {
      depth--;
      if (depth == 0) {
        return i;
      }
      if (depth < 0) {
        return std::string::npos;
      }
    }
  }
  return std::string::npos;
}

RC rewrite_exists_clauses(
    const std::string &sql, std::string &rewritten_sql, std::vector<ExistsPlaceholder> &placeholders)
{
  std::string result;
  std::string upper(sql);
  std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char ch) { return std::toupper(ch); });
  bool in_single_quote = false;
  bool in_double_quote = false;
  size_t pos = 0;
  size_t last_copy_pos = 0;

  while (pos < sql.size()) {
    char ch = sql[pos];
    if (ch == '\'' && !in_double_quote) {
      in_single_quote = !in_single_quote;
      pos++;
      continue;
    }
    if (ch == '"' && !in_single_quote) {
      in_double_quote = !in_double_quote;
      pos++;
      continue;
    }
    if (in_single_quote || in_double_quote) {
      pos++;
      continue;
    }

    bool    negated        = false;
    size_t  keyword_start  = std::string::npos;
    size_t  keyword_end    = pos;

    if (upper.compare(pos, 3, "NOT") == 0 && is_keyword_boundary(sql, pos, pos + 3)) {
      size_t after_not = skip_spaces(sql, pos + 3);
      if (upper.compare(after_not, 6, "EXISTS") == 0 && is_keyword_boundary(sql, after_not, after_not + 6)) {
        negated       = true;
        keyword_start = pos;
        keyword_end   = after_not + 6;
      }
    }

    if (keyword_start == std::string::npos && upper.compare(pos, 6, "EXISTS") == 0 &&
        is_keyword_boundary(sql, pos, pos + 6)) {
      keyword_start = pos;
      keyword_end   = pos + 6;
    }

    if (keyword_start != std::string::npos) {
      size_t open_pos = skip_spaces(sql, keyword_end);
      if (open_pos >= sql.size() || sql[open_pos] != '(') {
        pos++;
        continue;
      }
      size_t close_pos = find_matching_parenthesis(sql, open_pos);
      if (close_pos == std::string::npos) {
        pos++;
        continue;
      }

      std::string subquery_sql = sql.substr(open_pos + 1, close_pos - open_pos - 1);
      std::string marker = "__miniob_exists_placeholder_" + std::to_string(placeholders.size()) + "__";
      placeholders.push_back({marker, negated, std::move(subquery_sql)});

      if (result.empty()) {
        result.reserve(sql.size());
      }
      result.append(sql.substr(last_copy_pos, keyword_start - last_copy_pos));
      result.push_back('\'');
      result.append(marker);
      result.push_back('\'');
      last_copy_pos = close_pos + 1;
      pos           = close_pos + 1;
      continue;
    }

    pos++;
  }

  if (placeholders.empty()) {
    rewritten_sql = sql;
  } else {
    result.append(sql.substr(last_copy_pos));
    rewritten_sql = std::move(result);
  }
  return RC::SUCCESS;
}

class ExistsPlaceholderResolver
{
public:
  explicit ExistsPlaceholderResolver(std::vector<ExistsPlaceholder> placeholders)
  {
    for (auto &placeholder : placeholders) {
      PlaceholderState state;
      state.negated       = placeholder.negated;
      state.marker        = placeholder.marker;
      state.subquery_sql  = std::move(placeholder.subquery_sql);
      placeholder_map_.emplace(state.marker, std::move(state));
    }
  }

  RC resolve(ParsedSqlResult &result)
  {
    if (placeholder_map_.empty()) {
      return RC::SUCCESS;
    }

    for (auto &sql_node : result.sql_nodes()) {
      RC rc = replace_in_parsed_node(*sql_node);
      if (rc != RC::SUCCESS) {
        return rc;
      }
    }

    return RC::SUCCESS;
  }

private:
  RC ensure_subquery_parsed(PlaceholderState &state)
  {
    if (state.select_sql != nullptr) {
      return RC::SUCCESS;
    }

    ParsedSqlResult subquery_result;
    RC rc = parse(state.subquery_sql.c_str(), &subquery_result);
    if (rc != RC::SUCCESS) {
      LOG_WARN("failed to parse exists subquery. sql=%s", state.subquery_sql.c_str());
      return rc;
    }
    if (subquery_result.sql_nodes().size() != 1 ||
        subquery_result.sql_nodes()[0]->flag != SCF_SELECT) {
      LOG_WARN("exists subquery must be SELECT statement");
      return RC::SQL_SYNTAX;
    }
    state.select_sql = std::make_unique<SelectSqlNode>(
        std::move(subquery_result.sql_nodes()[0]->selection));
    return RC::SUCCESS;
  }

  RC build_exists_expression(PlaceholderState &state, std::unique_ptr<Expression> &expr)
  {
    RC rc = ensure_subquery_parsed(state);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    auto subquery_sql = std::make_unique<SelectSqlNode>(std::move(*state.select_sql));
    state.select_sql.reset();
    auto unbound_subquery =
        std::make_unique<UnboundSubqueryExpr>(std::move(subquery_sql), UnboundSubqueryExpr::SubqueryType::LIST);
    unbound_subquery->set_require_single_column(false);
    auto exists_expr = std::make_unique<ExistsExpr>(std::move(unbound_subquery), state.negated);
    exists_expr->set_name(state.marker);
    expr = std::move(exists_expr);
    state.consumed = true;
    return RC::SUCCESS;
  }

  RC replace_expression(std::unique_ptr<Expression> &expr)
  {
    if (expr == nullptr) {
      return RC::SUCCESS;
    }

    if (expr->type() == ExprType::VALUE) {
      Value value;
      expr->try_get_value(value);
      if (!value.is_null() && value.attr_type() == AttrType::CHARS) {
        auto iter = placeholder_map_.find(value.get_string());
        if (iter != placeholder_map_.end()) {
          std::unique_ptr<Expression> exists_expr;
          RC rc = build_exists_expression(iter->second, exists_expr);
          if (rc != RC::SUCCESS) {
            return rc;
          }
          expr = std::move(exists_expr);
          return RC::SUCCESS;
        }
      }
    }

    auto callback = [&](std::unique_ptr<Expression> &child) -> RC {
      return replace_expression(child);
    };
    return ExpressionIterator::iterate_child_expr(*expr, callback);
  }

  RC replace_expression(Expression *&expr)
  {
    if (expr == nullptr) {
      return RC::SUCCESS;
    }
    std::unique_ptr<Expression> holder(expr);
    RC rc = replace_expression(holder);
    expr = holder.release();
    return rc;
  }

  void replace_expression_list(std::vector<std::unique_ptr<Expression>> &exprs)
  {
    for (auto &expr : exprs) {
      replace_expression(expr);
    }
  }

  void replace_condition_list(std::vector<ConditionSqlNode> &conditions)
  {
    for (ConditionSqlNode &condition : conditions) {
      if (condition.expression != nullptr) {
        replace_expression(condition.expression);
      }
    }
  }

  void replace_order_by_list(std::vector<OrderBySqlNode> &order_bys)
  {
    for (auto &order_by : order_bys) {
      replace_expression(order_by.expression);
    }
  }

  void replace_join_list(std::vector<JoinSqlNode> &joins)
  {
    for (auto &join : joins) {
      replace_expression_list(join.on_conditions);
    }
  }

  void replace_update_assignments(std::vector<UpdateAssignSqlNode> &assignments)
  {
    for (auto &assignment : assignments) {
      replace_expression(assignment.expression);
    }
  }

  RC replace_in_select(SelectSqlNode &select_node)
  {
    replace_expression_list(select_node.expressions);
    replace_expression_list(select_node.where_conditions);
    replace_expression_list(select_node.group_by);
    replace_condition_list(select_node.conditions);
    replace_condition_list(select_node.having_conditions);
    replace_order_by_list(select_node.order_bys);
    replace_join_list(select_node.joins);
    return RC::SUCCESS;
  }

  RC replace_in_set_query(SetQuerySqlNode &set_query)
  {
    if (set_query.first) {
    RC rc = replace_in_select(*set_query.first);
    if (rc != RC::SUCCESS) {
      return rc;
    }
    }
    for (auto &op : set_query.unions) {
      if (op.select) {
        RC rc = replace_in_select(*op.select);
        if (rc != RC::SUCCESS) {
          return rc;
        }
      }
    }
    return RC::SUCCESS;
  }

  RC replace_in_parsed_node(ParsedSqlNode &node)
  {
    switch (node.flag) {
      case SCF_SELECT:
        return replace_in_select(node.selection);
      case SCF_SET_SELECT:
        return replace_in_set_query(node.set_query);
      case SCF_UPDATE:
        replace_update_assignments(node.update.assignments);
        replace_condition_list(node.update.conditions);
        return RC::SUCCESS;
      case SCF_DELETE:
        replace_condition_list(node.deletion.conditions);
        return RC::SUCCESS;
      case SCF_EXPLAIN:
        if (node.explain.sql_node != nullptr) {
          return replace_in_parsed_node(*node.explain.sql_node);
        }
        return RC::SUCCESS;
      default:
        return RC::SUCCESS;
    }
  }

private:
  std::unordered_map<std::string, PlaceholderState> placeholder_map_;
};

}  // namespace

ParsedSqlNode::ParsedSqlNode() : flag(SCF_ERROR) {}

ParsedSqlNode::ParsedSqlNode(SqlCommandFlag _flag) : flag(_flag) {}

void ParsedSqlResult::add_sql_node(unique_ptr<ParsedSqlNode> sql_node)
{
  sql_nodes_.emplace_back(std::move(sql_node));
}

////////////////////////////////////////////////////////////////////////////////

int sql_parse(const char *st, ParsedSqlResult *sql_result);

RC parse(const char *st, ParsedSqlResult *sql_result)
{
  if (st == nullptr || sql_result == nullptr) {
    return RC::INVALID_ARGUMENT;
  }

  std::string sql_text(st);
  std::string rewritten_sql;
  std::vector<ExistsPlaceholder> placeholders;
  RC rc = rewrite_exists_clauses(sql_text, rewritten_sql, placeholders);
  if (rc != RC::SUCCESS) {
    return rc;
  }

  sql_result->sql_nodes().clear();
  int parse_result = sql_parse(rewritten_sql.c_str(), sql_result);
  if (parse_result != 0) {
    return RC::SQL_SYNTAX;
  }

  ExistsPlaceholderResolver resolver(std::move(placeholders));
  return resolver.resolve(*sql_result);
}
