--! args: -u SYSDBA -fetch sub/no_such_file.txt
select current_user from rdb$database;
