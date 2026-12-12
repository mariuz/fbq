create table sd (s smallint, i integer not null, b bigint, h int128, n numeric(9,2), n18 numeric(18,4), f float, d double precision,
  d16 decfloat(16), d34 decfloat(34), c char(4), v varchar(4) not null, cu char(4) character set utf8, vo varbinary(5), dt date, tm time, ts timestamp,
  ttz time with time zone, tstz timestamp with time zone, bo boolean, bl blob sub_type text, bu blob sub_type text character set utf8,
  bb blob sub_type binary, co varchar(10) character set win1252 collate win_ptbr);
insert into sd (i, v) values (1, 'v');
commit;
set sqlda_display on;
select * from sd;
select i as "Alias I", v vv, i + 1, count(*) over () from sd;
select * from sd where i = ? and v = ? and dt > ? and bl is not distinct from ?;
insert into sd (i, v) values (?, ?);
insert into sd (i, v) values (2, 'w');
update sd set s = 1 where i = ?;
delete from sd where i = 99;
insert into sd (i, v) values (3, 'x') returning i, v;
execute block (p integer = ?) returns (o varchar(5)) as begin o = 'x'; suspend; end;
execute block returns (o varchar(5)) as begin o = 'x'; suspend; end;
create table sd2 (x integer);
commit;
select null, 1, 'abc', current_date - current_date, rdb$db_key from rdb$database;
select rdb$relation_name, rdb$description from rdb$relations where rdb$relation_id = 0;
set list on;
select i, v from sd;
set sqlda_display off;
select i, v from sd;
set sqlda_display;
select i from sd;
