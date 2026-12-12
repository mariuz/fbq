create schema s1;
create schema "Sch Two" default character set win1252 default sql security definer;
comment on schema s1 is 'first';
create domain s1.d_one as varchar(10);
create table s1.t (id integer primary key, v s1.d_one, constraint t_ck check (id > 0));
create table "Sch Two".t (id integer primary key, ref integer references s1.t (id), c char(5));
create table t (id integer, r integer references "Sch Two".t (id));
create index t_v on s1.t (v);
create view s1.v as select id from s1.t;
create sequence s1.g;
create exception s1.e 'boom';
set term ^;
create procedure s1.p (a s1.d_one) returns (r type of column s1.t.id) as begin r = 1; suspend; end^
create function "Sch Two".f (a integer) returns integer as begin return a; end^
create trigger s1.t_bi for s1.t before insert as begin end^
create package s1.pk as begin procedure q; end^
set term ;^
grant select on s1.t to public;
grant usage on schema s1 to user fbq_user_a;
commit;
