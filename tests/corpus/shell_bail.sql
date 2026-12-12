--! args: -b
shell echo ok;
shell false;
select 'not reached' from rdb$database;
