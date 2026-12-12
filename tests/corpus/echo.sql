--! args: -e
-- with -e every input line is echoed
select 1 from rdb$database;

select 2
  from rdb$database;
select 3 from rdb$database; select 4 from rdb$database;
/* a comment */
select * from nosuch;
set echo off;
select 5 from rdb$database;
set echo on;
select 6 from rdb$database;
set echo;
select 7 from rdb$database;
set echo;
create table e1 (id integer);
set term ^ ;
execute block returns (n integer) as
begin
  n = 1;
  suspend;
end^
set term ; ^
input 'sub/included2_echo.sql';
select 'end' from rdb$database;
