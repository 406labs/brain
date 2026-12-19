# Phase 1 spec: core library and CLI

This turns `docs/plan.md` §§3–7 into concrete decisions for Phase 1. Where this file and the plan differ, this file wins for Phase 1 and says why.

Out of scope for Phase 1: embeddings and llama.cpp, hooks, `install`, import, the window. Leave clean seams for them (see "Seams").

## Build

- Top-level `CMakeLists.txt` adds `third_party/sqlite`, `core`, `cli`, `tests`. `include(CTest)`.
- `third_party/sqlite`: the official SQLite amalgamation (`sqlite3.c`, `sqlite3.h`, a recent 3.5x release from sqlite.org; record the version and download URL in `third_party/sqlite/README.md`). Static library `brain-sqlite` with `SQLITE_ENABLE_FTS5`, `SQLITE_THREADSAFE=1`, `SQLITE_DQS=0`, `SQLITE_OMIT_LOAD_EXTENSION`, `SQLITE_DEFAULT_FOREIGN_KEYS=1`. Compile it with warnings off.
- `core`: static library `brain-core`, links `Qt6::Core` and `brain-sqlite`. Public headers under `core/include/brain/`. Namespace `brain`.
- `cli`: executable `brain`, links `brain-core`. `QCoreApplication` only.
- `tests`: Qt Test executables (`Qt6::Test`), one per area, registered with `add_test`. Warnings: `-Wall -Wextra` on our code, no warnings left in a clean build.

## Paths

`brain::Paths`: `dataDir()`, `cacheDir()`, `databasePath()` (`<data>/brain.db`), `backupsDir()`. `BRAIN_DATA_DIR` / `BRAIN_CACHE_DIR` override; otherwise `QStandardPaths` with application name `Brain` (no organisation folder). Directories are created on first write, with permissions 0700.

## Database

`brain::Database`: opens one connection. Options: `ReadWrite` (creates and migrates) or `ReadOnly` (never creates, never migrates, fails clearly if the schema is older than it understands), and a busy timeout in ms (default 3000). Read-write connections set `journal_mode=WAL`, `synchronous=NORMAL`, `foreign_keys=ON`. Thin RAII statement wrapper; every statement is prepared with bound parameters. No string-built SQL from user input, ever.

Migrations: `PRAGMA user_version`, SQL embedded in the library, each migration in one transaction. Opening a database with a newer `user_version` than the code knows fails with a clear message and does not modify it.

### Schema v1

```sql
memories(
  id TEXT PRIMARY KEY,            -- 'm_' + 8 chars of lowercase base32, random
  rev INTEGER NOT NULL,           -- starts at 1, +1 on every change
  title TEXT NOT NULL, body TEXT NOT NULL,
  kind TEXT NOT NULL,             -- fact|preference|decision|procedure|person|event|reference
  area TEXT NOT NULL,             -- lowercase path, segments [a-z0-9._-]+ joined by '/'
  sensitivity TEXT NOT NULL,      -- normal|private|sealed
  status TEXT NOT NULL,           -- active|archived|superseded
  origin TEXT NOT NULL,           -- user|agent|import
  provenance TEXT NOT NULL,       -- user-confirmed|agent-asserted|imported
  source_agent TEXT, source_session TEXT, source_ref TEXT, source_hash TEXT,
  import_batch_id TEXT,
  content_hash TEXT NOT NULL,
  keywords TEXT NOT NULL DEFAULT '',
  valid_from TEXT, valid_until TEXT, last_confirmed_at TEXT,
  created_at TEXT NOT NULL, updated_at TEXT NOT NULL,
  supersedes_id TEXT REFERENCES memories(id)
)
revisions(memory_id, rev, snapshot TEXT /*JSON of the whole row*/, changed_by, reason, at, PRIMARY KEY(memory_id, rev))
proposals(
  id TEXT PRIMARY KEY,            -- 'p_' + 8 chars
  action TEXT NOT NULL,           -- add|update|supersede|forget
  target_id TEXT, target_rev INTEGER,   -- NULL for add
  payload TEXT NOT NULL,          -- JSON: the fields to create or change
  content_hash TEXT,              -- of the proposed title+body, for add/supersede/update-with-text
  origin TEXT NOT NULL, source_agent TEXT, source_session TEXT, source_ref TEXT, source_hash TEXT,
  import_batch_id TEXT,
  flags TEXT NOT NULL DEFAULT '[]',     -- JSON array: instruction-like, similar:<id>, ...
  status TEXT NOT NULL,           -- pending|accepted|rejected|conflict
  result_memory_id TEXT,          -- set on accept
  created_at TEXT NOT NULL, decided_at TEXT, decided_reason TEXT
)
embeddings(memory_id, model_id, content_hash, vector BLOB, PRIMARY KEY(memory_id, model_id))  -- unused in Phase 1
scope_rules(id INTEGER PRIMARY KEY, pattern TEXT NOT NULL UNIQUE, areas_allowed TEXT, areas_denied TEXT, allow_private INTEGER NOT NULL DEFAULT 0, priority INTEGER NOT NULL DEFAULT 0)
import_batches(id TEXT PRIMARY KEY, source, created_at, count, rolled_back_at)                 -- unused in Phase 1
settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)
memories_fts  -- FTS5(title, body, keywords), external content = memories, tokenize='unicode61 remove_diacritics 2', kept in sync by triggers
```

Indexes on `memories(status, area)`, `memories(content_hash)`, `proposals(status, created_at)`, `proposals(source_hash)`, `memories(source_hash)`.

**Difference from the plan:** the plan put inbox items in `memories` with `status = inbox`. Phase 1 uses a separate `proposals` table instead, because agents can also propose updates, supersedes and archives of existing memories, and those can't be represented as a memory row. A memory only exists once a proposal is accepted or the user creates it directly.

Times are ISO 8601 UTC with seconds (`2026-12-18T14:03:22Z`). The core takes a clock so tests can fix the time.

`content_hash` = SHA-256 hex of `normalise(title) + "\n" + normalise(body)`, where normalise = Unicode NFC, trimmed, runs of whitespace collapsed to one space, case-folded.

## Store

`brain::Store` on top of a read-write `Database`.

- **Actors.** `Actor{ kind: User|Agent|Import, agent, session, ref }`. Only `User` may change `memories` directly. Agents and imports create proposals.
- **User operations** (used by the window later and by `brain inbox accept`): `create`, `update(id, expectedRev, patch, reason)`, `supersede(id, expectedRev, draft)`, `archive(id, expectedRev)`, `restore`. Each runs in one `BEGIN IMMEDIATE` transaction, bumps `rev`, writes a `revisions` row with the full snapshot, and fails with a `Conflict` result if `expectedRev` is not the current rev. `supersede` creates the new memory, sets its `supersedes_id`, and marks the old one `superseded`, all in the same transaction. Nothing is ever deleted.
- **Proposals:** `propose(action, target, targetRev, payload, actor)` → validates, runs the secret filter, computes flags, stores `pending`.
  - `add` and `supersede` are rejected as exact duplicates when the `content_hash` equals an **active** memory's or a **pending** proposal's. The error names the existing id.
  - `update/supersede/forget` need an existing, non-archived target; `targetRev` defaults to the current rev at proposal time.
- **Deciding:** `accept(proposalId, optional edits)` applies the proposal through the user operations in one transaction. If the target's rev moved since the proposal was made, the proposal becomes `conflict` and nothing changes. `reject(proposalId, reason)`. Accepting sets provenance `agent-asserted` (or `imported`), or `user-confirmed` if the user edited the text while accepting.
- **Validation:** kind, sensitivity and status are closed sets; area matches the grammar above; title 1–200 chars (if absent on `add`, derive it from the first line of the body, max 80 chars); body 1–20 000 chars.
- **Default sensitivity:** if not given, `private` when the area is at or under one of the areas in `settings.private_areas` (default `health,money,people`), else `normal`. An agent proposal can never set `sealed`, and can't lower the sensitivity of an existing memory.
- **Flags on proposals** (advice for the reviewer, never a block):
  - `instruction-like` when the text reads as an instruction to an agent, in English or Spanish (imperatives such as "always", "never", "ignore", "run", "siempre", "nunca", "ignora", "ejecuta" at the start of a sentence; mentions of system prompts or tools; shell commands; URLs),
  - `similar:<id>` when the keyword search finds an active memory in the same area sharing most significant terms.

## Secret filter

`brain::SecretFilter::check(text)` → ok, or a reason naming the kind of secret (never echoing it). Covers: Slack tokens (`xox[abcdeprs]-`), GitHub (`ghp_`, `gho_`, `ghu_`, `ghs_`, `github_pat_`), AWS access key ids (`AKIA`/`ASIA` + 16) and secret-key assignments, OpenAI (`sk-`…), Anthropic (`sk-ant-`), Google API keys (`AIza`), JWTs, PEM private-key blocks, `password=`/`token=`/`secret=` style assignments with a non-trivial value, and any token of 32+ characters with high Shannon entropy that mixes character classes. Must not flag ordinary prose, UUIDs, git SHAs, memory ids, or URLs without credentials. Runs on title, body and keywords for every create, update, proposal and (later) import.

## Scopes

`brain::Scopes`:
- `resolve(folder)` → canonical folder (symlinks resolved). If the folder is inside a git worktree, map it to the main checkout by reading the `.git` file and `commondir` directly. **Do not spawn `git`**; this runs on every prompt.
- Rules: glob patterns on the canonical path with `*` and `**`, `~` expanded. All matching rules apply; a more specific pattern (longer literal prefix, then higher `priority`) wins conflicts; a deny always beats an allow at the same specificity or broader. `<repo>` in an area is replaced by the repository's folder name.
- Result: `ScopeDecision{ allowedAreas, deniedAreas, allowPrivate }`. An area is allowed when it is at or under an allowed area and not at or under a denied one.
- No matching rule → `allowedAreas = {prefs, general}`, `allowPrivate = false`.
- A fresh database gets one rule: the home folder itself (not its subfolders) allows every area with `allow_private = 1`.

## Search (keyword part; built ready for vectors)

`brain::Search::run(SearchRequest)` on a read-only or read-write `Database`.

`SearchRequest{ query, scope: ScopeDecision or "everything", areaFilter (optional prefix), includePrivate, includeSealed (window only; the CLI never sets it), mode: Explicit|Injection, limit, now }`.

1. **Filter first, in SQL:** `status = 'active'`, the validity window contains `now`, sensitivity (`normal`; plus `private` only if `includePrivate && scope.allowPrivate`; plus `sealed` only if `includeSealed`), area allowed by the scope and the area filter. Every candidate from every retriever comes from this set.
2. **Keyword retriever:** split the query into terms with the same rules as the tokenizer, drop common English and Spanish words (retain them for deliberate stopword-only explicit searches), quote every term as an FTS5 string (doubling `"`), join with `OR`, rank by `bm25` with title and keywords weighted above body. For explicit searches with four or more substantive terms, prefer matches on at least two distinct terms when available. One-word keyword hits then need independent identifier or vector evidence. User text never reaches FTS5 unquoted. A query with no usable terms returns nothing; it must not throw.
3. **Exact-identifier retriever:** terms that look like identifiers (contain a digit, or one of `-_./:#@`, or are all-caps, or are 3 characters or fewer and not stopwords) are matched as case-insensitive substrings on title, body and keywords with a parameterised `instr`. These hits count as strong keyword evidence regardless of BM25.
4. **Vector retriever:** an interface `Embedder` (`embed(text, deadline) → optional<vector<float>>`, `modelId()`), and a brute-force cosine over `embeddings` rows whose `content_hash` still matches the memory. In Phase 1 no embedder is installed, so this returns nothing. Write and test it with a fake embedder.
5. **Gate, then fuse:** a candidate is eligible if it has an exact-identifier hit, or `bm25` better than `threshold.bm25[mode]`, or cosine ≥ `threshold.cosine[mode]`. Order eligible candidates by reciprocal rank fusion (k = 60) across the retrievers that returned them, exact hits first on ties. Thresholds live in one `SearchTuning` struct with defaults that are explicitly provisional; Injection is stricter than Explicit.
6. `SearchResult{ id, rev, title, snippet (≈200 chars around the best match, plain text), area, kind, sensitivity, provenance, lastConfirmedAt, updatedAt, evidence{bm25, exact, matchedTerms, cosine} }`.

## Backup and export

- `brain::Backup::create()` uses the SQLite online backup API into `<data>/backups/brain-<UTC timestamp>.db`, verifies it with `PRAGMA integrity_check`, and keeps the newest 10.
- `brain::Exporter::toMarkdown(dir)` writes one file per memory at `<dir>/<area>/<id>-<slug>.md` with YAML frontmatter (every column except vectors) and the body. It includes archived and superseded memories, and private and sealed ones (this is the user's own escape hatch). It refuses to write into a non-empty directory unless forced.

## CLI

`brain <command> [options]`. Plain compact text by default, `--json` on every command that prints data. Errors go to stderr. Exit codes: 0 ok, 1 error, 2 usage, 3 rejected (secret, duplicate, validation), 4 conflict (stale rev). `brain --help` and `brain <command> --help` are short and accurate. `--version`.

Agent-facing commands (these create proposals, never direct changes):

```
brain search <query…> [--area A] [--private] [--limit N] [--cwd DIR] [--json]
brain get <id> [--json]                 # sealed: "not found"; private: only if the scope of --cwd allows private
brain add <text…> --area A [--kind K] [--title T] [--keywords "a,b"] [--private]
brain update <id> [--text …] [--title …] [--area …] [--kind …] [--keywords …] [--reason …] [--rev N]
brain supersede <id> <text…> [--title …] [--reason …]
brain forget <id> [--reason …]
```

- `search` and `get` use the scope of `--cwd` (default: the current directory). They never return sealed memories.
- Text can also come from stdin with `-`.
- Agent identity for the write commands: `--agent NAME` and `--session ID`, else `BRAIN_AGENT` / `BRAIN_SESSION`, else auto-detected (`CLAUDECODE=1` → `claude`; the Codex equivalent is filled in from the Phase 0 spike), else `cli`.
- `add` prints the proposal id, its flags, and "waiting for approval in the inbox". Agents must not be told the memory is saved.

User/admin commands (a different prefix, so an agent allowlist never covers them):

```
brain inbox list [--area A] [--agent X] [--json]
brain inbox show <proposal-id>
brain inbox accept <proposal-id…> | --all [--area A] [--agent X]
brain inbox reject <proposal-id…> [--reason …]
brain user add <text…> --area A [...]        # direct, provenance user-confirmed
brain user update|supersede|archive|restore <id> ...
brain user history <id>                      # revisions
brain scope list | add <pattern> --allow a,b [--deny c] [--allow-private] | remove <id> | test <dir>
brain backup
brain export --markdown <dir> [--force]
brain reindex                                # rebuild the FTS index; vectors later
brain doctor                                 # paths, schema version, counts, integrity check, FTS5 available
```

## Seams for later phases

- `Embedder` interface and the vector retriever exist and are tested with a fake.
- `Database` has a `ReadOnly` mode that never writes. Phase 2 hooks depend on it.
- `Store::propose` accepts `Actor::Import`, `source_hash` and `import_batch_id`.
- The CLI's command table makes adding `hook`, `install` and `import` a matter of adding entries.

## Tests (minimum)

- Migrations: fresh database, reopen, newer-version refusal, read-only open of a missing file.
- Store: every user operation, rev conflicts, revisions content, supersede atomicity, validation, default sensitivity, agent limits (no `sealed`, no lowering sensitivity).
- Proposals: all four actions, duplicate rejection against active and pending, conflict on moved rev, accept with edits, flags in English and Spanish.
- Concurrency: several writers on separate connections (threads or processes) hammering the same memory and creating proposals at once; no lost updates, no duplicate ids, no `SQLITE_BUSY` surfacing as data loss.
- Secret filter: a table of positives and negatives (including UUIDs, SHAs, prose in Spanish).
- Search: filter-first (a private or out-of-scope memory never appears even when it's the best match), FTS syntax characters in queries (`"`, `*`, `(`, `:`, `-`, `NEAR`, `AND`), identifiers such as `PIVN-899`, `C++`, `a.b/c`, diacritics (`poliza` finds `póliza`), stopword-only queries, the gate, RRF ordering, the fake-embedder path including stale `content_hash`.
- Scopes: precedence, deny wins, inheritance, `<repo>`, worktree mapping (build a real worktree layout in a temp dir by hand or with `git`), unknown folder default.
- Backup and export: round trip, retention, non-empty directory refusal.
- CLI end to end: run the built binary with `QProcess` against a temp data dir; cover each command, exit codes, `--json` shape, stdin input.
