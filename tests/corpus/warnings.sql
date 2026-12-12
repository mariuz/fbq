--! args: -s 1
-- dialect 1 produces warnings for some statements
create table w1 (d date, n numeric(15,2));
select cast('now' as date) is not null from rdb$database;
select cast(1 as numeric(15,2)) from rdb$database;
set warnings off;
create table w2 (d date);
set warnings on;
create table w3 (d date);
set wng off;
create table w4 (d date);
