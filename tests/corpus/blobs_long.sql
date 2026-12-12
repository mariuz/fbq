-- blobs longer than isql's 511-byte segment buffer, many blobs in a row
create table bl (id integer, t blob sub_type text);
insert into bl values (1, rpad('', 600, 'abcdefghij'));
insert into bl values (2, rpad('', 2000, '0123456789
'));
set term ^ ;
execute block as
declare b blob sub_type text;
declare i integer = 0;
begin
  b = '';
  while (i < 300) do
  begin
    b = b || 'row ' || i || ' of a blob built in a loop' || ascii_char(10);
    i = i + 1;
  end
  insert into bl values (3, :b);
end^
set term ; ^
commit;
select id, char_length(t) from bl;
select * from bl;
set list on;
select * from bl;
set list off;
select t a1, t a2, t a3, t a4, t a5, t a6, t a7, t a8, t a9, t a10, t a11, t a12, t a13, t a14, t a15, t a16, t a17, t a18, t a19, t a20, t a21, t a22
  from bl where id = 1;
