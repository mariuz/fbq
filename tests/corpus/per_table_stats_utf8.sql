--! args: -ch utf8 -m2
create table "Tabelle mit sehr langem Namen für die Statistik" (id integer);
create table "Ä" (id integer);
commit;
set per_table_stats on;
insert into "Tabelle mit sehr langem Namen für die Statistik" values (1);
insert into "Ä" values (1);
select count(*) from "Ä", "Tabelle mit sehr langem Namen für die Statistik";
