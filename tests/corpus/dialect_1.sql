--! args: -s 1
select 1 from rdb$database;
select cast('2026-12-12 13:14:15.1234' as timestamp) from rdb$database;
select cast('2026-12-12' as date) from rdb$database;
select 5 / 2, 1.5 * 1.5 from rdb$database;
create table d1 (d date, n numeric(15,2));
insert into d1 values ('2026-01-02 03:04:05', 1.5);
select * from d1;
set time on;
select * from d1;
select cast('2026-12-12 13:14:15.1234' as timestamp) from rdb$database;
set list on;
select * from d1;
set time off;
select * from d1;
set sql dialect 3;
select cast('2026-12-12 13:14:15.1234' as timestamp) from rdb$database;
select * from nosuch;
