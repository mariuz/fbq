--! nodb: yes
--! args: -u SYSDBA -p masterkey -ch utf8 -s 3
create database '@DB2@' default character set iso8859_1;
select rdb$character_set_name from rdb$database;
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
select current_user from rdb$database;
drop database;
