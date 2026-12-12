-- column names: longer than the value, quoted, duplicated, missing
select 1 as a, 1 as a_much_longer_alias_than_the_value, 'x' as s, 'x' as a_long_string_alias, true as b, true as a_long_boolean from rdb$database;
select 1, 2, 'x', 1 + 1, max(1), count(*), cast(1 as bigint), current_user from rdb$database;
select 1 as "lower case", 2 as "with ""quotes""", 3 as " leading space", 4 as "" from rdb$database;
select 1 as "", 'a' as " " from rdb$database;
select rdb$relation_id, rdb$relation_id, r.rdb$relation_id as rdb$relation_id from rdb$database r;
select date '2026-01-01' as a_date_alias_longer_than_the_date, time '01:02:03' as t from rdb$database;
select cast(1.5 as double precision) as a_double_alias_that_is_wider_than_23, cast(1.5 as float) as a_float_alias_wide from rdb$database;
select cast(1 as decfloat(16)) as a_decfloat_alias_that_is_wider_than_its_value, 1 as after_it from rdb$database;
select cast(1 as int128) as a_very_long_alias_for_an_int128_value_wider_than_45, 1 as after_it from rdb$database;
select cast('b' as blob sub_type text) as a_blob_alias_longer_than_the_blob_id, 1 x from rdb$database;
select cast(null as blob) as a_null_blob_alias_longer_than_17_chars, 1 x from rdb$database;
select rdb$db_key as a_db_key_alias_longer_than_its_value, 1 x from rdb$database;
set list on;
select 1 as a_much_longer_alias_than_thirty_one_characters_in_list_mode, 2 as b from rdb$database;
select 1 as "", 2 as " " from rdb$database;
