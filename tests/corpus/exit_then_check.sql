-- EXIT commits; the INPUT file ends the whole session with it
create table xc (id integer);
insert into xc values (1);
input 'sub/exits.sql';
select 'not reached' from rdb$database;
