--! args: -u SYSDBA -p wrongpassword
select current_user from rdb$database;
create table never (id integer);
