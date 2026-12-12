--! stdin: yes
select 'from stdin' from rdb$database;
select * from nosuch_stdin_1;
input 'sub/deeper.sql';
select * from nosuch_stdin_2;
input 'sub/unterminated.sql';
select * from nosuch_stdin_3;
