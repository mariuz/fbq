-- line numbers of errors: statements over several lines, blank lines, comments

select 1
  from rdb$database
 where nocolumn = 1;


/* a comment
   over lines */
select *
  from
       nosuch_table;

select 1 from rdb$database; select nocol from rdb$database; select 2 from rdb$database;
select 3 from rdb$database;   select
  nocol2
from rdb$database;
-- token unknown on a later line
select 1,
       2,
       3 frm rdb$database;
select 1/0
  from rdb$database;

create procedure bad_proc as
begin
  nosuch = 1;
end;
execute procedure
   nosuch_proc;
insert into nosuch_t
  values (1);
select * from rdb$database where
  1 = ;
     select 'indented' from nosuch2;
