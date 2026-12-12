create table ws (id integer);
set wire_stats on;
insert into ws values (1);
select * from ws;
commit;
