-- an error while fetching: rows first, then the error
create table ef (id integer, d integer);
insert into ef values (1, 1);
insert into ef values (2, 2);
insert into ef values (3, 0);
insert into ef values (4, 4);
commit;
select id, 10 / d from ef order by id;
set count on;
select id, 10 / d from ef order by id;
select id, 10 / d from ef where id = 3;
set list on;
select id, 10 / d from ef order by id;
set list off;
set heading off;
select id, 10 / d from ef order by id;
select id, 10 / d from ef where id = 3;
create procedure pf returns (n integer) as
begin
  n = 1; suspend;
  n = 2; suspend;
  n = 1 / 0; suspend;
end;
