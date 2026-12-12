-- frontend commands and SET options fbq does not have
create table um (id integer, b blob sub_type text);
insert into um values (1, 'text');
commit;
set exec_path_display blr;
set per_table_stats on;
set wire_stats on;
select id from um;
set wire_stats off;
set per_table_stats off;
set exec_path_display off;
set bulk_insert insert into um (id) values (?);
select 1 from rdb$database;
