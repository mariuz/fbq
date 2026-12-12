--! nodb: yes
--! args: -q
select 1 from rdb$database;
connect '@DB@';
select 2 from rdb$database;
drop database;
select 3 from rdb$database;
drop database;
