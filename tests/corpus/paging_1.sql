--! args: -pagelength 1
select rdb$type from rdb$types where rdb$field_name = 'RDB$FIELD_TYPE' order by 1 rows 4;
