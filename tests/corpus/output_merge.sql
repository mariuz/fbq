--! args: -o out1.txt -m -m2
--! files: out1.txt
select 'to the file' from rdb$database;
select * from nosuch;
set plan on;
select 1 from rdb$database;
output;
select 'to stdout' from rdb$database;
select * from nosuch2;
