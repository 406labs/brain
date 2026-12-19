# Vendored SQLite

The official SQLite amalgamation, unmodified.

| | |
|---|---|
| Version | 3.55.0 (`SQLITE_SOURCE_ID` 2026-12-07 14:18:39 c63252be05c6…) |
| Download URL | https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip |
| Listed on | https://www.sqlite.org/download.html |
| Archive SHA3-256 (published) | `d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214` |
| Archive size | 3 076 745 bytes |
| Downloaded | 2026-12-18 |

The archive's SHA3-256 was checked against the value published on the download page before the files were copied here.

Files kept: `sqlite3.c`, `sqlite3.h`. Left out: `shell.c` (the `sqlite3` command line tool) and `sqlite3ext.h` (loadable extensions, which are compiled out).

SHA-256 of the vendored files, to detect local edits:

```
d16663a4682aed21b2e595c68d94758b94c1efba655636093cf18f12b4c1df5a  sqlite3.c
40f64c4288bb9ec835d5f8926bfcbb610e715af625d4041a4d82beaaa3945ed6  sqlite3.h
```

## Build options

Set in `CMakeLists.txt`:

- `SQLITE_ENABLE_FTS5`: keyword search.
- `SQLITE_THREADSAFE=1`: serialized mode. Brain still uses one connection per thread.
- `SQLITE_DQS=0`: double-quoted strings are identifiers only, so a quoting mistake is an error and not a silent string.
- `SQLITE_OMIT_LOAD_EXTENSION`: nothing can load code into the database connection.
- `SQLITE_DEFAULT_FOREIGN_KEYS=1`.
- `SQLITE_DEFAULT_FILE_PERMISSIONS=0600`: not in the Phase 1 spec. The database holds private notes, so new database files are readable by the owner only, like the 0700 data folder.

The library is compiled with warnings off; it is not our code.

## Updating

1. Download the new `sqlite-amalgamation-<version>.zip` from https://www.sqlite.org/download.html.
2. Check it: `openssl dgst -sha3-256 <zip>` must equal the hash on the download page.
3. Replace `sqlite3.c` and `sqlite3.h`, update the table and the SHA-256 lines above, and run the tests.
