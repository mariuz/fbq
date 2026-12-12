--! args: -x
--! setup: sub/meta_schema.sql
-- with -x isql prints the metadata as a script and ignores the input
create table never_created (id integer);
