--! args: -u SYSDBA -f sub/password.txt
select current_user from rdb$database;
