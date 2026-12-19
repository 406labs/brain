# Brain

A local memory library for everyday life and project work. The Qt Quick app, command line, and Codex and Claude Code hooks use the same SQLite store. Start with **New memory**. The library works without an account, a model, or an agent.

## Using the app

- **Library** searches and edits notes. Supersede keeps the old note in Archive. Edits check revisions to avoid overwriting another change.
- **Inbox** holds all proposed agent changes. Inspect the source, area, sensitivity, text and flags before accepting. Accept visible applies to the full filtered list, including items below the fold.
- **Settings → Search model** downloads a specific GGUF only on request. Granite 97M is the smaller option and did well in the local bilingual check. Each download is checked against a pinned hash. A switch keeps the old model active until indexing completes. Pause keeps partial progress. Reindex resumes missing vectors.
- **Settings → Agent setup** copies short install, import and end-of-session prompts. Start with a dry run. An install changes the selected agent's hook JSON, preserves unrelated entries and saves a backup. It never grants trust or shell permissions. Review the two hooks in Codex with `/hooks` and start a new session. The doctor reports registration only. Sandboxed CLI calls may still require individual approval.

The app keeps notes and embeddings on this device. Any text recalled into an agent session can reach its provider. A folder rule is a relevance and privacy filter within Brain, and a process running as your user can still read local files or run owner commands. Keep credentials out of notes. Secret detection is best effort.

- **Normal** notes can appear automatically in allowed folders. Unknown folders get `general` and `prefs`. The home folder itself allows every area.
- **Private** notes require an explicit lookup from a personal scope. Agent search needs `--private`. Direct lookup by ID also checks the scope. New notes under money, health, and people default to private.
- **Sealed** notes never appear in agent results or hooks. Owner commands such as history, backups and Markdown exports include sensitive content. Protect those files.

## CLI

```sh
brain doctor
brain add "Use tabs in Makefiles" --area prefs --kind preference
brain inbox list
# Review in the app, then search for the accepted note
brain search Makefiles
brain scope test "$PWD"
brain install --agent codex --dry-run
brain import --source codex --limit 30 --dry-run
```

Use `--help` for the complete command list. Commands support JSON. The default add, update, supersede and forget commands only propose changes. Owner operations under `user` and `inbox` apply directly. Use `--rev` for edits based on a previous read. A hook can time out or return no results. Search explicitly for more detail.

Import reads local files only. Claude memory files are split by file, excluding indexes and CLAUDE.md. Codex MEMORY.md and memory_summary.md are split at Markdown headings through level three. Review these sections for mixed topics. Markdown imports default to private in general. File imports also accept a JSON array of memory fields. Real imports take a backup, then add proposals in a single transaction. A dry run rolls back the transaction. Inspect counts and rejected items before proceeding. Use `brain import rollback BATCH` to reject pending items and archive accepted items that have not changed. An edited memory stops the rollback. Backups retain ten snapshots. No original source files are modified.

## Building

Use CMake 3.21+, C++17, and Qt 6 with Core, Network, Quick, Quick Controls and Test. SQLite is vendored. The pinned llama.cpp submodule builds the local CPU helper. Qt Network is used for local IPC and the app's optional download. The CLI and hooks make no internet requests. The helper starts on demand, uses a local socket, and exits after ten idle minutes. The first 512 tokens of a long note are used for embeddings. Keyword search covers the full text.

```sh
git submodule update --init --depth 1
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The macOS development bundle at `build/app/Brain.app` uses the installed Qt libraries. The standalone CLI is `build/cli/brain`. Keep the helper beside it. Use the same executable location for install and uninstall. Set both `BRAIN_DATA_DIR` and `BRAIN_CACHE_DIR` to isolate a profile. Override `CODEX_HOME` and `CLAUDE_CONFIG_DIR` before testing integrations.

See [the design](docs/plan.md), [core specification](docs/phase-1-spec.md), and [local verification](docs/verification.md). MCP, phone support, automatic transcript capture, sync, and distributable packages remain outside this MVP.
