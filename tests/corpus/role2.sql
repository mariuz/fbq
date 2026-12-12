--! args: -r2 RDB$ADMIN -u sysdba -p masterkey
select current_role, current_user from rdb$database;
