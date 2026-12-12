--! args: -ch WIN1252
create table cw (id integer, name varchar(10) character set utf8, w char(6) character set win1252);
insert into cw values (1, 'café', 'naïve');
insert into cw values (2, 'éèàüñ', '€uro');
commit;
select * from cw;
select name as "número", octet_length(name) from cw;
set list on;
select * from cw;
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
