--! stdin: yes
select 1 from rdb$database;
set echo on;
select 2 from rdb$database;
select * from nosuch;
set list on;
select 3
  from rdb$database;
set echo off;
select 4 from rdb$database;
