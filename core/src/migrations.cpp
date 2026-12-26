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
        {2, R"sql(
CREATE TABLE learning_turns(
  id INTEGER PRIMARY KEY, session TEXT NOT NULL, turn TEXT NOT NULL,
  project TEXT NOT NULL, question TEXT NOT NULL, answer TEXT, touched INTEGER NOT NULL,
  UNIQUE(session, turn)
);
CREATE TABLE learning_seen(digest TEXT PRIMARY KEY NOT NULL, processed INTEGER NOT NULL);
CREATE TABLE learning_runs(
  id INTEGER PRIMARY KEY, started INTEGER NOT NULL, resets INTEGER NOT NULL,
  before_pct REAL NOT NULL, charge REAL NOT NULL, state TEXT NOT NULL,
  saved INTEGER DEFAULT 0, pending INTEGER DEFAULT 0, duplicates INTEGER DEFAULT 0,
  batch TEXT
);
)sql"},
        {3, R"sql(
ALTER TABLE learning_turns RENAME TO codex_turns;
CREATE TABLE learning_turns(
  id INTEGER PRIMARY KEY, session TEXT NOT NULL, turn TEXT NOT NULL,
  project TEXT NOT NULL, question TEXT NOT NULL, answer TEXT, touched INTEGER NOT NULL,
  provider TEXT NOT NULL CHECK(provider IN ('codex','claude')),
  UNIQUE(provider, session, turn)
);
INSERT INTO learning_turns SELECT *, 'codex' FROM codex_turns;
DROP TABLE codex_turns;
ALTER TABLE learning_runs ADD COLUMN provider TEXT NOT NULL DEFAULT 'codex' CHECK(provider IN ('codex','claude'));
CREATE INDEX learning_runs_provider ON learning_runs(provider,started);
ALTER TABLE learning_runs ADD COLUMN tokens INTEGER NOT NULL DEFAULT 0;
UPDATE learning_runs SET tokens=coalesce((SELECT coalesce(json_extract(value,'$.input_tokens'),0)
    + coalesce(json_extract(value,'$.output_tokens'),0) FROM settings WHERE key='usage/'||learning_runs.id AND json_valid(value)),0);
)sql"},
        {4, R"sql(
-- Provider ids are validated by the registry. Preserve existing turn and usage identities.
ALTER TABLE learning_turns RENAME TO old_turns;
CREATE TABLE learning_turns(
  id INTEGER PRIMARY KEY, session TEXT NOT NULL, turn TEXT NOT NULL,
  project TEXT NOT NULL, question TEXT NOT NULL, answer TEXT, touched INTEGER NOT NULL,
  provider TEXT NOT NULL CHECK(length(provider)>0),
  UNIQUE(provider, session, turn)
);
INSERT INTO learning_turns SELECT * FROM old_turns;
DROP TABLE old_turns;
ALTER TABLE learning_runs RENAME TO old_runs;
CREATE TABLE learning_runs(
  id INTEGER PRIMARY KEY, started INTEGER NOT NULL, resets INTEGER NOT NULL,
  before_pct REAL NOT NULL, charge REAL NOT NULL, state TEXT NOT NULL,
  saved INTEGER DEFAULT 0, pending INTEGER DEFAULT 0, duplicates INTEGER DEFAULT 0,
  batch TEXT, provider TEXT NOT NULL CHECK(length(provider)>0), tokens INTEGER NOT NULL DEFAULT 0
);
INSERT INTO learning_runs SELECT * FROM old_runs;
DROP TABLE old_runs;
CREATE INDEX learning_runs_provider ON learning_runs(provider,started);
)sql"},
        {5, R"sql(
CREATE TABLE documents(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  memory_id TEXT NOT NULL REFERENCES memories(id),
  digest TEXT NOT NULL, bytes BLOB NOT NULL, partial INTEGER NOT NULL,
  UNIQUE(memory_id, digest)
);
-- Keep file text out of agent search, embedding inputs and memory history.
CREATE VIRTUAL TABLE document_text USING fts5(name, content, tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER document_remove AFTER DELETE ON documents BEGIN
  DELETE FROM document_text WHERE rowid=old.id;
END;
)sql"},
        {6, R"sql(
-- Desktop notifications announce only suggestions that arrive after this point.
INSERT OR IGNORE INTO settings(key, value)
SELECT 'notify/cursor', CAST(max(rowid) AS TEXT) FROM proposals HAVING count(*) > 0;
)sql"},
        {7, R"sql(
-- Recall statistics keep counts only: no prompts, excerpts or session ids.
CREATE TABLE recall_counts(
  memory_id TEXT NOT NULL REFERENCES memories(id) ON DELETE CASCADE,
  agent TEXT NOT NULL, trigger TEXT NOT NULL CHECK(trigger IN ('session','prompt','explicit')),
  count INTEGER NOT NULL, first_at INTEGER NOT NULL, last_at INTEGER NOT NULL,
  PRIMARY KEY(memory_id, agent, trigger)
) WITHOUT ROWID;
CREATE TABLE recall_days(
  day TEXT NOT NULL, agent TEXT NOT NULL, trigger TEXT NOT NULL CHECK(trigger IN ('session','prompt','explicit')),
  events INTEGER NOT NULL, with_hits INTEGER NOT NULL, hits INTEGER NOT NULL,
  PRIMARY KEY(day, agent, trigger)
) WITHOUT ROWID;
)sql"},
        {8, R"sql(
-- How much text each kind of recall put into an agent's context. Days before this stay 0.
ALTER TABLE recall_days ADD COLUMN bytes INTEGER NOT NULL DEFAULT 0;
-- What the learning model said about saved notes: a pair of notes it compared, or one note a chat
-- contradicted (no other_id). The hashes tie a row to the text it judged, so an edit invalidates it.
CREATE TABLE note_checks(
  id INTEGER PRIMARY KEY,
  note_id TEXT NOT NULL REFERENCES memories(id) ON DELETE CASCADE, note_hash TEXT NOT NULL,
  other_id TEXT REFERENCES memories(id) ON DELETE CASCADE, other_hash TEXT NOT NULL DEFAULT '',
  verdict TEXT NOT NULL CHECK(verdict IN ('fine','conflict','outdated','duplicate')),
  stale_id TEXT NOT NULL DEFAULT '', reason TEXT NOT NULL DEFAULT '',
  quote TEXT NOT NULL DEFAULT '', other_quote TEXT NOT NULL DEFAULT '',
  agent TEXT NOT NULL, state TEXT NOT NULL CHECK(state IN ('unread','suspected','doubtful','open','settled')),
  attempts INTEGER NOT NULL DEFAULT 0, checked_at INTEGER NOT NULL
);
CREATE UNIQUE INDEX note_checks_pair ON note_checks(note_id, coalesce(other_id, ''));
CREATE INDEX note_checks_other ON note_checks(other_id);
)sql"},
        {9, R"sql(
-- What an agent recommends for a finding: 'keep', or the id of the note to archive. It only advises,
-- and only on the two revisions it read. Agents name a finding by its id, so AUTOINCREMENT keeps a
-- deleted finding's id from going to another one. Adding that takes a new table.
CREATE TABLE note_checks_new(
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  note_id TEXT NOT NULL REFERENCES memories(id) ON DELETE CASCADE, note_hash TEXT NOT NULL,
  other_id TEXT REFERENCES memories(id) ON DELETE CASCADE, other_hash TEXT NOT NULL DEFAULT '',
  verdict TEXT NOT NULL CHECK(verdict IN ('fine','conflict','outdated','duplicate')),
  stale_id TEXT NOT NULL DEFAULT '', reason TEXT NOT NULL DEFAULT '',
  quote TEXT NOT NULL DEFAULT '', other_quote TEXT NOT NULL DEFAULT '',
  agent TEXT NOT NULL, state TEXT NOT NULL CHECK(state IN ('unread','suspected','doubtful','open','settled')),
  attempts INTEGER NOT NULL DEFAULT 0, checked_at INTEGER NOT NULL,
  advice TEXT NOT NULL DEFAULT '', advice_why TEXT NOT NULL DEFAULT '', advice_agent TEXT NOT NULL DEFAULT '',
  advice_rev INTEGER NOT NULL DEFAULT 0, advice_other_rev INTEGER NOT NULL DEFAULT 0
);
INSERT INTO note_checks_new(id,note_id,note_hash,other_id,other_hash,verdict,stale_id,reason,quote,other_quote,agent,state,attempts,checked_at)
SELECT id,note_id,note_hash,other_id,other_hash,verdict,stale_id,reason,quote,other_quote,agent,state,attempts,checked_at FROM note_checks;
DROP TABLE note_checks;
ALTER TABLE note_checks_new RENAME TO note_checks;
CREATE UNIQUE INDEX note_checks_pair ON note_checks(note_id, coalesce(other_id, ''));
CREATE INDEX note_checks_other ON note_checks(other_id);
)sql"},
        {10, R"sql(
-- 'agent': another agent's message or a status report started the turn, in a thread an agent runs.
ALTER TABLE learning_turns ADD COLUMN source TEXT NOT NULL DEFAULT 'user' CHECK(source IN ('user','agent'));
)sql"},
        {11, R"sql(
-- An agent's pick for a suggestion shown beside a similar saved note. It counts only while the note
-- keeps the revision the agent read; a suggestion's own text never changes.
CREATE TABLE similar_advice(
  proposal_id TEXT NOT NULL REFERENCES proposals(id),
  memory_id TEXT NOT NULL REFERENCES memories(id),
  memory_rev INTEGER NOT NULL,
  choice TEXT NOT NULL CHECK(choice IN ('replace','both','dismiss')),
  why TEXT NOT NULL,
  agent TEXT NOT NULL,
  PRIMARY KEY(proposal_id, memory_id)
);
)sql"},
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
