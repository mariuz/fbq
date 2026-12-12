create exception e_custom 'a custom exception';
create exception e_param 'value @1 is wrong for @2';
create table ex (id integer primary key check (id > 0));
set term ^ ;
create procedure raise_it as
begin
  exception e_custom;
end^
create procedure raise_msg as
begin
  exception e_custom 'with another message';
end^
create procedure raise_param as
begin
  exception e_param using (42, 'x');
end^
create procedure nested_call as
begin
  execute procedure raise_it;
end^
create procedure sel_fail returns (n integer) as
begin
  n = 1; suspend;
  exception e_custom;
end^
create trigger ex_bi for ex before insert as
begin
  if (new.id = 13) then exception e_custom 'unlucky';
end^
create function f_div (a integer) returns integer as
begin
  return 10 / a;
end^
set term ; ^
execute procedure raise_it;
execute procedure raise_msg;
execute procedure raise_param;
execute procedure nested_call;
select * from sel_fail;
insert into ex values (13);
insert into ex values (-1);
insert into ex values (1);
insert into ex values (1);
select f_div(0) from rdb$database;
execute block as begin execute statement 'select * from nosuch'; end;
execute block as declare n integer; begin select id from ex where id > 100 into :n; n = 1 / 0; end;
execute block as declare n integer; begin select 1 from rdb$database union all select 2 from rdb$database into :n; end;
select 1 from rdb$database where 1 = (select id from ex union all select id from ex);
