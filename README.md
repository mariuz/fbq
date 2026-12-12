# fbq

A persistent statement runner for [Firebird](https://firebirdsql.org), written in C++20 on
[fb-cpp](https://github.com/asfernandes/fb-cpp).

`isql` is the natural way to script Firebird, and a script that asks many small questions pays for
it on every one: a process, an attach and an authentication handshake per statement. `fbq` is one
process and one attachment that answers many *cells*; a driving script talks to it over a pipe.

It was written to speed up a differential test suite (the same statements asked of two servers,
tens of thousands of times). Measured on that suite's machine, one trivial `SELECT` per cell,
Firebird 6 over TCP on localhost:

| how the cell is asked                        | ms per cell |
|----------------------------------------------|------------:|
| a fresh `isql` per cell                      |        ~90  |
| one `isql` session, cells piped into it      |      3 - 9  |
| **`fbq`, one session**                       |   **~3.7**  |

The numbers were taken on a busy 8-core box and are a comparison, not a benchmark. The attach is
the cost, not the network: an embedded connection (a bare file path) saved about half a
millisecond more.

**Status: a first version.** It runs statements and prints rows; it is not a replacement for
`isql`. See [Not yet](#not-yet).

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
fbq [options] <database>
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

A bare file path as the database connects embedded, when the client library can load the engine.

### The protocol

`fbq` reads **cells** from stdin. A cell ends at a line holding only the separator. The answer is
written to stdout, closed by the same separator line, and flushed - so the driver writes a cell and
reads until the separator comes back.

A cell is **one statement** (no terminator) or a **directive**:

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
$ printf 'select id, n from t\n--\nselect 1/0 from rdb$database\n--\n' | fbq -s -- localhost:/data/test.fdb
1|12.34
--
ERR
arithmetic exception, numeric overflow, or string truncation
-Integer divide by zero.  The code attempted to divide an integer value by an integer divisor of zero.
--
```

From bash, with the session held open across cells:

```sh
coproc FBQ { fbq -s -- localhost:/data/test.fdb; }
ask() { printf '%s\n--\n' "$1" >&"${FBQ[1]}"
        while IFS= read -r line <&"${FBQ[0]}" && [ "$line" != "--" ]; do printf '%s\n' "$line"; done; }
ask 'select count(*) from t'
ask 'select current_timestamp from rdb$database'
```

### What a session is not

A session is one attachment, where a fresh `isql` per statement was a new one every time. State
that a statement leaves behind stays: a `SET` of the session (time zone, role, bind, decfloat), a
context variable, a temporary table's rows. `\reconnect` is the reset. With autocommit on, each
statement has its own transaction and a failed one is rolled back.

## How values print

Values are rendered on the client, by fb-cpp's string conversion, so the same value prints the
same text whichever server sent it. `DOUBLE PRECISION` prints with 17 significant digits and
`FLOAT` with 9 (enough to tell any two apart), a boolean as `true` / `false`. A BLOB prints as
`<?>` for now.

## Not yet

- **`isql`-compatible output.** The format here is deliberately plain. Scripts that compare
  against recorded `isql` text cannot switch without a formatter that reproduces it.
- **Scripts.** A cell is one statement; there is no statement splitter, no `SET TERM`, no
  `isql` commands (`SHOW`, `SET LIST`, `INPUT`, ...).
- **Parameters**, BLOB contents, the plan, rows-affected counts, statistics.

## Tests

`tests/smoke.sh <database>` runs a short session against a scratch table and checks the output.
