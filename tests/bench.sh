#!/bin/bash
# tests/bench.sh [runs] : wall time, isql against fbq.
#
#   a) one script of a few thousand short statements
#   b) one large fetch
#   c) several scripts: isql one after another, isql started in parallel by
#      the shell, fbq -j 1, fbq -j N
#
# Each measurement is taken `runs` times (default 3); the best is kept and
# every run's time is shown.  A run that fails is not counted, and the
# outputs of the two tools are compared, so a fast wrong answer shows.
#
# Environment: ISQL, FBQ, FBQ_TEST_DIR (server-writable, default
# /tmp/fbhandson), FBQ_TEST_HOST (default localhost), ISC_USER, ISC_PASSWORD,
# BENCH_STATEMENTS (3000), BENCH_ROWS (300000), BENCH_SCRIPTS (8), BENCH_JOBS (4).
set -u
here=$(cd "$(dirname "$0")" && pwd)
ISQL="${ISQL:-/opt/firebird/bin/isql}"
FBQ="${FBQ:-$here/../build/fbq}"
dbdir="${FBQ_TEST_DIR:-/tmp/fbhandson}"
host="${FBQ_TEST_HOST:-localhost}"
export ISC_USER="${ISC_USER:-SYSDBA}" ISC_PASSWORD="${ISC_PASSWORD:-masterkey}"
runs="${1:-3}"
statements="${BENCH_STATEMENTS:-3000}"
rows="${BENCH_ROWS:-300000}"
scripts="${BENCH_SCRIPTS:-8}"
jobs="${BENCH_JOBS:-4}"

FBQ=$(cd "$(dirname "$FBQ")" && pwd)/$(basename "$FBQ")
db="$host:$dbdir/fbq_bench.fdb"
work=$(mktemp -d)
trap 'echo "drop database;" | "$ISQL" -q "$db" >/dev/null 2>&1; rm -rf "$work"' EXIT
cd "$work" || exit 2

fresh_db()
{
	echo "drop database;" | "$ISQL" -q "$db" >/dev/null 2>&1
	echo "create database '$db';" | "$ISQL" -q >/dev/null 2>&1 || { echo "cannot create $db"; exit 2; }
}

# best_of <label> <output file> <command...> : the best wall time of `runs`,
# in seconds.  A run that exits non-zero, or whose output is not what the
# first good run printed, is reported and not counted.
best_of()
{
	local label=$1 output=$2 best="" all="" sum="" this t0 t1 t i status
	shift 2

	for ((i = 0; i < runs; i++)); do
		[ -n "${SETUP:-}" ] && eval "$SETUP"
		t0=$(date +%s.%N)
		"$@"
		status=$?
		t1=$(date +%s.%N)
		t=$(echo "$t1 - $t0" | bc -l)
		this=$(cat $output | md5sum)

		if [ $status -ne 0 ]; then
			echo "  $label: run $((i + 1)) exited $status after $(printf '%.3f' "$t") s - not counted"
			cat $output | head -5
			continue
		fi

		[ -z "$sum" ] && sum=$this
		if [ "$this" != "$sum" ]; then
			echo "  $label: run $((i + 1)) printed something else - not counted"
			continue
		fi

		all="$all $(printf '%.3f' "$t")"
		if [ -z "$best" ] || [ "$(echo "$t < $best" | bc -l)" = 1 ]; then best=$t; fi
	done

	[ -n "$best" ] || { echo "  $label: no good run"; exit 1; }
	printf '  %-34s %8.3f s   (runs:%s)\n' "$label" "$best" "$all"
	last=$best
}

ratio()
{
	printf '  %-34s %8.2fx\n' "$1" "$(echo "$2 / $3" | bc -l)"
}

same()
{
	if cmp -s "$1" "$2"; then echo "  outputs identical"; else echo "  OUTPUTS DIFFER: $1 $2"; cp "$1" "$2" /tmp/ 2>/dev/null; fi
}

echo "isql: $("$ISQL" -z </dev/null 2>/dev/null | head -1)"
echo "runs per measurement: $runs (best kept)"
echo

# a) many short statements
{
	echo "create table bench_a (id integer primary key, v varchar(20));"
	for ((i = 1; i <= statements / 3; i++)); do
		echo "insert into bench_a values ($i, 'value $i');"
		echo "select v from bench_a where id = $i;"
		echo "update bench_a set v = 'changed' where id = $i;"
	done
	echo "commit;"
} >a.sql

echo "a) one script, $statements short statements"
SETUP=fresh_db
run_a_isql() { "$ISQL" -q -i a.sql "$db" >a.isql.out 2>&1; }
run_a_fbq() { "$FBQ" -q -i a.sql "$db" >a.fbq.out 2>&1; }
best_of "isql" a.isql.out run_a_isql; a_isql=$last
best_of "fbq" a.fbq.out run_a_fbq; a_fbq=$last
ratio "speedup" "$a_isql" "$a_fbq"
same a.isql.out a.fbq.out
echo

# b) a large fetch
fresh_db
SETUP=
cat >b_setup.sql <<SQL
create table bench_b (id integer, name varchar(30), amount numeric(12,2), born date, flag boolean, big bigint);
set term ^ ;
execute block as
declare i integer = 0;
begin
  while (i < $rows) do
  begin
    insert into bench_b values (:i, 'name ' || :i, :i * 1.25, dateadd(mod(:i, 20000) day to date '1970-01-01'), mod(:i, 2) = 0, :i * 100000);
    i = i + 1;
  end
end^
set term ; ^
commit;
SQL
"$ISQL" -q -i b_setup.sql "$db" >/dev/null 2>&1
echo "select * from bench_b;" >b.sql

echo "b) one fetch of $rows rows, 6 columns"
run_b_isql() { "$ISQL" -q -i b.sql "$db" >b.isql.out 2>&1; }
run_b_fbq() { "$FBQ" -q -i b.sql "$db" >b.fbq.out 2>&1; }
best_of "isql" b.isql.out run_b_isql; b_isql=$last
best_of "fbq" b.fbq.out run_b_fbq; b_fbq=$last
ratio "speedup" "$b_isql" "$b_fbq"
same b.isql.out b.fbq.out
echo "  output size: $(wc -c <b.fbq.out) bytes"
echo

# c) several scripts
inputs=()
for ((s = 1; s <= scripts; s++)); do
	{
		echo "create table bench_c$s (id integer primary key, v varchar(20));"
		for ((i = 1; i <= 300; i++)); do
			echo "insert into bench_c$s values ($i, 'value $i');"
			echo "select v from bench_c$s where id = $i;"
		done
		echo "commit;"
		echo "select count(*) from bench_c$s c1, bench_c$s c2, (select 1 x from bench_c$s rows 20) c3;"
		echo "select * from bench_c$s;"
	} >c$s.sql
	inputs+=(-i "c$s.sql")
done

echo "c) $scripts scripts (301 inserts, 300 selects, a join and a fetch each)"
SETUP=fresh_db
run_c_isql_seq() { local s bad=0; for ((s = 1; s <= scripts; s++)); do "$ISQL" -q -i c$s.sql "$db" || bad=1; done >c.isql.out 2>&1; return $bad; }
run_c_isql_par() { seq 1 "$scripts" | xargs -P "$jobs" -I{} sh -c "'$ISQL' -q -i c{}.sql '$db' >c.isql.{}.out 2>&1"; }
run_c_fbq_1() { "$FBQ" -q -j 1 "${inputs[@]}" "$db" >c.fbq1.out 2>&1; }
run_c_fbq_n() { "$FBQ" -q -j "$jobs" "${inputs[@]}" "$db" >c.fbqn.out 2>&1; }
best_of "isql, one after another" c.isql.out run_c_isql_seq; c_isql=$last
best_of "isql, $jobs at a time (xargs -P)" "c.isql.*.out" run_c_isql_par; c_isql_par=$last
best_of "fbq -j 1" c.fbq1.out run_c_fbq_1; c_fbq1=$last
best_of "fbq -j $jobs" c.fbqn.out run_c_fbq_n; c_fbqn=$last
ratio "fbq -j 1 vs isql sequential" "$c_isql" "$c_fbq1"
ratio "fbq -j $jobs vs isql sequential" "$c_isql" "$c_fbqn"
ratio "fbq -j $jobs vs fbq -j 1" "$c_fbq1" "$c_fbqn"
ratio "fbq -j $jobs vs isql $jobs at a time" "$c_isql_par" "$c_fbqn"
same c.isql.out c.fbq1.out
same c.isql.out c.fbqn.out
