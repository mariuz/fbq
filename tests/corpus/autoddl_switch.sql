--! args: -n
create table a1 (id integer);
rollback;
select * from a1;
create table a2 (id integer);
commit;
select * from a2;
create table a2 (id integer);
select 'after the error' from rdb$database;
set;
