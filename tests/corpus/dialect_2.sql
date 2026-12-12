--! args: -sqldialect 2
select 1 from rdb$database;
select cast('2026-12-12' as date) from rdb$database;
select * from nosuch;
select 5 / 2 from rdb$database;
