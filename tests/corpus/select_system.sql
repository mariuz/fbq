-- a larger, realistic result: the system tables are the same for both runs
select rdb$relation_id, rdb$relation_name, rdb$system_flag, rdb$relation_type from rdb$relations where rdb$system_flag = 1 order by 1 rows 50;
select rdb$field_name, rdb$field_type, rdb$field_length, rdb$field_scale, rdb$null_flag from rdb$fields where rdb$field_name starting with 'RDB$' order by 1 rows 30;
select rdb$type_name, rdb$type from rdb$types where rdb$field_name = 'RDB$FIELD_TYPE' order by 2;
select rdb$character_set_name, rdb$character_set_id, rdb$bytes_per_character from rdb$character_sets order by 2 rows 10;
set list on;
select * from rdb$database;
select rdb$relation_name, rdb$field_position, rdb$field_name from rdb$relation_fields where rdb$relation_name = 'RDB$DATABASE' order by 2;
