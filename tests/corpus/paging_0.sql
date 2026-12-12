--! args: -pag 0
create table tp (id integer, name varchar(10));
insert into tp select row_number() over (), 'n' || row_number() over () from rdb$types rows 25;
commit;
select * from tp;
set heading on;
select * from tp;
select id from tp where id < 0;
