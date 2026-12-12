create table ar (id integer, a integer[3], s varchar(5)[2,2]);
insert into ar (id) values (1);
commit;
select * from ar;
select a from ar;
set list on;
select * from ar;
set sqlda_display on;
select * from ar;
