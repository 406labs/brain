#include "migrations_p.h"

#include <QByteArray>

#include <sqlite3.h>

namespace brain::detail {

namespace {

// Schema v1. Nothing has shipped yet, so until Phase 1 is released this may still be edited in
// place; after that, every change is a new migration.
//
// memories.id is a TEXT primary key as the spec says, so memories_fts is keyed on the implicit
// rowid. VACUUM may renumber implicit rowids: rebuild the FTS index after any VACUUM.
const char kSchemaV1[] = R"sql(
CREATE TABLE memories(
  id TEXT PRIMARY KEY NOT NULL,
  rev INTEGER NOT NULL CHECK (rev >= 1),
  title TEXT NOT NULL,
  body TEXT NOT NULL,
  kind TEXT NOT NULL,
  area TEXT NOT NULL,
  sensitivity TEXT NOT NULL CHECK (sensitivity IN ('normal', 'private', 'sealed')),
  status TEXT NOT NULL CHECK (status IN ('active', 'archived', 'superseded')),
  origin TEXT NOT NULL CHECK (origin IN ('user', 'agent', 'import')),
  provenance TEXT NOT NULL CHECK (provenance IN ('user-confirmed', 'agent-asserted', 'imported')),
  source_agent TEXT,
  source_session TEXT,
  source_ref TEXT,
  source_hash TEXT,
  import_batch_id TEXT,
  content_hash TEXT NOT NULL,
  keywords TEXT NOT NULL DEFAULT '',
  valid_from TEXT,
  valid_until TEXT,
  last_confirmed_at TEXT,
  created_at TEXT NOT NULL,
  updated_at TEXT NOT NULL,
  supersedes_id TEXT REFERENCES memories(id)
);
CREATE INDEX memories_status_area ON memories(status, area);
CREATE INDEX memories_content_hash ON memories(content_hash);
CREATE INDEX memories_source_hash ON memories(source_hash);

CREATE TABLE revisions(
  memory_id TEXT NOT NULL REFERENCES memories(id),
  rev INTEGER NOT NULL,
  snapshot TEXT NOT NULL,
  changed_by TEXT NOT NULL,
  reason TEXT,
  at TEXT NOT NULL,
  PRIMARY KEY(memory_id, rev)
);

CREATE TABLE proposals(
  id TEXT PRIMARY KEY NOT NULL,
  action TEXT NOT NULL CHECK (action IN ('add', 'update', 'supersede', 'forget')),
  target_id TEXT,
  target_rev INTEGER,
  payload TEXT NOT NULL,
  content_hash TEXT,
  origin TEXT NOT NULL CHECK (origin IN ('user', 'agent', 'import')),
  source_agent TEXT,
  source_session TEXT,
  source_ref TEXT,
  source_hash TEXT,
  import_batch_id TEXT,
  flags TEXT NOT NULL DEFAULT '[]',
  status TEXT NOT NULL CHECK (status IN ('pending', 'accepted', 'rejected', 'conflict')),
  result_memory_id TEXT,
  created_at TEXT NOT NULL,
  decided_at TEXT,
  decided_reason TEXT
);
CREATE INDEX proposals_status_created ON proposals(status, created_at);
CREATE INDEX proposals_source_hash ON proposals(source_hash);

CREATE TABLE embeddings(
  memory_id TEXT NOT NULL REFERENCES memories(id),
  model_id TEXT NOT NULL,
  content_hash TEXT NOT NULL,
  vector BLOB NOT NULL,
  PRIMARY KEY(memory_id, model_id)
);

CREATE TABLE scope_rules(
  id INTEGER PRIMARY KEY,
  pattern TEXT NOT NULL UNIQUE,
  areas_allowed TEXT,
  areas_denied TEXT,
  allow_private INTEGER NOT NULL DEFAULT 0,
  priority INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE import_batches(
  id TEXT PRIMARY KEY NOT NULL,
  source TEXT NOT NULL,
  created_at TEXT NOT NULL,
  count INTEGER NOT NULL DEFAULT 0,
  rolled_back_at TEXT
);

CREATE TABLE settings(
  key TEXT PRIMARY KEY NOT NULL,
  value TEXT NOT NULL
);

CREATE VIRTUAL TABLE memories_fts USING fts5(
  title, body, keywords,
  content='memories', content_rowid='rowid',
  tokenize='unicode61 remove_diacritics 2'
);

CREATE TRIGGER memories_fts_insert AFTER INSERT ON memories BEGIN
  INSERT INTO memories_fts(rowid, title, body, keywords)
  VALUES (new.rowid, new.title, new.body, new.keywords);
END;
CREATE TRIGGER memories_fts_delete AFTER DELETE ON memories BEGIN
  INSERT INTO memories_fts(memories_fts, rowid, title, body, keywords)
  VALUES ('delete', old.rowid, old.title, old.body, old.keywords);
END;
CREATE TRIGGER memories_fts_update AFTER UPDATE OF title, body, keywords ON memories BEGIN
  INSERT INTO memories_fts(memories_fts, rowid, title, body, keywords)
  VALUES ('delete', old.rowid, old.title, old.body, old.keywords);
  INSERT INTO memories_fts(rowid, title, body, keywords)
  VALUES (new.rowid, new.title, new.body, new.keywords);
END;

-- A fresh database starts with one scope rule: the home folder itself (not its subfolders)
-- may see every area, private ones included. '~' is expanded when rules are matched and
-- '*' in areas_allowed means every area. Seeded here so it happens exactly once.
INSERT INTO scope_rules(pattern, areas_allowed, areas_denied, allow_private, priority)
VALUES ('~', '*', NULL, 1, 0);

PRAGMA application_id = 1112686926;
)sql";

static_assert(kApplicationId == 1112686926, "keep the PRAGMA above in step with kApplicationId");

Outcome failure(sqlite3 *db, int rc, const QString &what)
{
    const QString detail = QString::fromUtf8(sqlite3_errmsg(db));
    const int primary = rc & 0xff;
    if (primary == SQLITE_BUSY || primary == SQLITE_LOCKED)
        return Outcome::busy(QStringLiteral("%1: the database is busy").arg(what));
    return Outcome::error(QStringLiteral("%1: %2").arg(what, detail));
}

int readUserVersion(sqlite3 *db, int *version)
{
    sqlite3_stmt *stmt = nullptr;
    int rc = sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &stmt, nullptr);
    if (rc != SQLITE_OK)
        return rc;
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *version = sqlite3_column_int(stmt, 0);
        rc = SQLITE_OK;
    }
    sqlite3_finalize(stmt);
    return rc;
}

} // namespace

const std::vector<Migration> &migrations()
{
    static const std::vector<Migration> list = {
        {1, kSchemaV1},
    };
    return list;
}

Outcome applyMigrations(sqlite3 *db, const std::vector<Migration> &list)
{
    for (const Migration &migration : list) {
        int version = 0;
        int rc = readUserVersion(db, &version);
        if (rc != SQLITE_OK)
            return failure(db, rc, QStringLiteral("cannot read the schema version"));
        if (version >= migration.version)
            continue;

        rc = sqlite3_exec(db, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
        if (rc != SQLITE_OK)
            return failure(db, rc, QStringLiteral("cannot start migration %1").arg(migration.version));

        // Look again under the write lock: another process may have migrated while we waited.
        rc = readUserVersion(db, &version);
        if (rc == SQLITE_OK && version >= migration.version) {
            sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr);
            continue;
        }
        if (rc == SQLITE_OK && version != migration.version - 1) {
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            return Outcome::error(QStringLiteral("cannot migrate from schema version %1 to %2")
                                      .arg(version)
                                      .arg(migration.version));
        }

        if (rc == SQLITE_OK)
            rc = sqlite3_exec(db, migration.sql, nullptr, nullptr, nullptr);
        if (rc == SQLITE_OK) {
            const QByteArray bump = "PRAGMA user_version = " + QByteArray::number(migration.version);
            rc = sqlite3_exec(db, bump.constData(), nullptr, nullptr, nullptr);
        }
        if (rc == SQLITE_OK)
            rc = sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr);

        if (rc != SQLITE_OK) {
            const Outcome failed = failure(db, rc, QStringLiteral("migration to schema version %1 failed")
                                                       .arg(migration.version));
            if (!sqlite3_get_autocommit(db))
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            return failed;
        }
    }
    return Outcome::success();
}

} // namespace brain::detail
