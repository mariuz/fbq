-- values at the edges of the formatting code
create table fe (n2 numeric(9,2), n4 numeric(18,4), n18 numeric(18,18), s smallint, i integer, b bigint, d date, t time, ts timestamp, f boolean);
insert into fe values (0, 0, 0, 0, 0, 0, '0001-01-01', '00:00:00.0000', '0001-01-01 00:00:00.0000', false);
insert into fe values (0.05, 0.0005, 0.000000000000000001, -32768, -2147483648, -9223372036854775808, '9999-12-31', '23:59:59.9999', '9999-12-31 23:59:59.9999', true);
insert into fe values (-0.05, -0.0005, -0.000000000000000001, 32767, 2147483647, 9223372036854775807, '1858-11-17', '12:00:00', '1858-11-17 12:00:00', null);
insert into fe values (0.50, -1.5, 0.5, 1, 1, 1, '1858-11-16', '00:00:00.0001', '1858-11-16 23:59:59.9999', true);
insert into fe values (-1234567.89, 99999999999999.9999, -0.999999999999999999, -1, -1, -1, '2000-02-29', '01:02:03.0405', '2000-02-29 01:02:03.0405', false);
insert into fe values (1234567.89, -99999999999999.9999, 0.1, 10, 100, 1000, '1900-03-01', '10:10:10.1', '2100-12-31 10:10:10.1', null);
insert into fe values (null, null, null, null, null, null, null, null, null, null);
commit;
select * from fe;
select n2, n4, n18 from fe;
set list on;
select * from fe;
set list off;
set width n2 3;
select n2, s, i from fe;
select cast(1 as numeric(4,1)) / 3, cast(-7 as bigint) * 0.001, 1e0 * 0, 100 * 0.00 from rdb$database;
select date '1582-10-04', date '1582-10-15', date '0100-01-01', date '1600-02-29', date '2400-02-29', date '1970-01-01' from rdb$database;
