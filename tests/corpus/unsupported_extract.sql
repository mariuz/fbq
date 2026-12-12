--! args: -x
-- with -x isql prints the database's metadata as a script and ignores the input
create table never_created (id integer);
