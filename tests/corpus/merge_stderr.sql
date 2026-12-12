--! args: -m
create table ms (id integer);
select * from nosuch1;
insert into ms values (1);
select * from ms;
select 1/0 from rdb$database;
select id, 1 / (id - 1) from ms;
set plan on;
select * from ms;
set list maybe;
connect 'localhost:/nosuch/dir/x.fdb';
select 1 from rdb$database;
