--! nodb: yes
--! args: -q
connect '@DB@';
create table xe (id integer);
insert into xe values (1);
input 'sub/eof_insert.sql';
select * from xe;
rollback;
select * from xe;
