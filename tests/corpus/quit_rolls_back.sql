create table xq (id integer);
insert into xq values (1);
commit;
insert into xq values (2);
select * from xq;
quit;
select 'not reached' from rdb$database;
