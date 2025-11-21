
%{

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>

#include "common/log/log.h"
#include "common/lang/string.h"
#include "sql/parser/parse_defs.h"
#include "sql/parser/yacc_sql.hpp"
#include "sql/parser/lex_sql.h"
#include "sql/expr/expression.h"

using namespace std;

// 全局变量：用于存储混合语法中的隐式连接表（FROM t1 INNER JOIN t2 ON ..., t3）
static vector<RelationSqlNode> *g_implicit_relations_from_join = nullptr;

string token_name(const char *sql_string, YYLTYPE *llocp)
{
  return string(sql_string + llocp->first_column, llocp->last_column - llocp->first_column + 1);
}

int yyerror(YYLTYPE *llocp, const char *sql_string, ParsedSqlResult *sql_result, yyscan_t scanner, const char *msg)
{
  unique_ptr<ParsedSqlNode> error_sql_node = make_unique<ParsedSqlNode>(SCF_ERROR);
  error_sql_node->error.error_msg = msg;
  error_sql_node->error.line = llocp->first_line;
  error_sql_node->error.column = llocp->first_column;
  sql_result->add_sql_node(std::move(error_sql_node));
  return 0;
}

ArithmeticExpr *create_arithmetic_expression(ArithmeticExpr::Type type,
                                             Expression *left,
                                             Expression *right,
                                             const char *sql_string,
                                             YYLTYPE *llocp)
{
  ArithmeticExpr *expr = new ArithmeticExpr(type, left, right);
  expr->set_name(token_name(sql_string, llocp));
  return expr;
}

UnboundAggregateExpr *create_aggregate_expression(const char *aggregate_name,
                                           vector<unique_ptr<Expression>> *arguments,
                                           const char *sql_string,
                                           YYLTYPE *llocp)
{
  UnboundAggregateExpr *expr = nullptr;
  if (arguments == nullptr) {
    expr = new UnboundAggregateExpr(aggregate_name, vector<unique_ptr<Expression>>());
  } else {
    expr = new UnboundAggregateExpr(aggregate_name, std::move(*arguments));
    delete arguments;
  }
  expr->set_name(token_name(sql_string, llocp));
  return expr;
}

extern bool g_text_type_pending;

%}

%define api.pure full
%define parse.error verbose
/** 启用位置标识 **/
%locations
%lex-param { yyscan_t scanner }
/** 这些定义了在yyparse函数中的参数 **/
%parse-param { const char * sql_string }
%parse-param { ParsedSqlResult * sql_result }
%parse-param { void * scanner }

//标识tokens
%token  SEMICOLON
        BY
        CREATE
        DROP
        GROUP
        ORDER
        TABLE
        TABLES
        INDEX
        CALC
        SELECT
        DESC
        ASC
        SHOW
        SYNC
        INSERT
        DELETE
        UPDATE
        LBRACE
        RBRACE
        COMMA
        AS
        TRX_BEGIN
        TRX_COMMIT
        TRX_ROLLBACK
        INT_T
        STRING_T
        FLOAT_T
        VECTOR_T
        DATE_T
        HELP
        EXIT
        DOT //QUOTE
        INTO
        VALUES
        FROM
        WHERE
        HAVING
        AND
        SET
        ON
        INNER
        JOIN
        LOAD
        DATA
        INFILE
        EXPLAIN
        STORAGE
        FORMAT
        PRIMARY
        KEY
        UNIQUE
        ANALYZE
        UNION
        ALL
        LENGTH_F
        ROUND_F
        DATE_FORMAT_F
        IN_T
        FIELDS
        TERMINATED
        ENCLOSED
        NOT_T
        IS_T
        NULL_T
        EQ
        LT
        GT
        LE
        GE
        NE

/** union 中定义各种数据类型，真实生成的代码也是union类型，所以不能有非POD类型的数据 **/
%union {
  ParsedSqlNode *                            sql_node;
  ConditionSqlNode *                         condition;
  Value *                                    value;
  enum CompOp                                comp;
  RelAttrSqlNode *                           rel_attr;
  vector<AttrInfoSqlNode> *                  attr_infos;
  AttrInfoSqlNode *                          attr_info;
  Expression *                               expression;
  vector<unique_ptr<Expression>> *           expression_list;
  vector<Value> *                            value_list;
  vector<ConditionSqlNode> *                 condition_list;
  vector<RelAttrSqlNode> *                   rel_attr_list;
  RelationSqlNode *                          relation;
  vector<RelationSqlNode> *                  relation_list;
  vector<string> *                           key_list;
  JoinSqlNode *                              join_node;
  vector<JoinSqlNode> *                       join_list;
  vector<RelationSqlNode> *                  implicit_relation_list;
  UpdateAssignSqlNode *                      update_value;
  vector<UpdateAssignSqlNode> *              update_value_list;
  OrderBySqlNode *                           order_by;
  vector<OrderBySqlNode> *                   order_by_list;
  vector<SetOperatorSqlNode> *               union_list;
  SetOperatorSqlNode *                       union_item_node;
  char *                                     cstring;
  int                                        number;
  float                                      floats;
}

%destructor { delete $$; } <condition>
%destructor { delete $$; } <value>
%destructor { delete $$; } <rel_attr>
%destructor { delete $$; } <attr_infos>
%destructor { delete $$; } <expression>
%destructor { delete $$; } <expression_list>
%destructor { delete $$; } <value_list>
%destructor { delete $$; } <condition_list>
// %destructor { delete $$; } <rel_attr_list>
%destructor { delete $$; } <relation>
%destructor { delete $$; } <relation_list>
%destructor { delete $$; } <key_list>
%destructor { delete $$; } <join_node>
%destructor { delete $$; } <join_list>
%destructor { delete $$; } <implicit_relation_list>
%destructor { delete $$; } <update_value_list>
%destructor { delete $$; } <order_by>
%destructor { delete $$; } <order_by_list>
%destructor { delete $$; } <union_list>
%destructor { delete $$; } <union_item_node>

%token <number> NUMBER
%token <floats> FLOAT
%token <cstring> ID
%token <cstring> SSS
//非终结符

/** type 定义了各种解析后的结果输出的是什么类型。类型对应了 union 中的定义的成员变量名称 **/
%type <number>              type
%type <condition>           condition
%type <value>               value
%type <number>              number
%type <number>              nullability
%type <relation>            relation
%type <comp>                comp_op
%type <rel_attr>            rel_attr
%type <attr_infos>          attr_def_list
%type <attr_info>           attr_def
%type <value_list>          value_list
%type <condition_list>      where
%type <condition_list>      having
%type <condition_list>      condition_list
%type <cstring>             storage_format
%type <key_list>            primary_key
%type <key_list>            attr_list
%type <relation_list>       rel_list
%type <join_node>           join_clause
%type <join_list>           join_list
%type <implicit_relation_list> implicit_relation_list
%type <update_value_list>   set_clause_list
%type <expression_list>     join_condition_list
%type <expression>          expression
%type <expression>          aliased_expression
%type <expression>          aggregate_expression
%type <expression>          function_expression
%type <expression>          predicate_expression
%type <expression_list>     expression_list
%type <expression_list>     aggregate_arg_list
%type <expression_list>     aggregate_arg_list_opt
%type <expression_list>     group_by
%type <expression_list>     in_value_list
%type <order_by_list>       order_by
%type <order_by_list>       order_by_list
%type <order_by>            order_item
%type <number>              order_direction
%type <cstring>             alias_name
%type <cstring>             fields_terminated_by
%type <cstring>             enclosed_by
%type <number>              opt_unique
%type <sql_node>            calc_stmt
%type <sql_node>            select_stmt
%type <sql_node>            regular_select
%type <union_list>          union_list
%type <union_item_node>     union_item
%type <number>              opt_all
%type <sql_node>            insert_stmt
%type <sql_node>            update_stmt
%type <sql_node>            delete_stmt
%type <sql_node>            create_table_stmt
%type <sql_node>            drop_table_stmt
%type <sql_node>            analyze_table_stmt
%type <sql_node>            show_tables_stmt
%type <sql_node>            desc_table_stmt
%type <sql_node>            create_index_stmt
%type <sql_node>            drop_index_stmt
%type <sql_node>            sync_stmt
%type <sql_node>            begin_stmt
%type <sql_node>            commit_stmt
%type <sql_node>            rollback_stmt
%type <sql_node>            load_data_stmt
%type <sql_node>            explain_stmt
%type <sql_node>            set_variable_stmt
%type <sql_node>            help_stmt
%type <sql_node>            exit_stmt
%type <sql_node>            command_wrapper
// commands should be a list but I use a single command instead
%type <sql_node>            commands

%left '+' '-'
%left '*' '/'
%right UMINUS
%nonassoc '<' '>' '=' LE GE NE  // 比较运算符优先级最低
%%

commands: command_wrapper opt_semicolon  //commands or sqls. parser starts here.
  {
    unique_ptr<ParsedSqlNode> sql_node = unique_ptr<ParsedSqlNode>($1);
    sql_result->add_sql_node(std::move(sql_node));
  }
  ;

command_wrapper:
    calc_stmt
  | select_stmt
  | insert_stmt
  | update_stmt
  | delete_stmt
  | create_table_stmt
  | drop_table_stmt
  | analyze_table_stmt
  | show_tables_stmt
  | desc_table_stmt
  | create_index_stmt
  | drop_index_stmt
  | sync_stmt
  | begin_stmt
  | commit_stmt
  | rollback_stmt
  | load_data_stmt
  | explain_stmt
  | set_variable_stmt
  | help_stmt
  | exit_stmt
    ;

exit_stmt:      
    EXIT {
      (void)yynerrs;  // 这么写为了消除yynerrs未使用的告警。如果你有更好的方法欢迎提PR
      $$ = new ParsedSqlNode(SCF_EXIT);
    };

help_stmt:
    HELP {
      $$ = new ParsedSqlNode(SCF_HELP);
    };

sync_stmt:
    SYNC {
      $$ = new ParsedSqlNode(SCF_SYNC);
    }
    ;

begin_stmt:
    TRX_BEGIN  {
      $$ = new ParsedSqlNode(SCF_BEGIN);
    }
    ;

commit_stmt:
    TRX_COMMIT {
      $$ = new ParsedSqlNode(SCF_COMMIT);
    }
    ;

rollback_stmt:
    TRX_ROLLBACK  {
      $$ = new ParsedSqlNode(SCF_ROLLBACK);
    }
    ;

drop_table_stmt:    /*drop table 语句的语法解析树*/
    DROP TABLE ID {
      $$ = new ParsedSqlNode(SCF_DROP_TABLE);
      $$->drop_table.relation_name = $3;
    };

analyze_table_stmt:  /* analyze table 语法的语法解析树*/
    ANALYZE TABLE ID {
      $$ = new ParsedSqlNode(SCF_ANALYZE_TABLE);
      $$->analyze_table.relation_name = $3;
    }
    ;

show_tables_stmt:
    SHOW TABLES {
      $$ = new ParsedSqlNode(SCF_SHOW_TABLES);
    }
    ;

desc_table_stmt:
    DESC ID  {
      $$ = new ParsedSqlNode(SCF_DESC_TABLE);
      $$->desc_table.relation_name = $2;
    }
    ;

create_index_stmt:    /*create index 语句的语法解析树*/
    CREATE opt_unique INDEX ID ON ID LBRACE attr_list RBRACE
    {
      $$ = new ParsedSqlNode(SCF_CREATE_INDEX);
      CreateIndexSqlNode &create_index = $$->create_index;
      create_index.is_unique = ($2 != 0);
      create_index.index_name = $4;
      create_index.relation_name = $6;
      if ($8 != nullptr) {
        create_index.attribute_names.swap(*$8);
        delete $8;
      }
    }
    ;

drop_index_stmt:      /*drop index 语句的语法解析树*/
    DROP INDEX ID ON ID
    {
      $$ = new ParsedSqlNode(SCF_DROP_INDEX);
      $$->drop_index.index_name = $3;
      $$->drop_index.relation_name = $5;
    }
    ;
create_table_stmt:    /*create table 语句的语法解析树*/
    CREATE TABLE ID LBRACE attr_def_list primary_key RBRACE storage_format
    {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      CreateTableSqlNode &create_table = $$->create_table;
      create_table.relation_name = $3;
      //free($3);

      create_table.attr_infos.swap(*$5);
      delete $5;

      if ($6 != nullptr) {
        create_table.primary_keys.swap(*$6);
        delete $6;
      }
      if ($8 != nullptr) {
        create_table.storage_format = $8;
      }
    }
    ;
    
attr_def_list:
    attr_def
    {
      $$ = new vector<AttrInfoSqlNode>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | attr_def_list COMMA attr_def
    {
      $$ = $1;
      $$->emplace_back(*$3);
      delete $3;
    }
    ;
    
attr_def:
    ID type LBRACE number RBRACE nullability
    {
      $$ = new AttrInfoSqlNode;
      $$->type = (AttrType)$2;
      $$->name = $1;
      $$->length = $4;
      $$->nullable = ($6 != 0);
    }
    | ID type nullability
    {
      $$ = new AttrInfoSqlNode;
      $$->type = (AttrType)$2;
      $$->name = $1;
      $$->length = 4;
      $$->nullable = ($3 != 0);
    }
    ;
number:
    NUMBER {$$ = $1;}
    ;
type:
    INT_T      { $$ = static_cast<int>(AttrType::INTS); }
    | STRING_T {
      if (g_text_type_pending) {
        $$ = static_cast<int>(AttrType::TEXTS);
        g_text_type_pending = false;
      } else {
        $$ = static_cast<int>(AttrType::CHARS);
      }
    }
    | FLOAT_T  { $$ = static_cast<int>(AttrType::FLOATS); }
    | VECTOR_T { $$ = static_cast<int>(AttrType::VECTORS); }
    | DATE_T   { $$ = static_cast<int>(AttrType::DATES); }
    ;
nullability:
    /* empty */
    {
      $$ = 0;
    }
    | NULL_T
    {
      $$ = 1;
    }
    | NOT_T NULL_T
    {
      $$ = 0;
    }
    ;
primary_key:
    /* empty */
    {
      $$ = nullptr;
    }
    | COMMA PRIMARY KEY LBRACE attr_list RBRACE
    {
      $$ = $5;
    }
    ;

attr_list:
    ID {
      $$ = new vector<string>();
      $$->push_back($1);
    }
    | ID COMMA attr_list {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<string>;
      }

      $$->insert($$->begin(), $1);
    }
    ;

insert_stmt:        /*insert   语句的语法解析树*/
    INSERT INTO ID VALUES LBRACE value_list RBRACE 
    {
      $$ = new ParsedSqlNode(SCF_INSERT);
      $$->insertion.relation_name = $3;
      $$->insertion.values.swap(*$6);
      delete $6;
    }
    ;

set_clause_list:
    ID EQ expression
    {
      $$ = new vector<UpdateAssignSqlNode>;
      UpdateAssignSqlNode assign;
      if ($1 != nullptr) {
        assign.attribute_name = $1;
      }
      assign.expression.reset($3);
      $$->emplace_back(std::move(assign));
    }
    | set_clause_list COMMA ID EQ expression
    {
      $$ = $1;
      UpdateAssignSqlNode assign;
      if ($3 != nullptr) {
        assign.attribute_name = $3;
      }
      assign.expression.reset($5);
      $$->emplace_back(std::move(assign));
    }
    ;

value_list:
    value
    {
      $$ = new vector<Value>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | value_list COMMA value { 
      $$ = $1;
      $$->emplace_back(*$3);
      delete $3;
    }
    ;
value:
    NUMBER {
      $$ = new Value((int)$1);
      @$ = @1;
    }
    | '-' NUMBER {
      $$ = new Value((int)-$2);
      @$ = @1;
    }
    | FLOAT {
      $$ = new Value((float)$1);
      @$ = @1;
    }
    | '-' FLOAT {
      $$ = new Value((float)-$2);
      @$ = @1;
    }
    | SSS {
      char *tmp = common::substr($1,1,strlen($1)-2);
      $$ = new Value(tmp);
      free(tmp);
    }
    | NULL_T {
      $$ = new Value;
      $$->set_null();
    }
    ;
storage_format:
    /* empty */
    {
      $$ = nullptr;
    }
    | STORAGE FORMAT EQ ID
    {
      $$ = $4;
    }
    ;
    
delete_stmt:    /*  delete 语句的语法解析树*/
    DELETE FROM ID where 
    {
      $$ = new ParsedSqlNode(SCF_DELETE);
      $$->deletion.relation_name = $3;
      if ($4 != nullptr) {
        $$->deletion.conditions.swap(*$4);
        delete $4;
      }
    }
    ;
update_stmt:      /*  update 语句的语法解析树*/
    UPDATE ID SET set_clause_list where 
    {
      $$ = new ParsedSqlNode(SCF_UPDATE);
      $$->update.relation_name = $2;
      if ($4 != nullptr) {
        $$->update.assignments.swap(*$4);
        delete $4;
      }
      if ($5 != nullptr) {
        $$->update.conditions.swap(*$5);
        delete $5;
      }
    }
    ;
select_stmt:        /*  select 语句的语法解析树*/
    SELECT expression_list
    {
      $$ = new ParsedSqlNode(SCF_CALC);
      if ($2 != nullptr) {
        $$->calc.expressions.swap(*$2);
        delete $2;
      }
    }
    | regular_select
    {
      $$ = $1;
    }
    | regular_select union_list
    {
      $$ = new ParsedSqlNode(SCF_SET_SELECT);
      $$->set_query.first = std::make_unique<SelectSqlNode>(std::move($1->selection));
      delete $1;
      $$->set_query.unions.swap(*$2);
      delete $2;
    }
    ;

regular_select:
    SELECT expression_list FROM rel_list join_list where group_by having order_by
    {
      $$ = new ParsedSqlNode(SCF_SELECT);
      if ($2 != nullptr) {
        $$->selection.expressions.swap(*$2);
        delete $2;
      }

      if ($4 != nullptr) {
        $$->selection.relations.swap(*$4);
        delete $4;
      }

      // 处理混合语法中的隐式连接表（FROM t1 INNER JOIN t2 ON ..., t3）
      // 这些表是在 join_list 规则中通过 COMMA rel_list 保存的
      // 注意：必须在 join_list 规则执行后才能读取这些表
      if (g_implicit_relations_from_join != nullptr) {
        for (const RelationSqlNode &rel : *g_implicit_relations_from_join) {
          $$->selection.relations.push_back(rel);
        }
        delete g_implicit_relations_from_join;
        g_implicit_relations_from_join = nullptr;
      }

      if ($5 != nullptr) {
        $$->selection.joins.swap(*$5);
        delete $5;
      }

      if ($6 != nullptr) {
        $$->selection.conditions.swap(*$6);
        delete $6;
      }

      if ($7 != nullptr) {
        $$->selection.group_by.swap(*$7);
        delete $7;
      }

      if ($8 != nullptr) {
        $$->selection.having_conditions.swap(*$8);
        delete $8;
      }

      if ($9 != nullptr) {
        $$->selection.order_bys.swap(*$9);
        delete $9;
      }
    }
    ;

union_list:
    union_item
    {
      $$ = new vector<SetOperatorSqlNode>;
      $$->emplace_back(std::move(*$1));
      delete $1;
    }
    | union_list union_item
    {
      $$ = $1;
      $$->emplace_back(std::move(*$2));
      delete $2;
    }
    ;

union_item:
    UNION opt_all regular_select
    {
      $$ = new SetOperatorSqlNode;
      $$->union_all = ($2 != 0);
      $$->select = std::make_unique<SelectSqlNode>(std::move($3->selection));
      delete $3;
    }
    ;

opt_all:
    /* empty */
    {
      $$ = 0;
    }
    | ALL
    {
      $$ = 1;
    }
    ;
calc_stmt:
    CALC expression_list
    {
      $$ = new ParsedSqlNode(SCF_CALC);
      $$->calc.expressions.swap(*$2);
      delete $2;
    }
    ;

expression_list:
    aliased_expression
    {
      $$ = new vector<unique_ptr<Expression>>;
      $$->emplace_back($1);
    }
    | aliased_expression COMMA expression_list
    {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<unique_ptr<Expression>>;
      }
      $$->emplace($$->begin(), $1);
    }
    ;

in_value_list:
    expression
    {
      $$ = new vector<unique_ptr<Expression>>;
      $$->emplace_back($1);
    }
    | expression COMMA in_value_list
    {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<unique_ptr<Expression>>;
      }
      $$->emplace($$->begin(), $1);
    }
    ;

aliased_expression:
    expression alias_name
    {
      if ($2 != nullptr) {
        $1->set_name($2);
        free($2);
      }
      $$ = $1;
    }
    ;

alias_name:
    /* empty */
    {
      $$ = nullptr;
    }
    | ID
    {
      if ($1 != nullptr) {
        $$ = strdup($1);
      } else {
        $$ = nullptr;
      }
    }
    | AS ID
    {
      if ($2 != nullptr) {
        $$ = strdup($2);
      } else {
        $$ = nullptr;
      }
    }
    ;
expression:
    expression '+' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::ADD, $1, $3, sql_string, &@$);
    }
    | expression '-' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::SUB, $1, $3, sql_string, &@$);
    }
    | expression '*' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::MUL, $1, $3, sql_string, &@$);
    }
    | expression '/' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::DIV, $1, $3, sql_string, &@$);
    }
    | LBRACE expression RBRACE {
      $$ = $2;
      $$->set_name(token_name(sql_string, &@$));
    }
    | '-' expression %prec UMINUS {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::NEGATIVE, $2, nullptr, sql_string, &@$);
    }
    | '*' {
      $$ = new StarExpr();
    }
    | value {
      $$ = new ValueExpr(*$1);
      $$->set_name(token_name(sql_string, &@$));
      delete $1;
    }
    | rel_attr {
      RelAttrSqlNode *node = $1;
      $$ = new UnboundFieldExpr(node->relation_name, node->attribute_name);
      $$->set_name(token_name(sql_string, &@$));
      delete $1;
    }
    | aggregate_expression {
      $$ = $1;
    }
    | function_expression {
      $$ = $1;
    }
    | expression IS_T NULL_T {
      $$ = new NullTestExpr($1, false);
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression IS_T NOT_T NULL_T {
      $$ = new NullTestExpr($1, true);
      $$->set_name(token_name(sql_string, &@$));
    }
    | LBRACE select_stmt RBRACE {
      if ($2 == nullptr || $2->flag != SCF_SELECT) {
        yyerror(&@2, sql_string, sql_result, scanner, "subquery expression must be a SELECT statement");
        delete $2;
        YYERROR;
      }
      auto subquery_sql  = std::make_unique<SelectSqlNode>(std::move($2->selection));
      auto subquery_expr = new UnboundSubqueryExpr(std::move(subquery_sql), UnboundSubqueryExpr::SubqueryType::SCALAR);
      subquery_expr->set_name(token_name(sql_string, &@$));
      $$ = subquery_expr;
      delete $2;
    }
    ;

aggregate_expression:
    ID LBRACE aggregate_arg_list_opt RBRACE {
      $$ = create_aggregate_expression($1, $3, sql_string, &@$);
    }
    ;

aggregate_arg_list_opt:
    /* empty */
    {
      $$ = new vector<unique_ptr<Expression>>();
    }
    | aggregate_arg_list
    {
      $$ = $1;
    }
    ;

aggregate_arg_list:
    expression
    {
      $$ = new vector<unique_ptr<Expression>>();
      $$->emplace_back($1);
    }
    | aggregate_arg_list COMMA expression
    {
      $$ = $1;
      $$->emplace_back($3);
    }
    ;

function_expression:
    LENGTH_F LBRACE expression RBRACE {
      FunctionExpr *expr = new FunctionExpr(FunctionExpr::Type::LENGTH, $3);
      expr->set_name(token_name(sql_string, &@$));
      $$ = expr;
    }
    | ROUND_F LBRACE expression RBRACE {
      FunctionExpr *expr = new FunctionExpr(FunctionExpr::Type::ROUND, $3);
      expr->set_name(token_name(sql_string, &@$));
      $$ = expr;
    }
    | ROUND_F LBRACE expression COMMA expression RBRACE {
      FunctionExpr *expr = new FunctionExpr(FunctionExpr::Type::ROUND, $3, $5);
      expr->set_name(token_name(sql_string, &@$));
      $$ = expr;
    }
    | DATE_FORMAT_F LBRACE expression COMMA expression RBRACE {
      FunctionExpr *expr = new FunctionExpr(FunctionExpr::Type::DATE_FORMAT, $3, $5);
      expr->set_name(token_name(sql_string, &@$));
      $$ = expr;
    }
    ;

rel_attr:
    ID {
      $$ = new RelAttrSqlNode;
      $$->attribute_name = $1;
    }
    | ID DOT ID {
      $$ = new RelAttrSqlNode;
      $$->relation_name  = $1;
      $$->attribute_name = $3;
    }
    | ID DOT '*' {
      $$ = new RelAttrSqlNode;
      $$->relation_name  = $1;
      $$->attribute_name = "*";
    }
    ;

relation:
    ID alias_name {
      RelationSqlNode *node = new RelationSqlNode;
      node->relation_name = $1;
      if ($2 != nullptr) {
        node->alias = $2;
        free($2);
      }
      $$ = node;
    }
    ;
rel_list:
    relation {
      $$ = new vector<RelationSqlNode>();
      $$->push_back(*$1);
      delete $1;
    }
    | relation COMMA rel_list {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<RelationSqlNode>;
      }

      $$->insert($$->begin(), *$1);
      delete $1;
    }
    ;

join_list:
    /* empty */
    {
      $$ = nullptr;
    }
    | join_clause {
      $$ = new vector<JoinSqlNode>();
      $$->push_back(std::move(*$1));
      delete $1;
    }
    | join_clause join_list {
      if ($2 != nullptr) {
        $$ = $2;
      } else {
        $$ = new vector<JoinSqlNode>();
      }
      $$->push_back(std::move(*$1));
      delete $1;
    }
    | COMMA rel_list {
      // 支持混合语法：FROM t1 INNER JOIN t2 ON ..., t3
      // 将 rel_list 中的表保存到全局变量中，以便在 select_stmt 规则中使用
      if ($2 != nullptr) {
        if (g_implicit_relations_from_join == nullptr) {
          g_implicit_relations_from_join = new vector<RelationSqlNode>();
        }
        for (const RelationSqlNode &rel : *$2) {
          g_implicit_relations_from_join->push_back(rel);
        }
        delete $2;
      }
      $$ = nullptr;  // 返回 nullptr，表示没有 JOIN
    }
    | COMMA rel_list join_list {
      // 支持混合语法：FROM t1 INNER JOIN t2 ON ..., t3, t4 INNER JOIN t5 ON ...
      // 将 rel_list 中的表保存到全局变量中，以便在 select_stmt 规则中使用
      if ($2 != nullptr) {
        if (g_implicit_relations_from_join == nullptr) {
          g_implicit_relations_from_join = new vector<RelationSqlNode>();
        }
        for (const RelationSqlNode &rel : *$2) {
          g_implicit_relations_from_join->push_back(rel);
        }
        delete $2;
      }
      $$ = $3;  // 返回后续的 join_list
    }
    ;

join_clause:
    INNER JOIN relation ON join_condition_list {
      $$ = new JoinSqlNode();
      $$->table_name = $3->relation_name;
      $$->alias = $3->alias;
      delete $3;
      if ($5 != nullptr) {
        $$->on_conditions.swap(*$5);
        delete $5;
      }
    }
    ;

join_condition_list:
    predicate_expression {
      $$ = new vector<unique_ptr<Expression>>();
      $$->emplace_back($1);
    }
    | predicate_expression AND join_condition_list {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<unique_ptr<Expression>>();
      }
      $$->emplace($$->begin(), $1);
    }
    ;

predicate_expression:
    expression comp_op expression {
      $$ = new ComparisonExpr($2, unique_ptr<Expression>($1), unique_ptr<Expression>($3));
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression IS_T NULL_T {
      $$ = new NullTestExpr($1, false);
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression IS_T NOT_T NULL_T {
      $$ = new NullTestExpr($1, true);
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression IN_T LBRACE in_value_list RBRACE {
      vector<unique_ptr<Expression>> rhs_values;
      if ($4 != nullptr) {
        rhs_values.swap(*$4);
        delete $4;
      }
      $$ = new InExpr(unique_ptr<Expression>($1), std::move(rhs_values), nullptr, InExpr::Mode::IN);
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression NOT_T IN_T LBRACE in_value_list RBRACE {
      vector<unique_ptr<Expression>> rhs_values;
      if ($5 != nullptr) {
        rhs_values.swap(*$5);
        delete $5;
      }
      $$ = new InExpr(unique_ptr<Expression>($1), std::move(rhs_values), nullptr, InExpr::Mode::NOT_IN);
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression IN_T LBRACE select_stmt RBRACE {
      if ($4 == nullptr || $4->flag != SCF_SELECT) {
        yyerror(&@4, sql_string, sql_result, scanner, "subquery in IN clause must be SELECT statement");
        delete $4;
        YYERROR;
      }
      auto subquery_sql = std::make_unique<SelectSqlNode>(std::move($4->selection));
      auto unbound_subquery =
          new UnboundSubqueryExpr(std::move(subquery_sql), UnboundSubqueryExpr::SubqueryType::LIST);
      delete $4;
      $$ = new InExpr(unique_ptr<Expression>($1),
                      vector<unique_ptr<Expression>>(),
                      unique_ptr<Expression>(unbound_subquery),
                      InExpr::Mode::IN);
      $$->set_name(token_name(sql_string, &@$));
    }
    | expression NOT_T IN_T LBRACE select_stmt RBRACE {
      if ($5 == nullptr || $5->flag != SCF_SELECT) {
        yyerror(&@5, sql_string, sql_result, scanner, "subquery in NOT IN clause must be SELECT statement");
        delete $5;
        YYERROR;
      }
      auto subquery_sql = std::make_unique<SelectSqlNode>(std::move($5->selection));
      auto unbound_subquery =
          new UnboundSubqueryExpr(std::move(subquery_sql), UnboundSubqueryExpr::SubqueryType::LIST);
      delete $5;
      $$ = new InExpr(unique_ptr<Expression>($1),
                      vector<unique_ptr<Expression>>(),
                      unique_ptr<Expression>(unbound_subquery),
                      InExpr::Mode::NOT_IN);
      $$->set_name(token_name(sql_string, &@$));
    }
    ;

where:
    /* empty */
    {
      $$ = nullptr;
    }
    | WHERE condition_list {
      $$ = $2;  
    }
    ;

having:
    /* empty */
    {
      $$ = nullptr;
    }
    | HAVING condition_list {
      $$ = $2;
    }
    ;
order_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | ORDER BY order_by_list {
      $$ = $3;
    }
    ;

order_by_list:
    order_item
    {
      $$ = new vector<OrderBySqlNode>;
      $$->push_back(std::move(*$1));
      delete $1;
    }
    | order_by_list COMMA order_item
    {
      $$ = $1;
      $$->push_back(std::move(*$3));
      delete $3;
    }
    ;

order_item:
    expression order_direction
    {
      OrderBySqlNode *node = new OrderBySqlNode;
      node->expression.reset($1);
      node->asc = ($2 != 0);
      $$ = node;
    }
    ;

order_direction:
    /* empty */
    {
      $$ = 1;
    }
    | ASC
    {
      $$ = 1;
    }
    | DESC
    {
      $$ = 0;
    }
    ;
condition_list:
    /* empty */
    {
      $$ = nullptr;
    }
    | condition {
      $$ = new vector<ConditionSqlNode>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | condition AND condition_list {
      $$ = $3;
      $$->emplace_back(*$1);
      delete $1;
    }
    ;
condition:
    expression comp_op expression
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr = 0;
      $$->right_is_attr = 0;
      $$->comp = $2;
      // 使用ComparisonExpr来表示表达式比较
      $$->expression = new ComparisonExpr($2, unique_ptr<Expression>($1), unique_ptr<Expression>($3));
    }
    | expression IS_T NULL_T
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 0;
      $$->right_is_attr = 0;
      $$->comp          = NO_OP;
      $$->expression    = new NullTestExpr(unique_ptr<Expression>($1), false);
      $$->expression->set_name(token_name(sql_string, &@$));
    }
    | expression IS_T NOT_T NULL_T
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 0;
      $$->right_is_attr = 0;
      $$->comp          = NO_OP;
      $$->expression    = new NullTestExpr(unique_ptr<Expression>($1), true);
      $$->expression->set_name(token_name(sql_string, &@$));
    }
    | expression IN_T LBRACE in_value_list RBRACE
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 0;
      $$->right_is_attr = 0;
      $$->comp          = NO_OP;
      vector<unique_ptr<Expression>> rhs_values;
      if ($4 != nullptr) {
        rhs_values.swap(*$4);
        delete $4;
      }
      $$->expression =
          new InExpr(unique_ptr<Expression>($1), std::move(rhs_values), nullptr, InExpr::Mode::IN);
    }
    | expression NOT_T IN_T LBRACE in_value_list RBRACE
    {
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 0;
      $$->right_is_attr = 0;
      $$->comp          = NO_OP;
      vector<unique_ptr<Expression>> rhs_values;
      if ($5 != nullptr) {
        rhs_values.swap(*$5);
        delete $5;
      }
      $$->expression =
          new InExpr(unique_ptr<Expression>($1), std::move(rhs_values), nullptr, InExpr::Mode::NOT_IN);
    }
    | expression IN_T LBRACE select_stmt RBRACE
    {
      if ($4 == nullptr || $4->flag != SCF_SELECT) {
        yyerror(&@4, sql_string, sql_result, scanner, "subquery in IN clause must be SELECT statement");
        delete $4;
        YYERROR;
      }
      auto subquery_sql = std::make_unique<SelectSqlNode>(std::move($4->selection));
      auto unbound_subquery =
          new UnboundSubqueryExpr(std::move(subquery_sql), UnboundSubqueryExpr::SubqueryType::LIST);
      delete $4;
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 0;
      $$->right_is_attr = 0;
      $$->comp          = NO_OP;
      $$->expression    = new InExpr(unique_ptr<Expression>($1),
             vector<unique_ptr<Expression>>(),
             unique_ptr<Expression>(unbound_subquery),
             InExpr::Mode::IN);
    }
    | expression NOT_T IN_T LBRACE select_stmt RBRACE
    {
      if ($5 == nullptr || $5->flag != SCF_SELECT) {
        yyerror(&@5, sql_string, sql_result, scanner, "subquery in NOT IN clause must be SELECT statement");
        delete $5;
        YYERROR;
      }
      auto subquery_sql = std::make_unique<SelectSqlNode>(std::move($5->selection));
      auto unbound_subquery =
          new UnboundSubqueryExpr(std::move(subquery_sql), UnboundSubqueryExpr::SubqueryType::LIST);
      delete $5;
      $$ = new ConditionSqlNode;
      $$->left_is_attr  = 0;
      $$->right_is_attr = 0;
      $$->comp          = NO_OP;
      $$->expression    = new InExpr(unique_ptr<Expression>($1),
             vector<unique_ptr<Expression>>(),
             unique_ptr<Expression>(unbound_subquery),
             InExpr::Mode::NOT_IN);
    }
    ;

comp_op:
      EQ { $$ = EQUAL_TO; }
    | LT { $$ = LESS_THAN; }
    | GT { $$ = GREAT_THAN; }
    | LE { $$ = LESS_EQUAL; }
    | GE { $$ = GREAT_EQUAL; }
    | NE { $$ = NOT_EQUAL; }
    ;

// your code here
group_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | GROUP BY expression_list
    {
      // group by 的表达式范围与select查询值的表达式范围是不同的，比如group by不支持 *
      // 但是这里没有处理。
      $$ = $3;
    }
    ;
load_data_stmt:
    LOAD DATA INFILE SSS INTO TABLE ID fields_terminated_by enclosed_by
    {
      char *tmp_file_name = common::substr($4, 1, strlen($4) - 2);
      
      $$ = new ParsedSqlNode(SCF_LOAD_DATA);
      $$->load_data.relation_name = $7;
      $$->load_data.file_name = tmp_file_name;
      if ($8 != nullptr) {
        char *tmp = common::substr($8,1,strlen($8)-2);
        $$->load_data.terminated = $8;
        free(tmp);
      }
      if ($9 != nullptr) {
        char *tmp = common::substr($9,1,strlen($9)-2);
        $$->load_data.enclosed = $9;
        free(tmp);
      }
      free(tmp_file_name);
    }
    ;

fields_terminated_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | FIELDS TERMINATED BY SSS
    {
      $$ = $4;
    };

enclosed_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | ENCLOSED BY SSS
    {
      $$ = $3;
    };

explain_stmt:
    EXPLAIN command_wrapper
    {
      $$ = new ParsedSqlNode(SCF_EXPLAIN);
      $$->explain.sql_node = unique_ptr<ParsedSqlNode>($2);
    }
    ;

set_variable_stmt:
    SET ID EQ value
    {
      $$ = new ParsedSqlNode(SCF_SET_VARIABLE);
      $$->set_variable.name  = $2;
      $$->set_variable.value = *$4;
      delete $4;
    }
    ;

opt_semicolon: /*empty*/
    | SEMICOLON
    ;

opt_unique:
    /* empty */
    {
      $$ = 0;
    }
    | UNIQUE
    {
      $$ = 1;
    }
    ;
%%
//_____________________________________________________________________
extern void scan_string(const char *str, yyscan_t scanner);

int sql_parse(const char *s, ParsedSqlResult *sql_result) {
  yyscan_t scanner;
  std::vector<char *> allocated_strings;
  yylex_init_extra(static_cast<void*>(&allocated_strings),&scanner);
  scan_string(s, scanner);
  int result = yyparse(s, sql_result, scanner);

  for (char *ptr : allocated_strings) {
    free(ptr);
  }
  allocated_strings.clear();

  yylex_destroy(scanner);
  return result;
}
