--! env: EDITOR=true VISUAL=
--! stdin: yes
-- EDIT without a file: the statements read from stdin so far, edited and run again
recreate table es (id integer);
insert into es values (1);
set count on;
edit;
select count(*) from es;
