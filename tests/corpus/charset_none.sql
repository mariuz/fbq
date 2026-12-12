--! args: -ch NONE
create table cu (id integer, name varchar(10) character set utf8, c5 char(5) character set utf8, n varchar(10) character set none);
insert into cu values (1, 'plain', 'abc', 'none');
insert into cu values (2, _utf8 'ăîșțâ', _utf8 'ĂÎȘȚÂ', 'ascii');
insert into cu values (3, _utf8 '日本語', _utf8 '日本', 'y');
commit;
select * from cu;
select name as "número" from cu;
set list on;
select * from cu;
set sqlda_display on;
select * from cu;
