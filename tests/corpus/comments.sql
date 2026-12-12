-- a leading comment
/* a block comment */
select 1 from rdb$database; -- trailing comment
select 2 /* inline */ from rdb$database;
select 3 -- to the end of the line ; not a terminator
  from rdb$database;
/* a comment with ; a terminator
   over several lines; */
select 4 from rdb$database;
select '-- not a comment', '/* neither */', ';' from rdb$database;
select 'a;b' as "col;name" from rdb$database;
select q'{braces; and 'quotes'}', q'[brackets;]', q'(parens;)', q'<angles;>', q'!bang;!' from rdb$database;
select 'it''s; fine' from rdb$database;
select "RDB$RELATION_ID" from rdb$database;
;
;;
  ;
select 5 from rdb$database;;
select 6 from rdb$database ; ; select 7 from rdb$database;
-- comment; select 'not run' from rdb$database;
/* comment */ select 8 from rdb$database;
select 9 from rdb$database /* trailing block */;
select 10 from rdb$database; /* after the terminator */ select 11 from rdb$database;
select 1 - 1, 2 -- minus and comment
  - 1, 4 / 2, 3 /* c */ * 2 from rdb$database;
select 1-1, 2--1
  from rdb$database;
select 12 from rdb$database
-- a comment line inside a statement
where 1 = 1
/* and a block
   inside */
and 2 = 2;
-- error after comments keeps its line number
/* one
   two */ select * from nosuch;
select '
multi-line
string; with terminator
' from rdb$database;
select 13 from rdb$database; -- unterminated comment at the end of the file
