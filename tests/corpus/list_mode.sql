create table tl (id integer, name varchar(20), amount numeric(9,2), born date, note blob sub_type text, "Mixed Case Column Name" integer,
  a_column_name_that_is_longer_than_thirty_one_characters integer);
insert into tl values (1, 'one', 1.10, '2001-01-01', 'first note', 11, 111);
insert into tl values (2, 'two', 2.20, '2002-02-02', 'second note
on two lines', 22, 222);
insert into tl values (3, null, null, null, null, null, null);
commit;
set list on;
select * from tl;
select id from tl;
select id, name from tl where id = 99;
select count(*) from tl;
select id as "x", name as "a name with spaces" from tl;
set list off;
select * from tl;
set list;
select id, name from tl;
set list;
select id, name from tl;
set list on;
set heading off;
select id, name from tl;
set count on;
select id, name from tl;
