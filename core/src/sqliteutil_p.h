#pragma once

#include "brain/result.h"

struct sqlite3;

// Things done on a raw SQLite handle. Internal to brain-core.
namespace brain::detail {

// Adds Brain's SQL functions to a connection. Returns an SQLite result code.
//   brain_fold(text)            Unicode case folding, for case-insensitive instr().
//   brain_has_word(text, term)  1 when `term` occurs in `text` as a whole word, else 0.
int registerSqlFunctions(sqlite3 *db);

// PRAGMA integrity_check. Error with SQLite's findings if the database is damaged.
Outcome integrityCheck(sqlite3 *db);

} // namespace brain::detail
