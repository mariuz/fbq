--! env: EDITOR=cat VISUAL=
-- BLOBVIEW writes the blob to a temporary file and opens the editor on it (here `cat`)
create table bv (b blob sub_type text, bb blob);
insert into bv values ('text to look at
', x'41420a');
commit;
select count(*) from bv;
blobview 80:0;
blobview 80:1;
blobview 80:9;
