#pragma once

#include "brain/result.h"

#include <vector>

struct sqlite3;

namespace brain::detail {

struct Migration
{
    int version;     // the user_version after this migration
    const char *sql; // constant SQL, run in one transaction
};

// PRAGMA application_id of a Brain database: "BRAN". Lets us refuse other SQLite files.
constexpr int kApplicationId = 0x4252414E;

// The built-in migrations, in order, starting at version 1.
const std::vector<Migration> &migrations();

// Applies every migration above the database's user_version. Each one runs in its own
// BEGIN IMMEDIATE transaction together with its user_version bump, so a failure or a crash leaves
// the previous version intact, and two processes opening a fresh database don't both migrate it.
Outcome applyMigrations(sqlite3 *db, const std::vector<Migration> &list);

} // namespace brain::detail
