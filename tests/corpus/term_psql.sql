-- SET TERM and PSQL bodies
create table tp (id integer, v varchar(20));
set term ^ ;
create procedure add_row (p_id integer, p_v varchar(20)) as
begin
  insert into tp values (:p_id, :p_v);  -- a ; inside
  /* another ; here */
end^
create procedure list_rows returns (id integer, v varchar(20)) as
begin
  for select id, v from tp order by id into :id, :v do
    suspend;
end^
create trigger tp_bi for tp before insert as
begin
  if (new.v is null) then new.v = 'default; with semicolon';
end^
execute procedure add_row (1, 'one')^
execute procedure add_row (2, null)^
commit^
select * from list_rows^
execute block returns (n integer, s varchar(10)) as
begin
  n = 1; s = 'a;b'; suspend;
  n = 2; s = '^'; suspend;
end
^
select '^' from rdb$database^
select 'x' from rdb$database /* ^ in a comment */ ^
set term ; ^
select * from tp;
set term !! ;
select 1 from rdb$database!!
select 'a!b' from rdb$database!! select 2 from rdb$database!!
set term ;!!
set terminator go;
select 3 from rdb$database go
set term ; go
select 4 from rdb$database;
set term;
select 5 from rdb$database;
set term - ;
set term ' ;
set term /* ;
select 6 from rdb$database;
set;
