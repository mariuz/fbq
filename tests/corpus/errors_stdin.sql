--! stdin: yes
-- the same kind of errors, read from stdin: no line numbers are reported
create table em (id integer primary key, v varchar(3));
insert into em values (1, 'a');
select 1/0 from rdb$database;
insert into em values (1, 'dup');
select * from nosuch;
selec 1 from rdb$database;
select *
  from em
 where nocolumn = 1;
select * from em;
