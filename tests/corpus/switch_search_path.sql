--! args: -se system,public
create schema s2;
create table s2.t (id integer);
create table t (id integer);
insert into t values (1);
insert into s2.t values (2);
commit;
select * from t;
select rdb$get_context('SYSTEM', 'SEARCH_PATH') from rdb$database;
select rdb$relation_name from relations where rdb$relation_id = 1;
set search_path to s2, public;
select * from t;
select current_schema from rdb$database;
