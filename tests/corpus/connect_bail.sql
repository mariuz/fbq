--! nodb: yes
--! args: -b
select 1 from rdb$database;
connect '@DB@';
select 'not reached' from rdb$database;
