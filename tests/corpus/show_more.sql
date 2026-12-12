--! args: -ch utf8
-- objects the shared fixture does not have, and names outside ASCII
-- (no global mapping: that one would be written to the server's security database)
create domain "Größe" as varchar(10) character set utf8 default 'ä' check (value <> 'ö');
create table "Tabelle Ä" ("Spalte Ü" "Größe", n integer, c computed by (n * 2));
comment on table "Tabelle Ä" is 'Kommentar mit ß und
zweiter Zeile';
create table sec_t (id integer primary key, v varchar(20) default 'it''s') sql security definer;
create view v_chk as select id, v from sec_t where id > 0 with check option;
declare filter f_blob input_type 1 output_type -4 entry_point 'f_entry' module_name 'f_module';
declare external function udf_len cstring(255) character set none returns integer by value entry_point 'IB_UDF_strlen' module_name 'ib_udf';
declare external function udf_sub cstring(80), smallint, smallint returns cstring(80) free_it entry_point 'IB_UDF_substr' module_name 'ib_udf';
create mapping map_local using plugin srp from any user to user;
create mapping map_role using any plugin from group "Admins" to role rdb$admin;
set term ^;
create procedure p_long (a integer not null, b varchar(10) character set utf8 collate unicode_ci not null = 'x')
returns (r1 integer, r2 varchar(5))
sql security definer
as
  declare v integer;
begin
  -- a comment that makes the source text longer than one blob segment of five hundred and eleven bytes;
  -- a comment that makes the source text longer than one blob segment of five hundred and eleven bytes;
  -- a comment that makes the source text longer than one blob segment of five hundred and eleven bytes;
  -- a comment that makes the source text longer than one blob segment of five hundred and eleven bytes;
  -- a comment that makes the source text longer than one blob segment of five hundred and eleven bytes;
  -- a comment that makes the source text longer than one blob segment of five hundred and eleven bytes;
  r1 = a;
  suspend;
end^
create function f_sec (a integer) returns varchar(5) character set utf8 not null sql security invoker
as begin return 'ä'; end^
create trigger sec_t_bi for sec_t active before insert or update position 2 sql security definer
as begin new.v = coalesce(new.v, 'x'); end^
create package pk_c sql security definer as
begin
  constant c_one integer = 1;
  constant c_name varchar(10) character set utf8 = 'ä';
  function f returns integer;
end^
create package body pk_c as
begin
  constant c_priv smallint = 7;
  function f returns integer as begin return c_one + c_priv; end
end^
set term ;^
alter database enable publication;
alter database include table sec_t to publication;
commit;
show domain "Größe";
show domains;
show table "Tabelle Ä";
show tables;
show table sec_t;
show view v_chk;
show filters;
show filter f_blob;
show functions;
show function udf_len;
show function udf_sub;
show mappings;
show mapping map_local;
show mapping map_role;
show procedure p_long;
show function f_sec;
show trigger sec_t_bi;
show triggers;
show package pk_c;
show constants;
show constant pk_c.c_one;
show constant pk_c.c_name;
show constant pk_c.c_priv;
show constant c_one;
show publications;
show publication rdb$default;
show system publications;
show comments;
show dependencies sec_t;
show dependencies pk_c;
