--! nodb: yes
--! args: -q
set names utf8;
set;
connect '@DB@';
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
select 'ăî' from rdb$database;
set names win1252;
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
commit;
connect '@DB@';
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
set names;
set;
commit;
connect '@DB@';
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
set names nosuch;
commit;
connect '@DB@';
select 1 from rdb$database;
set names system.utf8;
set;
connect '@DB@';
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
set names a b;
