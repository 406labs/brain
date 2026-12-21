# Brain: conventions for agents

Brain is a local long-term memory shared by Claude Code and Codex. The full plan is in `docs/plan.md`; read the sections relevant to your task before writing code. Spike results are in `docs/spike/`.

## Layout

```
core/    brain-core static library (C++17, Qt 6 Core, vendored SQLite amalgamation with FTS5)
cli/     brain executable (Qt Core only; must start fast)
app/     Brain window (Qt Quick) — later phase
tests/   Qt Test executables, registered with CTest
third_party/  vendored code (sqlite/, later llama.cpp as a submodule)
docs/    plan.md, spike/, architecture notes
```

## Rules

- C++17, Qt 6 (Homebrew, `find_package(Qt6 6.4 REQUIRED COMPONENTS Core)`), CMake ≥ 3.21. No other dependencies without a note in `docs/`.
- Build out of source into `build/` only: `cmake -S . -B build && cmake --build build -j && ctest --test-dir build --output-on-failure`.
- All database access goes through `brain-core`. The CLI and the window contain no SQL.
- SQLite is the vendored amalgamation in `third_party/sqlite` compiled with FTS5. Do not use Qt SQL.
- Data folder: `QStandardPaths::AppDataLocation` ("Brain"); cache folder: `QStandardPaths::CacheLocation`. Both are overridable with `BRAIN_DATA_DIR` and `BRAIN_CACHE_DIR`. Tests always set these to a temporary directory and never touch the real folders.
- Never read or write the user's real Claude or Codex configuration, or the real Brain data folder, from tests.
- Every behaviour change comes with a test. Tests must pass before you report done.
- For a requested macOS app install, use `cmake --build build --target install-brain` after testing. Use the main checkout after a merge. The target refreshes Launch Services and checks the icon macOS returns. For a generic launcher icon alone, run `cmake --build build --target refresh-brain-icon`.
- Comments explain why, not what. Keep them short.
- Do not commit; the coordinating session commits after review. Do not push.
