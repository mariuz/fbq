#!/bin/bash
# tests/diff.sh [-v] [-j N] [name-pattern ...] : the differential test against isql.
#
# Every script in tests/corpus/*.sql is run twice through the real isql and
# twice through fbq, each time against a freshly created scratch database:
#   run 1: stdout and stderr captured apart, exit code recorded
#   run 2: stderr sent into stdout (2>&1), to compare how the two interleave
# plus every file the script writes with OUTPUT.  All of it must be byte for
# byte the same.
#
# A script may start with directive lines:
#   --! args: <switches>   extra command line switches
#   --! stdin: yes         feed the script on stdin instead of -i
#   --! nodb: yes          no database on the command line
#   --! files: a.txt ...   files the script writes; compared too
#   --! setup: a.sql       a script (in tests/corpus) that isql runs first, to
#                          fill the scratch database for both tools
#   --! env: NAME=value    environment for the tool, e.g. EDITOR=true
# In a script @DB@ is the scratch database and @DB2@ one that does not exist
# yet (for CREATE DATABASE).
#
# tests/known-diff.txt lists the scripts that are known to differ, with the
# reason (name<TAB>reason).  -v shows their differences too.
# Exit code: 0 unless a script differs that is not listed there.
#
# Environment: ISQL, FBQ, FBQ_TEST_DIR (server-writable, default
# /tmp/fbhandson), FBQ_TEST_HOST (default localhost), ISC_USER, ISC_PASSWORD.
# -j N runs N scripts at a time (default 2), each on its own databases.
set -u
here=$(cd "$(dirname "$0")" && pwd)
export ISQL="${ISQL:-/opt/firebird/bin/isql}"
export FBQ="${FBQ:-$here/../build/fbq}"
dbdir="${FBQ_TEST_DIR:-/tmp/fbhandson}"
host="${FBQ_TEST_HOST:-localhost}"
export ISC_USER="${ISC_USER:-SYSDBA}" ISC_PASSWORD="${ISC_PASSWORD:-masterkey}"
export LC_ALL=C

drop_db()
{
	# a database file that is visibly not there needs no drop
	[ "$host" = localhost ] && [ -d "$dbdir" ] && [ ! -e "$dbdir/$1" ] && return
	echo "drop database;" | "$ISQL" -q "$host:$dbdir/$1" >/dev/null 2>&1
}

directive()
{
	sed -n "s/^--! $2: *//p" "$1" | head -1
}

# run_one <tool> <binary> <name> <mode: split|merged> : results in $work/$name/<tool>.<mode>/
run_one()
{
	local tool=$1 binary=$2 name=$3 mode=$4
	local dbfile="fbq_diff_$name.fdb" dbfile2="fbq_diff_${name}_2.fdb"
	local db="$host:$dbdir/$dbfile" db2="$host:$dbdir/$dbfile2"
	local dir="$work/$name/$tool.$mode"
	mkdir -p "$dir"
	cp -r "$here/corpus/." "$dir/"
	find "$dir" -type f -exec sed -i "s|@DB@|$db|g; s|@DB2@|$db2|g" {} +

	local script="$name.sql"
	local args dbarg=("$db") input=(-i "$script")
	args=$(directive "$dir/$script" args)
	[ -n "$(directive "$dir/$script" nodb)" ] && dbarg=()
	[ -n "$(directive "$dir/$script" stdin)" ] && input=()

	drop_db "$dbfile"
	drop_db "$dbfile2"
	echo "create database '$db';" | "$ISQL" -q >/dev/null 2>&1 || { echo "cannot create $db" >&2; return 2; }

	local setup env
	setup=$(directive "$dir/$script" setup)
	env=$(directive "$dir/$script" env)
	[ -n "$setup" ] && (cd "$dir" && "$ISQL" -q -i "$setup" "$db" >setup.log 2>&1)

	(
		cd "$dir" || exit 2
		# shellcheck disable=SC2086
		if [ "$mode" = split ]; then
			if [ ${#input[@]} -eq 0 ]; then
				env $env "$binary" $args "${dbarg[@]}" <"$script" >stdout.txt 2>stderr.txt
			else
				env $env "$binary" $args "${input[@]}" "${dbarg[@]}" </dev/null >stdout.txt 2>stderr.txt
			fi
		else
			if [ ${#input[@]} -eq 0 ]; then
				env $env "$binary" $args "${dbarg[@]}" <"$script" >stdout.txt 2>&1
			else
				env $env "$binary" $args "${input[@]}" "${dbarg[@]}" </dev/null >stdout.txt 2>&1
			fi
		fi
		echo $? >exit.txt
	)

	drop_db "$dbfile"
	drop_db "$dbfile2"
}

# run_script <name> : writes $work/$name/report (empty when identical)
run_script()
{
	local name=$1 files mode f a b
	files=$(directive "$here/corpus/$name.sql" files)
	mkdir -p "$work/$name"
	: >"$work/$name/report"

	for mode in split merged; do
		run_one isql "$ISQL" "$name" "$mode" || echo "--- $mode: could not run isql" >>"$work/$name/report"
		run_one fbq "$FBQ" "$name" "$mode" || echo "--- $mode: could not run fbq" >>"$work/$name/report"

		for f in stdout.txt stderr.txt exit.txt $files; do
			[ "$mode" = merged ] && [ "$f" = stderr.txt ] && continue
			a="$work/$name/isql.$mode/$f" b="$work/$name/fbq.$mode/$f"
			[ -e "$a" ] || : >"$a"
			[ -e "$b" ] || : >"$b"
			if ! cmp -s "$a" "$b"; then
				{
					echo "--- $mode: $f (< isql, > fbq)"
					diff "$a" "$b" | head -40
				} >>"$work/$name/report"
			fi
		done
	done

	[ "${FBQ_TEST_KEEP:-0}" = 1 ] || rm -rf "$work/$name"/isql.* "$work/$name"/fbq.*
}

# one script, in a child of the parallel run
if [ "${1:-}" = "--one" ]; then
	work=$2
	run_script "$3"
	exit 0
fi

verbose=0 jobs=2
while [ $# -gt 0 ]; do
	case "$1" in
		-v) verbose=1; shift ;;
		-j) jobs=$2; shift 2 ;;
		*) break ;;
	esac
done

[ -x "$ISQL" ] || { echo "isql not found: $ISQL"; exit 2; }
[ -x "$FBQ" ] || { echo "fbq not found: $FBQ (build it first)"; exit 2; }
FBQ=$(cd "$(dirname "$FBQ")" && pwd)/$(basename "$FBQ")

work=$(mktemp -d)
[ "${FBQ_TEST_KEEP:-0}" = 1 ] && echo "keeping the outputs in $work" || trap 'rm -rf "$work"' EXIT

names=()
for path in "$here"/corpus/*.sql; do
	name=$(basename "$path" .sql)

	if [ $# -gt 0 ]; then
		match=0
		for pattern in "$@"; do
			# shellcheck disable=SC2254
			case "$name" in $pattern) match=1 ;; esac
		done
		[ $match -eq 1 ] || continue
	fi

	names+=("$name")
done

[ ${#names[@]} -gt 0 ] || { echo "no script matches"; exit 2; }
printf '%s\n' "${names[@]}" | xargs -P "$jobs" -I{} "$0" --one "$work" {}

known_reason()
{
	[ -f "$here/known-diff.txt" ] || return 1
	/usr/bin/grep -v '^#' "$here/known-diff.txt" | awk -F'\t' -v n="$1" '$1 == n { print $2; found = 1 } END { exit !found }'
}

pass=0 diff=0 known=0 fixed=0
failed=()

for name in "${names[@]}"; do
	report="$work/$name/report"

	if [ ! -e "$report" ]; then
		echo "DIFF  $name   (the test did not run)"
		diff=$((diff + 1))
		failed+=("$name")
	elif [ ! -s "$report" ]; then
		if known_reason "$name" >/dev/null; then
			echo "PASS  $name   (listed in known-diff.txt - remove it)"
			fixed=$((fixed + 1))
		else
			echo "PASS  $name"
		fi
		pass=$((pass + 1))
	elif reason=$(known_reason "$name"); then
		echo "KNOWN $name   ($reason)"
		known=$((known + 1))
		[ $verbose -eq 1 ] && cat "$report"
	else
		echo "DIFF  $name"
		cat "$report"
		diff=$((diff + 1))
		failed+=("$name")
	fi
done

total=$((pass + diff + known))
echo
echo "total $total: PASS $pass, DIFF $diff, KNOWN-DIFF $known"
[ $fixed -gt 0 ] && echo "$fixed script(s) pass but are still listed in known-diff.txt"
[ $diff -eq 0 ] || { echo "differing: ${failed[*]}"; exit 1; }
exit 0
