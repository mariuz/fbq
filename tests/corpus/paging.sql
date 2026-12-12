-- the header comes back every 20 rows
create table tp (id integer, name varchar(10));
insert into tp select row_number() over (), 'n' || row_number() over () from rdb$types rows 65;
commit;
select * from tp;
select id from tp rows 20;
select id from tp rows 21;
select id from tp rows 40;
select id from tp rows 41;
set heading off;
select id from tp rows 41;
set heading on;
set list on;
select id from tp rows 22;
