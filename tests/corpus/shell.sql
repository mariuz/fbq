select 'before' from rdb$database;
shell echo from the shell;
select 'between' from rdb$database;
shell echo to stderr 1>&2;
shell exit 3;
select 'after a failing shell' from rdb$database;
shell echo one; echo two;
shell   printf 'spaces  kept\n';
select 'done' from rdb$database;
