--! nodb: yes
--! args: -q
connect '@DB@';
create table xc (id integer);
insert into xc values (1);
commit;
insert into xc values (2);
connect '@DB@';
select * from xc;
insert into xc values (3);
exit;
select 'not reached' from rdb$database;
