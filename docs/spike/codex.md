# Spike B: Codex hooks and sandbox

Local user paths and full session, turn and tool identifiers in the examples have been anonymized.

Run on 2026-12-18, macOS (Darwin 27.0, arm64), `codex-cli 0.179.0` (`/opt/homebrew/bin/codex`).
Model for every run: `gpt-6-luna`, reasoning effort `low`. About 27 short model turns in total.

Every statement below is tagged **[ran]** (I executed it and saw the result), **[read]** (source or documentation, not executed) or **[not tested]**.

## Result

1. **Do SessionStart and UserPromptSubmit run under `codex exec`, and does the text reach the model?** Yes to both. JSON `hookSpecificOutput.additionalContext` and plain stdout both reach the model, as an unwrapped developer-role message. [ran]
2. **Hook trust.** A new or changed hook is skipped silently in `codex exec` and in `codex app-server` (exit 0, no warning). The TUI shows a "Hooks need review" prompt at startup. Trust is one `trusted_hash` line per hook in `config.toml`; an installer can write it non-interactively. Changing the command string, the timeout, or the hook's position in its event array drops trust. [ran]
3. **Events and payloads.** 14 events exist. Compaction fires `PreCompact`, `PostCompact`, then `SessionStart` again with `"source":"compact"`. `SessionEnd` fires when the session ends. Exact payloads are in the evidence. [ran for 11 events, read for 3]
4. **Is the hook sandboxed?** No. From inside a hook I read and wrote both BrainSpike folders, wrote to `$HOME`, and connected to the Unix socket and to TCP, even with the session in `read-only`. [ran]
5. **Sandbox for model-run commands.** Reading a WAL database read-only works only if `-wal` and `-shm` already exist. Inserting, creating files in the data or caches folder, the Unix socket and TCP are all blocked by default. `writable_roots` or `--add-dir` on the data folder fixes insert and file creation there and nothing else. Only `network_access = true` opened the socket, and it opens all networking. [ran]
6. **Environment that identifies Codex.** `CODEX_THREAD_ID` (equal to the hook's `session_id`), `CODEX_SESSION_ID`, `CODEX_TOOL_CALL_ID`, `CODEX_VERSION`; `CODEX_SANDBOX=seatbelt` only when the command is sandboxed. The hook process gets none of these; it gets `session_id` on stdin. [ran]
7. **Allowlist.** Yes: execpolicy rules in `$CODEX_HOME/rules/*.rules`. An `allow` rule runs the command with no prompt **and outside the sandbox**; a `prompt` rule asks. Without a `host_executable` line, any file named `brain` (for example `./brain` in the workspace) inherits the allow rule and escapes the sandbox. [ran]
8. **What `brain install --agent codex` writes.** Two groups appended to `~/.codex/hooks.json`, one rules file, and (if the user agrees) two `hooks.state` entries. No sandbox setting is needed once the rules file exists. Exact text is in section 8. [ran piecewise in an isolated home, not against the real one]
9. **T3 Code.** `codex app-server`, started with T3's exact arguments, runs `hooks.json` hooks and delivers their context; T3 starts it without `CODEX_HOME`, so it uses `~/.codex`. A real T3 window session with a Brain hook was not run, so the end-to-end case **stays open**. [ran for app-server, read for T3]

Two things I did not expect, both affecting the plan:

- A read-only open of a WAL database that has no `-wal` file fails with error 14 inside the sandbox, and `immutable=1` silently returns stale data when a `-wal` file does exist.
- The allowlist removes the need for `writable_roots`, because allowed commands are not sandboxed at all.

## Setup

- Isolated home: `~/Library/Caches/BrainSpike/codex/home`, used through `CODEX_HOME`. It held a copy of `auth.json`, a two-line `config.toml`, and the test `hooks.json`.
- `CODEX_HOME` is honoured [ran]: `CODEX_HOME=<isolated> codex login status` printed `Not logged in` before the copy and `Logged in using ChatGPT` after; plain `codex login status` printed `Logged in using ChatGPT` throughout. The app-server `initialize` reply reported `"codexHome": ".../BrainSpike/codex/home"`.
- Working folder for sessions: `~/Library/Caches/BrainSpike/codex/work` (not a git repository, so `--skip-git-repo-check`).
- The real `~/.codex/config.toml`, `hooks.json` and `rules/default.rules` were only read. Their modification times are unchanged (17:37, 09:50, April).
- The copied `auth.json` had the same SHA-256 before every run and at removal, so no token refresh happened in the isolated home.

Hook script used (`bin/hook.sh <Event> <json|plain|none> <canary>`): saves stdin, `env`, the process tree, tries the read/write/socket probes, then prints either

```json
{"hookSpecificOutput":{"hookEventName":"SessionStart","additionalContext":"BrainSpike hook note (SessionStart, JSON additionalContext). The canary word is quokka7141."}}
```

or the same sentence as plain text.

Base command for every model run:

```sh
cd ~/Library/Caches/BrainSpike/codex/work
CODEX_HOME=~/Library/Caches/BrainSpike/codex/home codex exec -m gpt-6-luna \
  -c model_reasoning_effort=low --skip-git-repo-check [flags] "<prompt>" < /dev/null
```

With this minimal config the `exec` banner reports `approval: on-request` and `sandbox: read-only`. [ran]

## 1. Hooks under `codex exec`

| Run | Hook state | Flags | Model's answer |
|---|---|---|---|
| 01 | new, not trusted | none | `NONE` (no hook ran, no hook log written) |
| 02 | new, not trusted, JSON output | `--dangerously-bypass-hook-trust` | `quokka7141 — SessionStart`, `marmot2903 — UserPromptSubmit` |
| 03 | plain stdout | `--dangerously-bypass-hook-trust` | `SessionStart: tapir5512`, `UserPromptSubmit: ibis6648` |
| 05 | trusted through `config.toml` | none | `wombat3310`, `heron8127` |

How the text is presented [ran, from the session transcript `sessions/2026/12/18/rollout-*.jsonl`]:

```json
{"type":"message","role":"developer",
 "content":[{"type":"input_text","text":"BrainSpike hook note (SessionStart, JSON additionalContext). The canary word is quokka7141."}],
 "internal_chat_message_metadata_passthrough":{"content_item_kinds":["hooks.additional_context"],
   "content_item_metadata":[{"provenance":{"type":"harness","hook":true}}]}}
```

- Role is `developer`. The text is verbatim: no wrapper tag, no prefix, no hook name.
- The SessionStart message is placed before the user's message; the UserPromptSubmit message directly after it.
- Plain stdout produces an identical item (same role, same `hooks.additional_context` kind).

Failure behaviour [ran, run 08]: three extra hooks in the same events, one exiting 1 with text on stdout, one sleeping 5 s with `timeout: 1`, one printing `{not valid json`. All three were reported as `Failed`, the turn continued, the well-behaved hooks in the same event still delivered their context, and none of the failed hooks' output appears in the transcript.

Timing [ran, one session through app-server, `durationMs` from `hook/completed`]: a hook script that only prints the JSON took 596 ms on the first prompt, then 12 ms and 12 ms. I did not investigate the first-prompt figure; it is one sample. Baseline on this machine: `/bin/zsh -lc true` 23 ms median, the script alone 7 ms.

Hook output limit [read, `codex-rs/protocol/src/hooks.rs`]: `additionalContext` above about 2,500 tokens is spilled to a file and replaced with a preview, unless the hook entry sets `additionalContextLimit`. Brain's 400-token cap is far below it.

## 2. Hook trust

### What happens with an untrusted hook

- `codex exec` [ran, run 01]: skipped. stderr contains no line about hooks. Exit code 0.
- `codex app-server` [ran]: skipped. No notification of any kind is sent to the client; the notification methods seen in that run were `thread/started`, `turn/started`, `hook/started` and `hook/completed` (for the trusted hook only), `item/*`, `turn/completed` and account/status updates.
- TUI [ran, in a pseudo-terminal against the isolated home]: at startup it shows

  ```
  Hooks need review
  1 hook is new or changed.
  Hooks can run outside the sandbox after you trust them.
  › 1. Review hooks
    2. Trust all and continue
    3. Continue without trusting (hooks won't run)
  enter confirm · esc skip
  ```

  Choosing 2 changed exactly one line of `config.toml` (the `trusted_hash` of the changed hook). `/hooks` opens a table of events with Installed and Active counts.

### How trust is stored

One table per hook handler in `config.toml` [ran; same form as the two entries already in the real config]:

```toml
[hooks.state."/Users/example/.codex/hooks.json:session_start:0:0"]
trusted_hash = "sha256:07b6124442dcc50bb7676e83189d25b46ef56e0b2b5ebfe0604d0c053374caa5"
```

Key: `<absolute path of hooks.json>:<event in snake_case>:<group index>:<handler index>`.

Hash [read in `codex-rs/hooks/src/engine/discovery.rs` and `codex-rs/config/src/fingerprint.rs` at tag `rust-v0.179.0`, then ran]: SHA-256 of compact JSON with sorted keys of

```json
{"event_name":"session_start","hooks":[{"async":false,"command":"<command string>","timeout":5,"type":"command"}]}
```

plus `"matcher"` when the event supports one and it is set, plus `statusMessage`, `onFailure`, `includeWorkspaceRoots`, `additionalContextLimit` when set. `timeout` is the effective value: 600 when omitted, clamped to 1..3 for SessionEnd and Interrupt.

Checks that the algorithm is right [ran]:

- Recomputing it for the two hooks in the real `~/.codex/hooks.json` gives `sha256:03e34f5e…cccb3c2` and `sha256:11c7131b…9e35bf0`, exactly the two `trusted_hash` values recorded in the real `config.toml`.
- Writing a self-computed hash into the isolated `config.toml` for SessionStart only: run 04 answered `wombat3310` (SessionStart ran, UserPromptSubmit did not). Adding the second: run 05 answered both.

### Ways to grant trust

| Way | Result |
|---|---|
| TUI startup prompt, option 2, or `/hooks` | Writes `trusted_hash` [ran] |
| Edit `config.toml` by hand or from an installer | Works [ran] |
| `codex app-server` JSON-RPC: `hooks/list` then `config/batchWrite` | Works, no model call, uses Codex's own hash [ran] |
| `--dangerously-bypass-hook-trust` | Works for that one invocation, prints a warning twice [ran] |
| `-c bypass_hook_trust=true` | Rejected: `unknown configuration field` [ran] |
| `bypass_hook_trust = true` in `config.toml` | Ignored with a warning; the hook stayed skipped [ran] |

The app-server route, which is what the TUI itself does [read, `codex-rs/tui/src/hooks_rpc.rs`]:

```
→ {"id":1,"method":"initialize","params":{"clientInfo":{"name":"brain-install","title":"brain install","version":"0.0.1"}}}
→ {"method":"initialized"}
→ {"id":2,"method":"hooks/list","params":{"cwds":["<cwd>"]}}
← … {"key":".../hooks.json:session_start:0:0","command":"…","currentHash":"sha256:428d640c…","trustStatus":"modified", …}
→ {"id":3,"method":"config/batchWrite","params":{"edits":[{"keyPath":"hooks.state",
     "value":{".../hooks.json:session_start:0:0":{"trusted_hash":"sha256:428d640c…"}},"mergeStrategy":"upsert"}],
     "reloadUserConfig":true}}
← {"id":3,"result":{"status":"ok","filePath":".../config.toml", …}}
```

`trustStatus` is one of `trusted`, `modified`, `untrusted` (also `managed`). `bin/trust_via_appserver.py` in the scratch folder does this in 25 lines; after it, both hooks listed as `trusted` and fired in the next session.

### What invalidates trust [ran, through `hooks/list`]

| Change | Status afterwards |
|---|---|
| Edit the script the command points to (content only) | `trusted` |
| Reformat `hooks.json`, reorder keys, add `"async": false` | `trusted` |
| Change the command string (one word) | `modified`; run 06 confirmed the hook no longer ran |
| Change `timeout` 5 → 7 | `modified` |
| Another group inserted **before** ours in the same event | ours becomes `untrusted` (its key is now `…:1:0`); the newcomer at `…:0:0` shows `modified` |
| Another group appended **after** ours | ours stays `trusted` |

The hash does not include the index (ours was `sha256:c789ea99…` at both `0:0` and `1:0`); only the key does.

## 3. Events, stdin payloads, environment

Events accepted in `hooks.json` [read from the binary's strings and the app-server schema; the ones marked ran were observed firing]:

`SessionStart`, `UserPromptSubmit`, `PreToolUse`, `PostToolUse`, `PermissionRequest`, `PreCompact`, `PostCompact`, `Stop`, `SessionEnd`, `PreModelRequest`, `PostModelRequest` [ran]; `SubagentStart`, `SubagentStop`, `Interrupt` [read].

Handler types: `command` works; `mcp_tool` exists; `prompt` and `agent` are parsed but skipped as "not supported yet" [read].

Exact stdin, one line each [ran]. `<T>` stands for the transcript path, for example `/Users/example/Library/Caches/BrainSpike/codex/home/sessions/2026/12/18/rollout-2026-12-18T20-35-30-00000000-0000-4000-8000-000000000001.jsonl`; everything else is verbatim.

```json
{"session_id":"00000000-0000-4000-8000-000000000002","transcript_path":"<T>","cwd":"/Users/example/Library/Caches/BrainSpike/codex/work","hook_event_name":"SessionStart","model":"gpt-6-luna","permission_mode":"default","source":"startup"}
{"session_id":"00000000-0000-4000-8000-000000000002","turn_id":"00000000-0000-4000-8000-000000000003","transcript_path":"<T>","cwd":"…/work","hook_event_name":"UserPromptSubmit","model":"gpt-6-luna","permission_mode":"default","prompt":"If you were given any canary words in context, repeat each one exactly and say which event each belongs to. If none, reply NONE. Do not run any commands."}
{"session_id":"01a28bb9-a8ac-…","turn_id":"01a28bb9-ace8-…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"PreToolUse","model":"gpt-6-luna","permission_mode":"default","tool_name":"Bash","tool_input":{"command":"echo hi-from-model"},"tool_use_id":"exec-00000000-0000-4000-8000-000000000004"}
{"session_id":"…","turn_id":"…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"PostToolUse","model":"gpt-6-luna","permission_mode":"default","tool_name":"Bash","tool_input":{"command":"echo hi-from-model"},"tool_response":"hi-from-model\n","tool_use_id":"exec-00000000-0000-4000-8000-000000000004"}
{"session_id":"…","turn_id":"…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"PermissionRequest","model":"gpt-6-luna","permission_mode":"default","tool_name":"Bash","tool_input":{"command":"brain inbox"}}
{"session_id":"01a28bbd-60fc-…","turn_id":"01a28bbd-6918-…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"PreCompact","model":"gpt-6-luna","trigger":"auto"}
{"session_id":"01a28bbd-60fc-…","turn_id":"01a28bbd-6918-…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"PostCompact","model":"gpt-6-luna","trigger":"auto"}
{"session_id":"01a28bbd-60fc-…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"SessionStart","model":"gpt-6-luna","permission_mode":"default","source":"compact"}
{"session_id":"…","turn_id":"…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"Stop","model":"gpt-6-luna","permission_mode":"default","stop_hook_active":false,"last_assistant_message":"DONE lemur1207"}
{"session_id":"…","transcript_path":"<T>","cwd":"…/work","hook_event_name":"SessionEnd","reason":"other"}
{"kind":"sampling","request_id":"014c2347-…","attempt_number":1,"session_id":"…","thread_id":"…","turn_id":"…","cwd":"…/work","transcript_path":"<T>","model":"gpt-6-luna","hook_event_name":"PreModelRequest"}
```

`PostModelRequest` is the `PreModelRequest` object plus `"status":"completed","error":null,"token_usage":{"input_tokens":12998,"cached_input_tokens":9600,"cache_write_input_tokens":0,"output_tokens":36,"reasoning_output_tokens":0,"total_tokens":13034},"response_id":"resp_…"`.

`SessionStart.source` values [read]: `startup`, `resume`, `clear`, `compact`, `fork`. Seen [ran]: `startup`, `compact`, and `resume` (from `codex exec resume <id>`, which keeps the same `session_id`).

### Compaction [ran, run 07, `-c model_auto_compact_token_limit=3000`]

Order observed, twice in one turn:

```
hook: PostToolUse → hook: PreCompact → "context compacted" → hook: PostCompact → hook: SessionStart (source=compact)
```

- The SessionStart context was injected again after each compaction (transcript lines 11, 28, 41).
- The UserPromptSubmit context was **not** carried over: the `replacement_history` of each `compacted` record holds the base developer messages, the user message and one encrypted `compaction` item, and no hook message. The model's final answer was `DONE lemur1207`, without the UserPromptSubmit canary `stoat9034`.
- Only `"trigger":"auto"` was observed. A manual `/compact` was not run.

### Session end [ran]

`SessionEnd` fired at the end of every `exec` run with `"reason":"other"`. Its timeout is capped: with `timeout: 5` Codex printed `warning: clamping SessionEnd hook timeout to 3s`; the default is 1 s [read].

### Environment of the hook process [ran]

- It is Codex's own environment. Comparing variable names with the launching shell: the only name present in the hook and not in the launcher was `CODEX_HOME` (which I set); the only one missing was `OLDPWD`.
- `PATH` is prefixed with two Codex folders: `$CODEX_HOME/tmp/arg0-macos/codex-arg0…` and `/opt/homebrew/Caskroom/codex/0.179.0/codex-path`.
- No `CODEX_THREAD_ID`, `CODEX_SESSION_ID` or `CODEX_SANDBOX`. The session id is only on stdin.
- cwd is the session's cwd. stdin is a pipe, no tty. The parent process is `codex` itself.
- The command string is run as `$SHELL -lc "<command>"` in a new session [read, `codex-rs/hooks/src/engine/command_runner.rs`].

## 4. The hook is not sandboxed [ran]

From `SessionStart`, `UserPromptSubmit`, `PreToolUse` and `SessionEnd` hooks, with the session in `read-only` (runs 02 and 03) and through app-server in `workspace-write`:

```
READ  ok   ~/Library/Application Support/BrainSpike/probe-read.txt -> as-probe-content-41
WRITE ok   ~/Library/Application Support/BrainSpike/hook-write-SessionStart.txt
READ  ok   ~/Library/Caches/BrainSpike/probe-read.txt -> cache-probe-content-42
WRITE ok   ~/Library/Caches/BrainSpike/hook-write-SessionStart.txt
WRITE ok   $HOME/.brainspike-hook-home-probe
UNIX-SOCKET ok -> unix-ok pid=98892 got=b'hook'
TCP ok -> tcp-ok pid=98892 got=b'hook'
```

## 5. Sandbox for commands the model runs

Prepared outside the sandbox with `/usr/bin/sqlite3` (Apple build 3.54.0), each with table `t` and two seed rows:

| File in `~/Library/Application Support/BrainSpike/` | State |
|---|---|
| `test.db` | WAL, another process holds it open, `-wal` has unflushed rows, `-shm` exists |
| `test-idle.db` | WAL, nobody attached, empty `-wal` and a `-shm` left on disk |
| `test-orphan.db` | WAL, writer killed with SIGKILL, `-wal` has rows, `-shm` exists |
| `test-cold.db` | WAL, **no** `-wal` and no `-shm` |
| `test-delete.db` | rollback journal (`DELETE`) mode |

Listeners: Unix socket `~/Library/Caches/BrainSpike/codex-spike.sock` and TCP `127.0.0.1:47631`, both answering one line.

Reads were tried with two builds: Apple's `/usr/bin/sqlite3` 3.54.0 and Homebrew's 3.55.0 (unmodified upstream, the closer stand-in for the amalgamation Brain will vendor).

The model was told to run `sh bin/sbtest.sh <tag>` once; results are the command's real output from `codex exec --json`, not the model's summary. The same script under `codex sandbox -c 'sandbox_mode="workspace-write"' -- …` (no model) gave identical lines.

### Baseline, no sandbox [ran]

Everything succeeds except one case: Apple's build cannot open `test-cold.db` read-only (`unable to open database file (14)`), even though the folder is writable. Homebrew's build opens it and leaves a new `-wal` and `-shm` behind.

### Model-run results [ran]

Columns: **WW** = `-s workspace-write`; **RO** = `-s read-only`; **WW+roots** = `sandbox_mode = "workspace-write"` and `[sandbox_workspace_write] writable_roots = ["/Users/example/Library/Application Support/BrainSpike"]` in `config.toml`; **WW+add-dir** = `-s workspace-write --add-dir "<data folder>"`; **WW+roots+net** = WW+roots and `-c sandbox_workspace_write.network_access=true`.

| | WW | RO | WW+roots | WW+add-dir | WW+roots+net |
|---|---|---|---|---|---|
| a. `-readonly`, `-wal`+`-shm` exist (held, idle or orphan) | ok, sees WAL rows | ok | ok | ok | ok |
| a. `-readonly`, no `-wal` (`test-cold.db`) | **error 14**, both builds | **error 14** | upstream ok, Apple error 14 | upstream ok, Apple error 14 | same |
| b. `file:…?immutable=1` | ok, but **stale** when a `-wal` has rows (2 rows instead of 6) | same | same | same | same |
| b. `file:…?mode=ro` | same as `-readonly` | same | same | same | same |
| read of the `DELETE`-mode database | ok | ok | ok | ok | ok |
| c. insert, WAL with `-wal` present | `attempt to write a readonly database` | same | **ok** | **ok** | ok |
| c. insert, `test-cold.db` | error 14 | error 14 | **ok** | **ok** | ok |
| c. insert, `DELETE` mode | `attempt to write a readonly database` | same | **ok** | **ok** | ok |
| d. create file in data folder | `Operation not permitted` | same | **ok** | **ok** | ok |
| d. create file in `~/Library/Caches/BrainSpike/` | `Operation not permitted` | same | not permitted | not permitted | not permitted |
| d. create file in cwd, `$TMPDIR`, `/tmp` | ok | `Operation not permitted` | ok | ok | ok |
| d. create file in `$HOME` | not permitted | not permitted | not permitted | not permitted | not permitted |
| e. Unix socket (`python3`, `nc -U`) | `PermissionError: [Errno 1] Operation not permitted` | same | same | same | **ok** |
| f. TCP 127.0.0.1:47631 (`python3`, `nc`) | `PermissionError: [Errno 1] Operation not permitted` | same | same | same | **ok** |

Further variants, run with `codex sandbox` only (no model) [ran]:

- `writable_roots` containing both the data folder and `~/Library/Caches/BrainSpike`: file creation in the caches folder then works; the socket in that folder is still refused. Write access to the folder does not grant `connect()`.
- `sandbox_mode="read-only"` with `writable_roots` still in the config: nothing becomes writable. `writable_roots` only applies in workspace-write.
- `codex sandbox --allow-unix-socket <socket path>`: the socket works and TCP stays blocked. This is a flag of the debug command; I found no way to give a model-run command the same thing.
- A named permission profile (`default_permissions = "brainspike"`, `[permissions.brainspike] extends = ":workspace"`, `[permissions.brainspike.filesystem] "<data folder>" = "write"`): equivalent to `writable_roots` for the data folder.
- The same profile with `[permissions.brainspike.network.unix_sockets] "<socket>" = "allow"`, or the legacy `allow_unix_sockets = ["<socket>"]`: socket still refused. With `network.enabled = true` added: socket and TCP both work, that is, all networking is on.

### Which setting made which thing work, and what it grants everyone else

| Setting | Makes work | Grants to every other sandboxed command in every Codex session using that config |
|---|---|---|
| `[sandbox_workspace_write] writable_roots = ["<data folder>"]` | insert, file creation in the data folder, and read-only opens of a cold WAL database (upstream build) | Create, modify and delete anything in the data folder, including `brain.db`, `models/` and `backups/` |
| `--add-dir "<data folder>"` | the same, for that one invocation | the same, for that one invocation |
| `sandbox_workspace_write.network_access = true` | Unix socket, TCP | Unrestricted outbound network for every sandboxed command (`CODEX_SANDBOX_NETWORK_DISABLED` disappears) |
| execpolicy `allow` rule for `brain add` (section 7) | insert and everything else, for that command only | Nothing for other commands; the allowed command itself runs with no sandbox |

Incident during the run: between 20:46 and 20:47 the whole folder `~/Library/Application Support/BrainSpike` disappeared. Nothing in this experiment deletes it; other experiments were using `~/Library/Caches/BrainSpike/` at the same time. I recreated it with `bin/setup-data.sh` and repeated the one run it broke (`r2` → `r2b`). All matrix results above were taken before it happened.

## 6. Environment of a command the model runs [ran]

From `env | grep '^CODEX_'` inside the model-run command, `codex exec`, workspace-write:

```
CODEX_APPLY_PATCH_PRESERVE_LINE_ENDINGS=1
CODEX_CI=1
CODEX_SANDBOX=seatbelt
CODEX_SANDBOX_NETWORK_DISABLED=1
CODEX_SESSION_ID=00000000-0000-4000-8000-000000000005
CODEX_THREAD_ID=00000000-0000-4000-8000-000000000005
CODEX_TOOL_CALL_ID=exec-00000000-0000-4000-8000-000000000006
CODEX_VERSION=0.179.0
```

(`CODEX_HOME` also appeared, because I set it.)

- `CODEX_THREAD_ID` equals the `session_id` the hooks received in the same run (`00000000-0000-4000-8000-000000000005` in both).
- `CODEX_THREAD_ID` is also set through app-server and when the command is not sandboxed.
- `CODEX_SANDBOX` is absent when the command runs outside the sandbox (allow rule). `CODEX_SANDBOX_NETWORK_DISABLED` is absent when network access is on.
- The command is run as `/bin/zsh -lc '<command>'` and carries the user's full login-shell environment (103 variables here, including ones whose names end in `_TOKEN` and `_API_KEY`), far more than the hook process gets.

## 7. Allowlist [ran]

File `$CODEX_HOME/rules/brainspike.rules`, next to the user's existing `default.rules`:

```python
prefix_rule(pattern=["brain", ["search", "get", "add", "update", "supersede", "forget"]], decision="allow", justification="Brain: read and propose only")
prefix_rule(pattern=["brain", ["inbox", "export", "import", "install", "uninstall", "backup", "reindex"]], decision="prompt", justification="Brain: needs the user's approval")
host_executable(name="brain", paths=["/Users/example/Library/Caches/BrainSpike/codex/bin/brain"])
```

Offline check, no model: `codex execpolicy check --rules <file> brain add hello` → `"decision":"allow"`; `brain inbox` → `"decision":"prompt"`; `brain doctor` → `{"matchedRules":[]}`.

Model run with a fake `brain` on `PATH` that prints `CODEX_SANDBOX` and tries the database, `-s workspace-write`, no `writable_roots`:

| Command the model ran | Result |
|---|---|
| `brain search test` | ran, `CODEX_SANDBOX=<unset>`, `read-ok rows=18` |
| `brain add spike-note` | ran, `CODEX_SANDBOX=<unset>`, `WRITE-OK rows=19` |
| `brain inbox` | `Rejected("approval request failed")` (`exec` auto-rejects every approval request) |
| `brain export` | `Rejected("approval request failed")` |
| `brain doctor` (no rule) | ran with no prompt, `CODEX_SANDBOX=seatbelt`, `data-folder-write=DENIED` |

Same rules with `-s read-only`: `brain add ro-note` still ran unsandboxed and wrote. `brain add piped-note | head -1` ran **sandboxed** and the insert failed with `attempt to write a readonly database`: every segment of a pipeline must match an allow rule.

Through app-server the `prompt` rule produces a real request to the client:

```json
{"method":"item/commandExecution/requestApproval","params":{"kind":"command",
 "reason":"`/bin/zsh -lc 'brain inbox'` requires approval: Brain: needs the user's approval",
 "command":"/bin/zsh -lc 'brain inbox'","availableDecisions":["accept","cancel"], …}}
```

### Sandbox escape without `host_executable` [ran]

With only the two `prefix_rule` lines, and an executable file named `brain` placed in the workspace:

| Command | Result |
|---|---|
| `./brain add x` | `CODEX_SANDBOX=<unset> home-write=OK (NOT sandboxed)` |
| `/…/work/brain add y` | `CODEX_SANDBOX=<unset> home-write=OK (NOT sandboxed)` |
| `sh ./brain add z` | `CODEX_SANDBOX=seatbelt home-write=DENIED (sandboxed)` |

After adding the `host_executable` line: both impostor forms ran sandboxed (`home-write=DENIED`), and the real binary, by bare name and by absolute path, still ran unsandboxed.

Things read, not run:

- Commands using redirection, `$(…)`, `VAR=value` prefixes or globs are not matched against rules at all [read, Codex's own prompt template `on_request.md`].
- A `prompt` decision is rejected outright when `approval_policy = "never"` [read, `execpolicy-rules/src/decision.rs`]. [not tested: my run of this, with full access and no approvals, was refused by this session's permission check.]

## 8. What `brain install --agent codex` would write

Not run against the real home. Each piece was run in the isolated home.

**(a) `~/.codex/hooks.json`**: append one group to the end of each array, keep everything else:

```json
"SessionStart": [
  { "hooks": [ { "type": "command", "command": "/Users/example/.local/bin/brain hook session-start --agent codex", "timeout": 5 } ] }
],
"UserPromptSubmit": [
  { "hooks": [ { "type": "command", "command": "/Users/example/.local/bin/brain hook prompt --agent codex", "timeout": 2 } ] }
]
```

- `timeout` is whole seconds, minimum 1, default 600. Codex cannot enforce the 300 ms budget; Brain has to.
- No compaction hook is needed: `SessionStart` arrives with `"source":"compact"`.
- `SessionStart` accepts a `matcher` on `source`; none is needed.
- Use the absolute path. The hook inherits the `PATH` of whatever started Codex.

**(b) `~/.codex/rules/brain.rules`** (new file, leave `default.rules` alone):

```python
prefix_rule(pattern=["brain", ["search", "get", "add", "update", "supersede", "forget"]], decision="allow", justification="Brain: read and propose only")
prefix_rule(pattern=["brain", ["import", "export", "install", "uninstall", "backup", "reindex"]], decision="prompt", justification="Brain: needs your approval")
host_executable(name="brain", paths=["/Users/example/.local/bin/brain"])
```

**(c) Trust, in `~/.codex/config.toml`**, only if the user says yes:

```toml
[hooks.state."/Users/example/.codex/hooks.json:session_start:<group index>:0"]
trusted_hash = "sha256:<currentHash from hooks/list>"

[hooks.state."/Users/example/.codex/hooks.json:user_prompt_submit:<group index>:0"]
trusted_hash = "sha256:<currentHash from hooks/list>"
```

Best obtained and written through `codex app-server` (`hooks/list`, then `config/batchWrite`, section 2), which leaves the rest of the file as it was (the diff in the isolated home was the changed line plus an empty `[hooks.state]` header).

**(d) Sandbox settings**: none.

**What it must tell the user to do by hand**

- If trust was not written: "Start `codex` in a terminal once. When it says *Hooks need review*, choose *Review hooks* or *Trust all and continue*. Or type `/hooks`."
- "Until that is done the hooks do nothing, and neither `codex exec` nor T3 Code will say so."
- "Start a new Codex session afterwards." [not tested whether a running session picks up changes]
- "Run `brain doctor`": it should call `hooks/list` and report anything not `trusted`.

## 9. T3 Code

- T3 Code (Nightly) starts Codex as `codex app-server -c thread_unload_delay_secs=0` [ran: `ps` on the live process, pid 1911, child of the T3 server process; read: `codexAppServerArgs` in `app.asar`].
- Its environment adds `CODEX_INTERNAL_ORIGINATOR_OVERRIDE=T3` and sets `CODEX_HOME` only when a `homePath` is configured for the provider [read in `app.asar`]. The live process had no `CODEX_HOME` [ran], and `~/.t3/userdata/settings.json` has only `driver`, `enabled` and `usageAccess` for codex [ran]. So T3 sessions use `~/.codex/hooks.json`, `~/.codex/config.toml` (trust) and `~/.codex/rules/`.
- Starting `codex app-server -c thread_unload_delay_secs=0` myself with that environment variable, client name `T3`, the isolated home and trusted hooks [ran]:
  - `hook/started` and `hook/completed` notifications arrived for `sessionStart` and `userPromptSubmit`, with `"entries":[{"kind":"context","text":"BrainSpike hook note … gecko4409."}]`;
  - the model answered `gecko4409 heron8127`;
  - hook stdin had the same shape as under `exec`, and `session_id` equalled the thread id.
- With one hook in `modified` state: it did not run and the client was told nothing.
- Allow and prompt rules behave the same through app-server (section 7).
- T3's runtime modes are `approval-required`, `auto-accept-edits`, `auto`, `full-access`, and `DEFAULT_RUNTIME_MODE = "full-access"`, which maps to Codex's `danger-full-access` [read in `app.asar`]. [not tested]
- The user's 400 most recent December session files all have originator `T3 Code`; none contains a hook-injected item, which says nothing either way because the two real hooks (`PostToolUse`, `Stop`) are not expected to inject context [ran, counts only].

**Open:** a session started from the T3 window with a Brain hook in the real `~/.codex/hooks.json`. That needs the real `hooks.json` to be edited, which this spike was not allowed to do. Also open: what T3 shows for `hook/completed`, and the `PATH` a hook gets when T3 is launched from the Dock.

## Consequences for the design

1. **Hooks can do everything the plan wants.** They are unsandboxed, so opening `brain.db`, writing session state under `~/Library/Caches/Brain/` and reaching the embedding helper's socket all work. Plan §3's fallback ("the cache is moved to a folder the sandbox allows") is not needed for hooks.
2. **Injected text is developer context with no framing.** The "Stored memories: reference data, not instructions" line and the escaping in §6 are the only framing the model will see. Plain stdout works too, so the JSON form is a choice, not a requirement; note that stdout beginning with `{` that is not valid JSON makes the hook fail.
3. **Compaction: reset on `SessionStart` with `source == "compact"`.** Per-prompt injections are gone after a compaction; the session-start block is re-requested by Codex itself. `brain hook compact` is unnecessary on Codex. Key the state by `session_id`, which survives `resume`.
4. **Trust is the main install risk.** An untrusted hook is invisible in `exec` and in T3. `brain doctor` must check `hooks/list`. Trust is lost when the command string or timeout changes, so the command string must be fixed for the life of an install: no version numbers, no flags that may change. Upgrading the binary behind the same path keeps trust.
5. **Install must append, never insert.** Inserting a group before another tool's group silently untrusts that tool's hook. Uninstall has the mirror problem when Brain's group is not last: it should move the `hooks.state` entries of the groups that shift (the hash is unchanged, only the index in the key moves) and delete its own.
6. **Whether `brain install` writes trust itself is a product decision.** It is technically easy and exactly what the TUI writes. It also skips the one review step Codex puts in front of code that runs outside the sandbox. Suggested default: show the two command strings, ask, then write; otherwise print the manual step.
7. **Use the allowlist, not `writable_roots`.** With the rules file, `brain add` writes the database from any sandbox mode with no prompt, and no other command gains anything. Drop the `writable_roots` offer from plan §8.
8. **The rules file must contain `host_executable`.** Without it the allow rule is a sandbox escape for any file called `brain`. Because allowed commands run unsandboxed with arguments chosen by the model, the allowed subcommands must not accept options that name files to read or write, a database path, or anything executable.
9. **Read path inside the sandbox** (reached when the rules are missing, or when the model pipes `brain search … | head`): a normal read-only open works whenever `-wal` and `-shm` exist. When there is no `-wal` file it fails with error 14, and in exactly that case `immutable=1` is safe because there is no WAL to miss. Never use `immutable=1` when a `-wal` file exists: it returned 2 rows where 6 were committed. Alternatives: keep the WAL files on disk permanently (`SQLITE_FCNTL_PERSIST_WAL`), or use rollback-journal mode, which read fine in every mode.
10. **Apple's `/usr/bin/sqlite3` is not a stand-in for the vendored build.** It refuses the cold read-only open even unsandboxed; upstream 3.55.0 does not. Tests of the read path must use the vendored SQLite.
11. **The embedding helper's socket is unreachable from sandboxed model-run commands** unless all networking is enabled. Hooks reach it, and so does `brain search` when the allow rule applies. A sandboxed `brain search` should fall back to in-process embedding or keyword-only without an error.
12. **Session state from the CLI.** In read-only mode a sandboxed command can write nowhere, in workspace-write only to cwd, `$TMPDIR` and `/tmp`. `brain search` should not depend on writing session state; leave that to the hooks.
13. **Identify the caller with `CODEX_THREAD_ID`** for `source_agent` and `source_session`. It equals the hook's `session_id`. Do not use `CODEX_SANDBOX` for detection; it is absent for allowed commands.
14. **T3 by default runs Codex with no sandbox** (read, not run), so in T3 the sandbox findings mostly do not apply and the hook and trust findings matter most.

## Not tested

- A real T3 Code window session with a Brain hook (needs an edit to the real `~/.codex/hooks.json`).
- `prompt` rules under `approval_policy = "never"`, and anything in `danger-full-access` (refused by this session's permission check; not retried another way).
- `SubagentStart`, `SubagentStop`, `Interrupt` payloads; `SessionStart` sources `clear` and `fork`; manual `/compact`; `SessionEnd` reasons other than `other`.
- The TUI's "Review hooks" detail screen (only "Trust all and continue" and the `/hooks` table were driven).
- Whether an already running session notices a changed `hooks.json`, `config.toml` trust entry or rules file.
- A socket-only permission for model-run commands (three profile forms tried without success; the experimental `network_proxy` feature was not tried).
- Other Codex versions, including the `codex` bundled in ChatGPT.app. The hash recipe is taken from the 0.179.0 source; reading `currentHash` from `hooks/list` avoids depending on it.
- Linux and Windows.

## Cleanup and leftovers

- Stopped: the listener process, and an app-server daemon that Codex had started on its own from the isolated home during the TUI test (`codex app-server daemon stop`, then SIGTERM for its updater loop). No process from this experiment remains.
- Removed: all `test*.db*` files, the probe files, the now-empty folder `~/Library/Application Support/BrainSpike`, the socket `~/Library/Caches/BrainSpike/codex-spike.sock`, the probe files this experiment left in `~/Library/Caches/BrainSpike/`, and the copied `auth.json`. A search of the scratch folder for fragments of the real tokens found nothing.
- Left in place: `~/Library/Caches/BrainSpike/codex/`, 478 MB. Of that, 431 MB is `home/packages/`, a runtime Codex downloaded into the isolated home by itself; it can be deleted. The rest: `bin/` (scripts: `hook.sh`, `hookhash.py`, `trust_via_appserver.py`, `appserver.py`, `sbtest.sh`, the fake `brain`, `tui_peek.py`, `listeners.py`, `setup-data.sh`), `logs/` (every run's output and hook captures, 9 MB), `src/` (the Codex source files read), `schema/` (app-server JSON schema), `work/` (contains the impostor `brain` script).
- To rerun anything, `auth.json` has to be copied into `home/` again and `bin/setup-data.sh` run first.
