--! files: bd_text.txt bd_bin.txt
create table bd (id integer, b blob sub_type text, bb blob);
insert into bd values (1, 'some text
second line', x'000102ff');
commit;
set blobdisplay off;
select b, bb from bd;
blobdump 80:0 bd_text.txt;
blobdump 80:1 bd_bin.txt;
blobdump 80:7 bd_none.txt;
blobdump 0:0 bd_zero.txt;
blobdump nonsense bd_zero.txt;
blobdump 80:0;
blobdump;
blobdump 80:0 /nonexistent_dir/bd.txt;
blobview 0:0;
blobview;
blobview 80:0 extra;
commit;
blobdump 80:0 bd_text.txt;
