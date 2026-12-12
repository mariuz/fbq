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

**Status: close to a replacement for scripts, young for everything else.** What is compatible is
what the differential test proves, no more; what is missing is listed under
[Not implemented](#not-implemented). Tested against Firebird 6 only.

## How compatible

`tests/diff.sh` runs every script of `tests/corpus/` through the real `isql` and through `fbq`,
each against a freshly created database, and compares stdout, stderr, the exit code, the way the
two streams interleave under `2>&1`, and the files written with `OUTPUT` - byte for byte.

At this commit, against Firebird 6.0 (build 2182): **175 scripts, 165 identical, 10 known
differences**. The ten are listed with their reasons in
[tests/known-diff.txt](tests/known-diff.txt):

| scripts | why they differ |
|--------:|-----------------|
| 5 | a bad command line switch prints the usage text, and `fbq`'s usage names `fbq` and its own switches |
| 3 | figures that are never the same twice: `SET STATS` (memory, time), `SET WIRE_STATS` and `SHOW WIRE_STATISTICS` (packets and bytes; `fbq` sends fewer); the layout matches |
| 1 | `SHOW DATABASE` prints the creation time of the database, and each tool gets its own scratch database |
| 1 | `SET BULK_INSERT` is not implemented |

What the 165 cover:

- **Result grids** for every data type: the integers and `INT128`, `NUMERIC`/`DECIMAL` scales,
  `FLOAT`, `DOUBLE PRECISION`, `DECFLOAT(16/34)`, `DATE`, `TIME`, `TIMESTAMP` with and without
  time zone, `BOOLEAN`, `CHAR`/`VARCHAR` in several character sets, `OCTETS`, BLOBs, arrays,
  `RDB$DB_KEY`; NULLs; column headings and aliases; page breaks (`-pag`); wide rows; empty and
  multiple result sets.
- **`SHOW`**, every form `isql` has: `TABLES` / `TABLE <name>`, `VIEWS` / `VIEW`, `INDEX` /
  `INDICES`, `PROCEDURES` / `PROCEDURE`, `FUNCTIONS` / `FUNCTION` (PSQL and legacy external ones),
  `TRIGGERS` / `TRIGGER`, `DOMAINS` / `DOMAIN`, `GENERATORS` / `SEQUENCES`, `EXCEPTIONS`,
  `ROLES` / `ROLE`, `GRANTS`, `CHECK`, `COLLATIONS`, `PACKAGES` / `PACKAGE`, `CONSTANTS`,
  `SCHEMAS`, `USERS`, `COMMENTS`, `DEPENDENCIES`, `SECCLASSES` (with `DETAIL`), `FILTERS`,
  `MAPPINGS`, `PUBLICATIONS`, `SYSTEM [<kind>]`, `SQL DIALECT`, `VERSION`, bare `SHOW`; names
  with and without a schema, quoted names, names outside ASCII, objects of the same name in two
  schemas, objects that do not exist, an empty database, no database. `SHOW DATABASE` matches
  line for line except the creation time (see the table above).
- **`HELP`** and `HELP SET`.
- **Metadata extraction**, `-x` / `-ex(tract)` / `-a`, with `-d`, `-o`, `-m`, `-s`: schemas,
  character sets, collations, sequences, domains and their constraints, tables (identity columns,
  computed columns, arrays, global temporary and external tables, SQL SECURITY), primary, unique
  and foreign keys, indexes (expression, partial, descending, inactive), views, exceptions,
  procedures, functions (PSQL and legacy external), packages, triggers (table, database, DDL),
  blob filters, CHECK constraints, roles, grants, mappings and comments.
- **`SET`**: `LIST`, `HEADING`, `COUNT`, `PLAN`, `PLANONLY`, `EXPLAIN`, `SQLDA_DISPLAY`,
  `AUTODDL`, `AUTOTERM`, `NAMES`, `BAIL`, `ECHO`, `WIDTH`, `TERM`, `BLOBDISPLAY` / `BLOB`,
  `MAXROWS`, `SQL DIALECT`, `WARNINGS`, `KEEP_TRAN_PARAMS`, `EXEC_PATH_DISPLAY`,
  `PER_TABLE_STATS`, and bare `SET` printing the settings.
- **Commands**: `COMMIT` / `ROLLBACK` (with `RETAIN`), `CONNECT`, `CREATE DATABASE`,
  `DROP DATABASE`, `INPUT` (nested), `OUTPUT`, `SHELL`, `EXIT`, `QUIT`, `EXPLAIN`, `BLOBDUMP`,
  `BLOBVIEW` and `EDIT` (with `EDITOR` set to a command that returns at once); DDL under
  `AUTODDL`; `EXECUTE BLOCK` and `EXECUTE PROCEDURE` output; statements the server handles itself
  (`SET TRANSACTION`, `SET ROLE`, `SET TIME ZONE`, `SET BIND`, `ALTER SESSION RESET`, ...).
- **The splitter**: terminators and `SET TERM`, `--` and `/* */` comments, quoted strings and
  identifiers, `q'{...}'` literals, CRLF input, a script that ends mid statement, mid string or
  mid comment.
- **Errors and warnings**: the text, the `At line N in file F` / `After line N` trailer, which
  stream each goes to, `-m` and `-m2`, exceptions raised in PSQL with their stack, failing
  `CONNECT`, a wrong password.
- **Exit codes**, including `-b` / `SET BAIL`.
- **The command line**: `-q -b -e -u -p -ch -r -r2 -i -o -t -m -m2 -n -s -z -pag -now -nod -autot
  -c -f -se -x -ex -a -d`, matched by prefix as `isql` matches them (`-pas`, `-password`, ...); a
  database on the command line or none, with `CONNECT` or `CREATE DATABASE` in the script; input
  from `-i` or stdin.

A corpus proves what is in it. A script that uses something outside it may differ; a script that
shows a difference belongs in `tests/corpus/`.

Things `isql` does that `fbq` copies because scripts see them:

- The list of options that a bare `SHOW` prints stays in `isql`'s output buffer and comes out
  with the next thing written to stdout - so *after* the `Command error: show` line on stderr.
- `SHOW DEPENDENCIES` names the type of an object from a table of 20 names, and `isql` reads past
  its end for the newer types. `fbq` prints what the installed `isql` prints there: `(null)` for
  the condition of a partial index, `DECIMAL` for a package constant.
- With `-x -s 1` on a dialect 3 database the dialect warning is printed twice.

## Not implemented

- **`SET BULK_INSERT`**, **`ADD`** and **`COPY`**. `fbq` prints
  `fbq: <command> is not implemented` to stderr and counts it as an error.
- **`EDIT`** without a file name edits the statements read from stdin so far, as in `isql`, but
  keeps them in memory and writes the temporary file when asked; `isql` appends to a file as it
  goes. The name of the temporary file (it shows in error trailers) is random in both.
- **`SHOW USERS`** was only run with the one attachment of the test and the users of the test
  server's security database.
- **Global mappings** (`CREATE GLOBAL MAPPING`) are queried as `isql` queries them, but the corpus
  has none: one would be written to the server's security database.
- **`SET STATS`**, **`SET WIRE_STATS`**, **`SHOW WIRE_STATISTICS`** print the same lines as
  `isql`, with figures read the same way, but never the same numbers, so this is checked by eye
  only.
- **Interactive use** is new and has no automated test: line editing and history when `fbq` is
  built with readline or libedit (found at configure time; a plain prompt otherwise), and Ctrl-C
  cancels the running statement and returns to the prompt (reading a script, it rolls back and
  ends, as in `isql`). With `-j` Ctrl-C ends the program.
- **`-tr(usted)`** is an unknown switch, as it is for `isql` on Linux; Windows was not tried.
- **The usage text** names `fbq` and lists its extra switches.
- **`ISQL Version:`** (`-z`, `SHOW VERSION`) prints the *client library's* version. It is the
  same text when `isql` and the library come from one installation.
- Only Firebird 6 was tested; `SHOW`, the extract and `SET SQLDA_DISPLAY` query and print
  schema-qualified names as that version does, and will not work against older servers.

## Build

```sh
git clone --recurse-submodules <this repository>
cmake -B build && cmake --build build -j
```

Needs a C++20 compiler, CMake 3.20+, the Boost headers (no compiled Boost library) and a Firebird
client: headers in `/opt/firebird/include`, `libfbclient` in `/opt/firebird/lib`. GNU readline or
libedit is used for line editing at a terminal when CMake finds one (`-DFBQ_LINE_EDITING=OFF`
leaves it out). Elsewhere:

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
| one script, 3000 short statements                | 1.81 s | 1.53 s |  1.19x |
| one fetch, 300 000 rows of 6 columns (36 MB)     | 1.08 s | 0.61 s |  1.76x |
| 8 scripts, one after another (`-j 1`)            | 6.59 s | 5.69 s |  1.16x |

Read honestly:

- **Short statements are bound by the server round trips.** `isql` makes two per statement (a
  prepare and an execute). `fbq` makes one for a plain `INSERT`, `UPDATE`, `DELETE` or `MERGE` -
  no `RETURNING`, no parameter, and no `SET` option that needs the prepared statement (`PLAN`,
  `COUNT`, `STATS`, ...) - by executing it immediately; everything else takes the same two. In
  the script above (a third inserts, a third selects, a third updates) that was worth about 5%
  on localhost: 1.53 s with it, 1.60 s without (`FBQ_FAST_DML=0` turns it off), with `isql`
  between 1.65 s and 1.81 s over the same runs. Over a real network the share of the round trips
  is larger.
- **Large fetches are faster** because `fbq` buffers its output and formats the common types
  without `printf`; about 1.5x to 1.8x across runs.
- **`-j` buys what running the scripts in parallel buys.** The parallel figures of this run are
  left out: single runs of `fbq -j 4` and of four `isql` under `xargs -P` took about 2.0 s and
  2.2 s, but one run of each came back in a fraction of a second, which is not believable and was
  not explained. Starting several `isql` processes from the shell is about as fast; what `-j`
  adds is one process and output in a defined order.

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
