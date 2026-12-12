-- SET BULK_INSERT is not implemented in fbq
create table um (id integer, b blob sub_type text);
set bulk_insert insert into um (id) values (?);
(1)
(2)
stop
select id from um;
