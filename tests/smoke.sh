#!/bin/bash
# tests/smoke.sh <database> : one short session against a scratch table.
# The database must exist; the table FBQ_SMOKE is created and dropped.
set -u
FBQ="${FBQ:-$(dirname "$0")/../build/fbq}"
[ $# -ge 1 ] || { echo "usage: smoke.sh <database>"; exit 2; }
want='--
--
1|12.34|ab|2026-12-12
2|<null>|<null>|<null>
--
ERR
arithmetic exception, numeric overflow, or string truncation
-Integer divide by zero.  The code attempted to divide an integer value by an integer divisor of zero.
--
--
--
1
--
--
2
--
--
# X:480:0:8
2.5
--
--
--'
got=$(printf '%s\n--\n' \
    'recreate table fbq_smoke (id integer, n numeric(9,2), s varchar(10), d date)' \
    "insert into fbq_smoke values (1, 12.34, 'ab', '2026-12-12')" \
    'select * from fbq_smoke union all select 2, null, null, null from rdb$database order by 1' \
    'select 1/0 from rdb$database' \
    '\autocommit off' \
    'delete from fbq_smoke' \
    'select count(*) + 1 from fbq_smoke' \
    '\rollback' \
    'select count(*) + 1 from fbq_smoke' \
    '\describe on' \
    'select cast(2.5 as double precision) as x from rdb$database' \
    '\autocommit on' \
    'drop table fbq_smoke' \
    | "$FBQ" --cells -s -- "$1" 2>&1)
if [ "$got" = "$want" ]; then echo "PASS smoke"; else echo "FAIL smoke"; diff <(echo "$want") <(echo "$got"); exit 1; fi
