# fbq

A script runner for [Firebird](https://firebirdsql.org) that takes `isql`'s command line, reads
`isql`'s scripts and prints `isql`'s output - and can run several scripts at once. Written in C++20
on the Firebird OO API, with [fb-cpp](https://github.com/asfernandes/fb-cpp) loading the client
library.

```sh
fbq -q -i script.sql localhost:/data/test.fdb            # as isql would
fbq -q -j 4 -i a.sql -i b.sql -i c.sql -i d.sql <db>     # four attachments, output in input order
fbq --cells <db>                                         # the cell protocol, for a driving script
```

**Status: a first milestone, not a finished replacement.** What is compatible is what the
differential test proves, no more; what is missing is listed under
[Not implemented](#not-implemented). Tested against Firebird 6 only.

## How compatible

`tests/diff.sh` runs every script of `tests/corpus/` through the real `isql` and through `fbq`,
each against a freshly created database, and compares stdout, stderr, the exit code, the way the
two streams interleave under `2>&1`, and the files written with `OUTPUT` - byte for byte.

At this commit, against Firebird 6.0 (build 2182): **121 scripts, 111 identical, 10 known
differences**. The ten are listed with their reasons in
[tests/known-diff.txt](tests/known-diff.txt):

| scripts | why they differ |
|--------:|-----------------|
| 5 | a bad command line switch prints the usage text, and `fbq`'s usage names `fbq` and its own switches |
| 4 | features that are not implemented: `SHOW`, `HELP`, `-x`, and four `SET` options (see below) |
| 1 | `SET STATS` prints memory and time figures that differ between any two runs; the layout matches |

What the 111 cover:

- **Result grids** for every data type: the integers and `INT128`, `NUMERIC`/`DECIMAL` scales,
  `FLOAT`, `DOUBLE PRECISION`, `DECFLOAT(16/34)`, `DATE`, `TIME`, `TIMESTAMP` with and without
  time zone, `BOOLEAN`, `CHAR`/`VARCHAR` in several character sets, `OCTETS`, BLOBs, arrays,
  `RDB$DB_KEY`; NULLs; column headings and aliases; page breaks (`-pag`); wide rows; empty and
  multiple result sets.
- **`SET`**: `LIST`, `HEADING`, `COUNT`, `PLAN`, `PLANONLY`, `EXPLAIN`, `SQLDA_DISPLAY`,
  `AUTODDL`, `AUTOTERM`, `NAMES`, `BAIL`, `ECHO`, `WIDTH`, `TERM`, `BLOBDISPLAY` / `BLOB`,
  `MAXROWS`, `SQL DIALECT`, `WARNINGS`, `KEEP_TRAN_PARAMS`, and bare `SET` printing the settings.
- **Commands**: `COMMIT` / `ROLLBACK` (with `RETAIN`), `CONNECT`, `CREATE DATABASE`,
  `DROP DATABASE`, `INPUT` (nested), `OUTPUT`, `SHELL`, `EXIT`, `QUIT`, `EXPLAIN`,
  `SHOW VERSION`; DDL under `AUTODDL`; `EXECUTE BLOCK` and `EXECUTE PROCEDURE` output;
  statements the server handles itself (`SET TRANSACTION`, `SET ROLE`, `SET TIME ZONE`,
  `SET BIND`, `ALTER SESSION RESET`, ...).
- **The splitter**: terminators and `SET TERM`, `--` and `/* */` comments, quoted strings and
  identifiers, `q'{...}'` literals, CRLF input, a script that ends mid statement, mid string or
  mid comment.
- **Errors and warnings**: the text, the `At line N in file F` / `After line N` trailer, which
  stream each goes to, `-m` and `-m2`, exceptions raised in PSQL with their stack, failing
  `CONNECT`, a wrong password.
- **Exit codes**, including `-b` / `SET BAIL`.
- **The command line**: `-q -b -e -u -p -ch -r -r2 -i -o -t -m -m2 -n -s -z -pag -now -nod -autot
  -c -f -se`, matched by prefix as `isql` matches them (`-pas`, `-password`, ...); a database on the command line or none, with
  `CONNECT` or `CREATE DATABASE` in the script; input from `-i` or stdin.

A corpus proves what is in it. A script that uses something outside it may differ; a script that
shows a difference belongs in `tests/corpus/`.

## Not implemented

- **`SHOW ...`** (tables, procedures, `SHOW DATABASE`, ...). Only `SHOW VERSION` exists. `fbq`
  prints `fbq: SHOW is not implemented` to stderr and counts it as an error.
- **Metadata extraction**: `-x`, `-a`, `-ex(tract)`. `fbq` says so and exits 1.
- **`HELP`**, **`EDIT`**, **`BLOBDUMP`**, **`BLOBVIEW`**, `ADD`, `COPY`.
- **`SET EXEC_PATH_DISPLAY`**, **`SET PER_TABLE_STATS`**, **`SET WIRE_STATS`**,
  **`SET BULK_INSERT`**.
- **`SET STATS`** prints the same lines as `isql`, with figures read the same way, but two runs
  never print the same numbers, so this is checked by eye only.
- **Interactive use.** There is a `SQL>` / `CON>` prompt, and no line editing, no history, no
  Ctrl-C to cancel a running statement. `fbq` is meant for scripts.
- **`-tr(usted)`** is an unknown switch, as it is for `isql` on Linux; Windows was not tried.
- **The usage text** names `fbq`, lists its extra switches and leaves out the extraction ones.
- **`ISQL Version:`** (`-z`, `SHOW VERSION`) prints the *client library's* version. It is the
  same text when `isql` and the library come from one installation.
- Only Firebird 6 was tested; the output of `SET SQLDA_DISPLAY` and of schema-qualified names
  follows that version.

## Build

```sh
git clone --recurse-submodules <this repository>
cmake -B build && cmake --build build -j
```

Needs a C++20 compiler, CMake 3.20+, the Boost headers (no compiled Boost library) and a Firebird
client: headers in `/opt/firebird/include`, `libfbclient` in `/opt/firebird/lib`. Elsewhere:

```sh
cmake -B build -DFIREBIRD_INCLUDE_DIR=/usr/include -DFIREBIRD_LIB_DIR=/usr/lib/x86_64-linux-gnu
```

## Use

```sh
fbq [options] [<database>]
```

The options are `isql`'s (`fbq -?` lists them). The user and password come from `-u` / `-p` or
from `ISC_USER` / `ISC_PASSWORD`. Without `-i` the script is read from stdin.

`fbq` adds:

| option              | meaning                                                             |
|---------------------|---------------------------------------------------------------------|
| `-i <file>`, again  | several input files                                                 |
| `-- <file>...`      | more input files; everything after `--` is a file, so it goes last  |
| `-j <n>`            | run the input files `n` at a time                                   |
| `--out-ext <ext>`   | the stdout of `<file>` goes to `<file><ext>` instead of stdout      |
| `--client <lib>`    | client library to load (default `fbclient`)                         |
| `--cells`           | the cell protocol, see below; must be the first argument            |

### Several scripts: `-j`

```sh
fbq -q -j 4 localhost:/data/test.fdb -- tests/*.sql
```

Each script runs in its own session - its own attachment, transactions and `SET` state, as if
each had its own `isql` - on a pool of `n` worker threads. Each script's output is held in memory
and written when its turn comes, so stdout and stderr read exactly as if the scripts had run one
after another, whatever `n` is. With `--out-ext` each script's stdout goes to its own file;
stderr still comes in input order.

The exit code is 1 if any script's would have been.

What does not carry over from running them in sequence is anything the scripts do to each other
through the database: with `-j` they run at the same time, and a script that reads what another
one writes may see it or not. Scripts that are independent give the same output for every `n`.

### Speed

`tests/bench.sh` measures wall time for both tools. One set of results, Firebird 6 over TCP on
localhost, best of three runs, on a machine that was doing other work at the time - a comparison,
not a benchmark:

| case                                             |   isql |    fbq | fbq is |
|--------------------------------------------------|-------:|-------:|-------:|
| one script, 3000 short statements                | 3.29 s | 2.71 s |  1.22x |
| one fetch, 300 000 rows of 6 columns (36 MB)     | 1.53 s | 1.04 s |  1.47x |
| 8 scripts, one after another (`-j 1`)            | 7.97 s | 7.59 s |  1.05x |
| 8 scripts, `fbq -j 4` against `isql` in sequence | 7.97 s | 3.42 s |  2.33x |
| 8 scripts, `fbq -j 4` against 4 `isql` at a time | 3.07 s | 3.42 s |  0.90x |

Read honestly:

- **Short statements are bound by the server round trips**, which `fbq` makes in the same number
  as `isql` (a prepare and an execute per statement). On a quiet machine the two were within a
  few percent of each other.
- **Large fetches are faster** because `fbq` buffers its output and formats the common types
  without `printf`; about 1.5x to 1.7x across runs.
- **`-j` buys what running the scripts in parallel buys**: 2.2x to 3x over one after another
  here, with scripts whose time is mostly the server's. Starting several `isql` processes from
  the shell (`xargs -P`) is as fast; what `-j` adds is one process and output in a defined order.

### The cell protocol: `--cells`

`isql` per statement pays a process, an attach and an authentication handshake every time.
`fbq --cells` is one process and one attachment that answers many *cells*; a driving script talks
to it over a pipe. The output format here is deliberately plain, not `isql`'s.

```sh
fbq --cells [options] <database>
```

| option          | meaning                                              |
|-----------------|------------------------------------------------------|
| `-u <user>`     | user name (default `$ISC_USER`, then `SYSDBA`)       |
| `-p <password>` | password (default `$ISC_PASSWORD`, then `masterkey`) |
| `-c <charset>`  | connection character set                             |
| `-r <role>`     | role                                                 |
| `-s <text>`     | cell separator line (default the ASCII RS byte, 0x1e)|
| `-n <text>`     | how a NULL prints (default `<null>`)                 |
| `-d <text>`     | column separator (default `\|`)                      |
| `-l <library>`  | client library to load (default `fbclient`)          |

A cell ends at a line holding only the separator. The answer is written to stdout, closed by the
same separator line, and flushed - so the driver writes a cell and reads until the separator comes
back. A cell is **one statement** (no terminator) or a **directive**:

| directive              | effect                                                        |
|------------------------|---------------------------------------------------------------|
| `\commit`, `\rollback` | end the current transaction                                   |
| `\autocommit on\|off`  | commit after every statement (default `on`)                   |
| `\reconnect`           | a fresh attachment - all session state is gone                |
| `\describe on\|off`    | print a `# name:sqltype:scale:length` line before the rows    |
| `\quit`                | end the session                                               |

Rows print one per line, columns joined by the column separator. A statement that fails prints
`ERR` and then the server's message. With `-s --`:

```text
$ printf 'select id, n from t\n--\nselect 1/0 from rdb$database\n--\n' | fbq --cells -s -- localhost:/data/test.fdb
1|12.34
--
ERR
arithmetic exception, numeric overflow, or string truncation
-Integer divide by zero.  The code attempted to divide an integer value by an integer divisor of zero.
--
```

From bash, with the session held open across cells:

```sh
coproc FBQ { fbq --cells -s -- localhost:/data/test.fdb; }
ask() { printf '%s\n--\n' "$1" >&"${FBQ[1]}"
        while IFS= read -r line <&"${FBQ[0]}" && [ "$line" != "--" ]; do printf '%s\n' "$line"; done; }
ask 'select count(*) from t'
ask 'select current_timestamp from rdb$database'
```

A session is one attachment: a `SET` of the session, a context variable, a temporary table's rows
stay from one cell to the next. `\reconnect` is the reset. Values are rendered by fb-cpp's string
conversion (`DOUBLE PRECISION` with 17 significant digits, `FLOAT` with 9, a boolean as `true` /
`false`, a BLOB as `<?>`).

## Tests

```sh
tests/diff.sh                  # the differential test against isql; -v shows the known differences
tests/diff.sh 'types_*' blobs_text
tests/smoke.sh <database>      # a short --cells session against a scratch table
tests/bench.sh                 # isql against fbq, wall time
```

`tests/diff.sh` and `tests/bench.sh` create and drop scratch databases named `fbq_*.fdb` in
`$FBQ_TEST_DIR` (default `/tmp/fbhandson`), which the server must be able to write to. They use
`$ISQL` (default `/opt/firebird/bin/isql`), `ISC_USER` and `ISC_PASSWORD` (default `SYSDBA` /
`masterkey`).

## Source

| file                 | what                                                                |
|----------------------|---------------------------------------------------------------------|
| `src/main.cpp`       | the command line, the `-j` worker pool                              |
| `src/lexer.cpp`      | the statement splitter and the parser of `isql`'s own commands      |
| `src/session.cpp`    | a session: input, commands, connections, transactions, errors       |
| `src/statement.cpp`  | running one statement: prepare, plan, SQLDA display, fetch          |
| `src/format.cpp`     | column widths, headings and how each type prints                    |
| `src/output.h`       | buffered output channels that keep stdout and stderr in order       |
| `src/cells.cpp`      | the cell protocol                                                   |

## License

Mozilla Public License 2.0 - see [LICENSE](LICENSE). fb-cpp (`extern/fb-cpp`) is a separate project under its own license.
