set autoterm on;
set;
select 1 from rdb$database;
create procedure at1 returns (n integer) as
begin
  n = 1;
  suspend;
  n = 2;
  suspend;
end;
select * from at1;
execute block returns (s varchar(10)) as
begin
  s = 'a;b';
  suspend;
end;
select 'x;y' from rdb$database;
select * from nosuch;
set autoterm off;
select 2 from rdb$database;
set term ^ ;
set autoterm;
set;
select 3 from rdb$database;
