--! files: sp_out.txt
-- the list of SHOW's options stays in isql's output buffer until the next write
show;
select 1 from rdb$database;
show;
output sp_out.txt;
select 2 from rdb$database;
show;
output;
select 3 from rdb$database;
show;
help;
show;
output sp_out.txt;
show;
help;
show nonsense;
output;
show;
