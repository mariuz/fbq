--! args: -b
select 1 from rdb$database;
set list maybe;
select 'not reached' from rdb$database;
