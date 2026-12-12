--! args: -ch utf8
create table su (c char(4), cu char(4) character set utf8, cw varchar(10) character set win1252, bl blob sub_type text, co char(2) character set octets);
set sqlda_display on;
select * from su;
select 'literal', _win1252 'x', cast('y' as varchar(3) character set iso8859_1) from rdb$database;
