-- no -ch at all: the connection character set is NONE
create table cu (id integer, name varchar(10) character set utf8, c5 char(5) character set utf8);
insert into cu values (1, 'plain', 'abc');
insert into cu values (2, _utf8 'ăîșțâ', _utf8 'ĂÎȘȚÂ');
commit;
select * from cu;
select rdb$character_set_name from rdb$database;
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
