-- many small outputs and errors, alternating: the order must survive
select 1 from rdb$database;
select * from n1;
select 2 from rdb$database;
select * from n2;
set list on;
select 3 from rdb$database;
select * from n3;
shell echo shell output;
select * from n4;
shell echo shell error 1>&2;
select 4 from rdb$database;
set bogus;
select 5 from rdb$database;
