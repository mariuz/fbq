--! args: -charset utf-8
select 'é' from rdb$database;
select mon$character_set_id from mon$attachments where mon$attachment_id = current_connection;
