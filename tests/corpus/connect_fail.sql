--! nodb: yes
--! args: -b
connect '@DB@.nosuch';
select 'not reached' from rdb$database;
