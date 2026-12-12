--! args: -bail
--! stdin: yes
create table b1 (id integer);
insert into b1 values (1);
commit;
select * from nosuch;
insert into b1 values (2);
select * from b1;
