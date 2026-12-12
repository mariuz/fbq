-- system blob subtypes go through a filter: BLR as text
set term ^ ;
create procedure bp (a integer) returns (b integer) as
begin
  b = a + 1;
end^
set term ; ^
commit;
select rdb$procedure_source from rdb$procedures where rdb$procedure_name = 'BP';
select rdb$procedure_blr from rdb$procedures where rdb$procedure_name = 'BP';
set blob 2;
select rdb$procedure_blr from rdb$procedures where rdb$procedure_name = 'BP';
select rdb$procedure_source from rdb$procedures where rdb$procedure_name = 'BP';
set blob all;
select rdb$procedure_blr, rdb$procedure_source from rdb$procedures where rdb$procedure_name = 'BP';
set list on;
select rdb$procedure_blr, rdb$procedure_source from rdb$procedures where rdb$procedure_name = 'BP';
