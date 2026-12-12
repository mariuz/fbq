-- NULL in every type, grid and list
create table tnull (
  s smallint, i integer, b bigint, h int128, n numeric(9,2), f float, d double precision,
  d16 decfloat(16), d34 decfloat(34), c char(4), v varchar(4), dt date, tm time, ts timestamp,
  ttz time with time zone, tstz timestamp with time zone, bo boolean, bl blob sub_type text,
  bb blob sub_type binary, oc binary(2));
insert into tnull default values;
commit;
select * from tnull;
select s, i, b from tnull;
select c, v, bo from tnull;
select dt, tm, ts from tnull;
select bl, bb from tnull;
select null from rdb$database;
select null as n, cast(null as integer) as i, cast(null as varchar(3)) v, cast(null as char(1)) c from rdb$database;
select coalesce(null, 1), nullif(1, 1), iif(1 = 1, null, 'x') from rdb$database;
select count(s), sum(i), max(v) from tnull;
set list on;
select * from tnull;
select null from rdb$database;
