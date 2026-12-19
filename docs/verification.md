# Local verification

December 18, 2026, Apple M4 Pro, Qt 6.12.1. These results describe a local development build.

## Recall

The calibration run used 26 synthetic notes and 40 separate prompt sessions per mode. The 16 positive prompts included ten English questions about Spanish notes, five paraphrases and one ticket identifier. The 24 negatives included unrelated queries, same-topic questions and terse follow-ups. The helper was warm after indexing. Times include launching the CLI and reading its output. A positive was counted when the intended note occurred anywhere in the output. A negative was counted as a false positive if any memory appeared.

| Search mode | Intended note returned | Unwanted injections | Median | p95 |
| --- | ---: | ---: | ---: | ---: |
| Keyword only | 3/16 | 1/24 | 30.0 ms | 31.5 ms |
| EmbeddingGemma 2 | 13/16 | 1/24 | 49.5 ms | 53.7 ms |
| Granite 97M | 16/16 | 1/24 | 31.0 ms | 32.5 ms |

These prompts were also used for tuning. They provide no independent estimate of performance on personal notes. One staging server note still appeared for a question about the on-call schedule. Requiring two distinct significant keyword matches on longer prompts reduced unwanted injections from five to one. The trade-off was lower keyword recall. Exact identifiers and sufficiently high semantic similarity still qualify independently. Manual searches use looser thresholds.

The real application build spent about nine seconds in Metal startup here. The CPU helper returned a cross-language result on first search in 0.64 s with Granite and 0.70 s with Gemma. A cold hook gives the helper up to 155 ms, then uses keyword results. The CLI has a 275 ms watchdog inside the process. The watchdog cannot bound external launcher overhead.

## Independent recall check

On December 19, 2026, a separate set of 32 prompts tested the existing thresholds without retuning. Each of 16 synthetic notes had one question with an intended answer. Six questions crossed languages, six paraphrased the note, and four used literal terms or identifiers. Eight more questions touched on a similar topic without an answer in the library. The remaining eight were unrelated.

| Mode | Intended note ranked first | Intended note injected | Injections with no answer |
| --- | ---: | ---: | ---: |
| Keywords only | 4/16 | 4/16 | 0/16 |
| EmbeddingGemma 2 | 16/16 | 6/16 | 0/16 |
| Granite 97M | 14/16 | 10/16 | 0/16 |

The CLI search and the prompt hook use different thresholds. For instance, the English question about overnight bicycle parking found the Spanish note with both models. Only Granite sent it to the agent. An injection counts as a hit if it includes the intended note anywhere. The no-answer column counts prompts that caused any injection. These results describe a small, warm, synthetic library. They do not measure cold startup or the relevance of every additional result.

To repeat the check, supply a local directory containing the two verified model files named `gemma.gguf` and `granite.gguf`.

```sh
cmake -S . -B build
cmake --build build --target recall_eval -j
build/tests/recall_eval "$MODEL_DIRECTORY" > build/recall-results.json
```

The evaluator creates a temporary profile, indexes the notes, and runs the real CLI and Codex prompt hook in a fresh session per question. It requires local sockets. It never calls a provider or downloads weights. Each JSON row includes the question, expected-answer flag, rank (zero for missing), result count and hook outcome.

## Checks and limits

The test suite covers the store, search, migrations, competing writers, backups, export, CLI lifecycle, isolated hook installation and restoration, session recall and compaction, 30-item synthetic import and rollback, all four window tabs, graphical edits, archive and restore, inbox review, and corrupt model rejection. Real GGUF tests reused the spike downloads. Interrupted HTTP download and resume were not tested against a live server.

The original hook experiments tested context delivery with dummy hooks. The Codex report records the rerun of the one test affected by the temporary folder collision. The live user's agent configs have not been connected to the finished hooks. Registration checks do not imply approval or model receipt. No personal corpus has been imported. The review after a week of real use remains outstanding.

The earlier [Codex](spike/codex.md), [Claude](spike/claude-hooks.md) and [embedding](spike/embeddings.md) reports record experiments. The shipped installer deliberately leaves shell permissions and trust unchanged. The CLI uses Qt Network for local sockets. The helper is a separate executable. The app stays usable without a model.

## macOS development build

Follow the build commands in the README on a Mac with Qt Quick installed. The headless tests
need local sockets and access to Apple Vision for the generated OCR fixtures. They use temporary
profiles and simulated learning providers.

- The bundle test copies Brain.app to a path with spaces, starts it with an empty profile,
  writes a note through the bundled CLI and finds it after relaunch.
- Migration tests open each older schema with a Private memory twice and check the search index.
- Recovery tests reopen a backup in a separate location and verify sealed attachment bytes and search.
- Setup tests simulate scheduler failures and retries with temporary files. They also force a failed settings write after hook installation for each agent and check that concurrent edits survive rollback. They leave the system login items alone.
- Delivery tests rank a note on a read-only connection, change access, privacy or attachments from another connection and check the final decision before delivery.
- The long-session test advances a simulated clock through 145 turns per provider. It reopens
  the database between batches and checks that each eligible turn reaches its provider once.
