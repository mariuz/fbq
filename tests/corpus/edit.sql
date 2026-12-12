--! env: EDITOR=true VISUAL=
-- EDIT <file> runs the editor (here `true`, which leaves the file alone), then reads the file
create table ed (id integer);
edit sub/edit_me.sql;
select count(*) from ed;
edit sub/no_such_file.sql;
edit "sub/edit_me.sql";
select count(*) from ed;
edit sub/edit_me.sql extra;
