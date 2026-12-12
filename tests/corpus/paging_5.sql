--! args: -pag 5
create table tp (id integer, name varchar(10));
insert into tp select row_number() over (), 'n' || row_number() over () from rdb$types rows 12;
commit;
select * from tp;
select id from tp rows 5;
select id from tp rows 6;
set heading off;
select id from tp;
