create table ep (id integer primary key, v varchar(10));
set term ^ ;
create procedure p_out (a integer) returns (b integer, c varchar(10)) as
begin
  b = a * 2; c = 'x' || a;
end^
create procedure p_none (a integer) as
begin
  insert into ep values (:a, 'p');
end^
create procedure p_sel returns (n integer) as
begin
  n = 1; suspend; n = 2; suspend;
end^
create procedure p_null returns (n integer, s varchar(5), b blob sub_type text) as
begin
end^
create function f_twice (a integer) returns integer as
begin
  return a * 2;
end^
set term ; ^
execute procedure p_out (21);
execute procedure p_out 4;
execute procedure p_none (1);
execute procedure p_sel;
execute procedure p_null;
select * from p_sel;
select * from p_out (5);
select f_twice(21) from rdb$database;
insert into ep values (2, 'r') returning id, v;
insert into ep values (3, 'r') returning id;
update ep set v = 'u' where id = 2 returning old.v, new.v;
delete from ep where id = 3 returning *;
execute block returns (x integer, y varchar(5)) as begin x = 1; y = 'one'; end;
execute block returns (x integer) as begin x = 1; suspend; x = 2; suspend; end;
execute block as begin end;
execute block (a integer = 5) returns (b integer) as begin b = a; suspend; end;
set list on;
execute procedure p_out (21);
execute procedure p_null;
set list off;
set heading off;
execute procedure p_out (21);
set count on;
execute procedure p_out (21);
execute procedure p_none (9);
set heading on;
execute procedure p_out (1/0);
execute procedure p_none (1);
