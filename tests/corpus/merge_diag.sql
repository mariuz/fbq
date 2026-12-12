--! args: -m2
create table ms (id integer);
set plan on;
select * from ms;
select * from nosuch1;
insert into ms values (1);
