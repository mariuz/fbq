--! args: -autoterm
create procedure at1 returns (n integer) as
begin
  n = 1;
  suspend;
end;
select * from at1;
set;
