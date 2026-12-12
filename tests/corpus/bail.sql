--! args: -b
create table b1 (id integer);
insert into b1 values (1);
select * from b1;
select 1/0 from rdb$database;
insert into b1 values (2);
select * from b1;
