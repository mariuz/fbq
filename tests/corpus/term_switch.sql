--! args: -t ^
select 1 from rdb$database^
create table ts (id integer)^
insert into ts values (1); ^
select * from ts^
set term ; ^
select 2 from rdb$database;
