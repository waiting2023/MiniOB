#!/bin/bash

# 表达式功能测试脚本
# 直接通过命令行测试 primary-expression.test 中的所有测试用例

cd /media/New/60/miniob/build_debug

echo "=== 开始测试表达式功能 ==="
echo ""

cat << 'EOF' | ./bin/observer -f ../etc/observer.ini -P cli 2>&1
-- 初始化
create table exp_table(id int, col1 int, col2 int, col3 float, col4 float);
insert into exp_table VALUES (1, 1, 1, 1.0, 1.5);
insert into exp_table VALUES (2, 2, -2, 5.5, 1.0);
insert into exp_table VALUES (3, 3, 4, 5.0, 4.0);

-- 测试1: 基础 WHERE 条件中的表达式
select * from exp_table where 1 = 5/4;
select * from exp_table where col1-2 > 0;
select * from exp_table where 2+col2 < 1;
select * from exp_table where col1*col2 < 0;

-- 测试2: 混合类型的表达式比较
select * from exp_table where 5/4 = 1;
select * from exp_table where 0 < col1-2;
select * from exp_table where 1.0 > 2+col2;
select * from exp_table where -0 < col1-col2;
select * from exp_table where 0 < -2+col1;

-- 测试3: 复杂表达式
select * from exp_table where 1+1 = 2*1.0;
select * from exp_table where 5/4*8 < 4+col2*col3/2;
select * from exp_table where 5/4*8 < (4+col2)*col3/2;

-- 测试4: SELECT 字段中的表达式
select id,-(col2*(-1)+1)+(col4+2)*(col1+col3*2),(4+col2)*col3/2 from exp_table where -(col2*(-1)+1)+(col4+2)*(col1+col3*2) > (4+col2)*col3/2;
select id,col1,col2,col3,col4,6-(col2*(1+col1))+(col4+2)/(1+col1*4+col3*2) from exp_table where 6-(col2*(1+col1))+(col4+2)/(1+col1*4+col3*2) > 5;
select id,col1,col2,col3,col4,3*col1/(col2+2) from exp_table where 3*col1/(col2+2) > 1;

-- 测试5: 除以零的情况
select id,3*col1/(col2+2) from exp_table where 3*col1/(col2+2)+1/0 > 1;
select * from exp_table where 1/0 = 1/0;

-- 测试6: 多表表达式
create table exp_table2(id int, col1 int);
insert into exp_table2 VALUES (1, 1);
insert into exp_table2 VALUES (2, 3);
select exp_table.id,3*exp_table2.col1/(exp_table.col2+2) from exp_table,exp_table2 where 3*exp_table2.col1/(exp_table.col2+2)>1;

-- 清理
drop table exp_table2;
drop table exp_table;
exit
EOF

echo ""
echo "=== 测试完成 ==="

