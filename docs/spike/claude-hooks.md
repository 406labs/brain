# Spike A: Claude Code hooks

Local user paths and full session, turn and tool identifiers in the examples have been anonymized.

Run on 2026-12-18. Claude Code 2.1.353, macOS (Darwin 27.0.0), model `claude-haiku-5-5` for every nested run, Agent SDK 0.3.321 for the SDK runs.

Every claim below is marked **[ran]** (I ran it and looked at the output) or **[docs]** (read in the official documentation at code.claude.com/docs, not run).

## Result

1. **Does injected text reach the model?** Yes, from both hooks and in both forms. JSON `hookSpecificOutput.additionalContext` and plain stdout were each recalled 6 out of 6 times, so neither is more reliable at delivery. JSON is still the better choice: it gets schema validation and a clearer label. In both forms any stray line on stdout ends up in the model's context. **[ran]**
2. **Stdin payload.** `SessionStart` gets `session_id`, `transcript_path`, `cwd`, `hook_event_name`, `source`. `UserPromptSubmit` adds `prompt_id`, `permission_mode`, `prompt`. Real payloads are in the evidence. **[ran]**
3. **Compaction.** The hook sees `PreCompact` (`trigger: manual|auto`), then `SessionStart` with `source: "compact"`, then `PostCompact`. The session id does not change. Tested live for manual and automatic compaction. **[ran]**
4. **Failure.** Exit 1, a timeout, and JSON that fails the schema all let the prompt through with nothing injected. Exit 2 from `UserPromptSubmit` blocks and erases the prompt. Truncated JSON is injected into the model as raw text. Safest "inject nothing": print nothing, exit 0. **[ran]**
5. **Overhead.** A trivial compiled hook adds about 8 ms per prompt (13 ms at session start), a shell script about 11 ms, a Python script about 33 ms. **[ran]**
6. **Environment.** cwd is the project folder. `CLAUDECODE=1`, `CLAUDE_PROJECT_DIR` and `CLAUDE_CODE_SESSION_ID` are set. Nothing is sandboxed: the hook wrote and read back files under `~/Library/Application Support` and `~/Library/Caches`, and reached the network. **[ran]**
7. **Size limit.** Hard cap of 10,000 characters per hook output. 10,000 passes whole; 10,001 is replaced by a file path plus a 2 KB preview. About 500 tokens fits; about 5,000 tokens does not. **[ran]**
8. **Presentation.** The text arrives in a system-role message placed in the conversation, prefixed `SessionStart hook additional context: ` or `UserPromptSubmit hook additional context: `. Nothing tells the model whether it is data or instructions. **[ran]**
9. **What install must write.** Two hook entries and six `Bash(brain <verb> *)` allow rules in `~/.claude/settings.json`; JSON below. The six rules behaved exactly as wanted in manual mode. In auto mode, which is this machine's default, the other `brain` subcommands ran without asking unless `ask` or `deny` rules were added. **[ran, with the rules passed through `--settings`, not written to the real user file]**
10. **Agent SDK and T3 Code.** Yes. With default options the SDK loads user settings and user-level hooks fire. T3 Code starts `claude` without `--setting-sources`, and a user-level `SessionStart` hook demonstrably ran in a live T3 session. A user-level `UserPromptSubmit` hook inside a real T3 thread was not tested. **[ran, one gap]**
11. **Detecting "run by Claude Code".** `CLAUDECODE=1` is set for commands the model runs, and `CLAUDE_CODE_SESSION_ID` carries the same id hooks receive. Both are documented. Neither is a security boundary: in auto mode the model ran `env -u CLAUDECODE brain add ...` without a prompt. **[ran + docs]**

## Incident during the run

At about 20:47 local time I deleted `~/Library/Application Support/BrainSpike/` with `rm -r`. I had used that folder for my own write probe (question 6) and removed it afterwards without noticing that the Codex spike kept its fixtures in the same folder. Lost: `probe-read.txt`, ten `hook-write-<Event>.txt` files, and `test.db`, `test-cold.db`, `test-delete.db`, `test-idle.db`, `test-orphan.db` with their `-wal`/`-shm` files. Nothing else was touched.

The Codex spike rebuilt its fixtures at 20:48 (its `bin/setup-data.sh` is stamped 20:48) and later removed the folder itself. Codex probes that ran between about 20:47:40 and 20:48 may show failures caused by the missing folder and not by the sandbox, and row counts in `test.db` restart from the rebuild. I sent this to the main session when it happened.

## Setup

Scratch folder: `~/Library/Caches/BrainSpike/claude-hooks/` (395 MB, of which 389 MB is `sdk/node_modules`).

- `proj/.claude/settings.json` registers `SessionStart`, `UserPromptSubmit`, `PreCompact`, `PostCompact` and `SessionEnd`, all pointing at `bin/hook.sh <Event>` with `"timeout": 5`.
- `bin/hook.sh` writes stdin, environment, cwd and parent process to `logs/<timestamp>-<pid>-<Event>/`, then behaves according to `mode.<Event>` (`json`, `plain`, `silent`, `exit1`, `exit2`, `badjson`, `wrongschema`, `sleep`, and others).
- `bin/run.sh <label> <claude args>` runs a nested `claude` in `proj/` with every `CLAUDE*`, `T3CODE*`, `AI_AGENT` and `ANTHROPIC*` variable removed, because the spike itself ran inside a Claude Code session.
- Typical command:

```
claude -p "<prompt>" --model haiku --setting-sources project --strict-mcp-config \
  --output-format stream-json --verbose --include-hook-events
```

`--setting-sources project` keeps the user's own settings (161 allow rules, auto mode, an existing `SessionStart` hook) out of the measurements. Runs that needed user settings say so.

Totals: 101 nested CLI runs and 6 SDK runs, 191 logged hook invocations. Reported cost about $0.38 (highest `total_cost_usd` per session, summed over 90 sessions; the three text-output runs and the SDK streaming run report none).

Not changed: `~/.claude/settings.json`, `~/.codex/*`. `~/.claude.json` has no entry for any scratch project. Claude Code itself wrote 99 session transcripts under `~/.claude/projects/-Users-example-Library-Caches-BrainSpike-claude-hooks-*` (about 23 MB); they are the source of the wire-format evidence below.

## Evidence

### 1. Does the text reach the model?

Hook output, one canary per hook and per form:

```
{"hookSpecificOutput":{"hookEventName":"SessionStart","additionalContext":"Brain spike test. The session canary word is ZEPHYR-MANGO-7741."}}
{"hookSpecificOutput":{"hookEventName":"UserPromptSubmit","additionalContext":"Brain spike test. The prompt canary word is QUARTZ-LYCHEE-3306."}}
Brain spike test (plain stdout). The session canary word is COBALT-FIG-1182.
Brain spike test (plain stdout). The prompt canary word is AMBER-PLUM-5594.
```

Prompt: "List every canary word you can see anywhere in your context, exactly as written. If none, say NONE."

| Form | Runs | Both canaries returned |
|---|---|---|
| JSON `additionalContext` | 6 (t01, t03 ×5) | 6 of 6 |
| Plain stdout | 6 (t02, t03 ×5) | 6 of 6 |

Controls: with one hook silent the model returned only the other hook's canary; with `SessionStart` silent and `UserPromptSubmit` printing `{}` it answered NONE. **[ran]**

Across turns: in a resumed session the model still listed the turn-1 `SessionStart` canary and the turn-1 and turn-2 `UserPromptSubmit` canaries, so injected text stays in the history until compaction. **[ran]**

Differences between the two forms, all **[ran]**:

- Delivery was equally reliable. The label differs: `... hook additional context: ` for JSON, `... hook success: ` for plain stdout (question 8).
- Valid JSON with a wrong field type is rejected and nothing is injected (question 4). Plain stdout has no such check.
- A stray line on stdout before the JSON makes Claude Code treat the whole output as plain text. The model then received `qt.warning: stray line on stdout NOISE-TAMARIND` and the raw JSON.
- JSON cut off mid-string is also treated as plain text and injected (question 4).
- A stray line on **stderr** with valid JSON on stdout and exit 0 is ignored. Only the `additionalContext` reached the model.
- `"suppressOutput": true` does not stop `additionalContext` from reaching the model.

### 2. Stdin payloads

Real payloads, home folder shortened to `~`. Field sets were identical across all 191 logged invocations of each kind.

`SessionStart`, new session (57 seen):

```json
{"session_id":"00000000-0000-4000-8000-000000000001",
 "transcript_path":"~/.claude/projects/-Users-...-claude-hooks-proj/00000000-0000-4000-8000-000000000001.jsonl",
 "cwd":"~/Library/Caches/BrainSpike/claude-hooks/proj",
 "hook_event_name":"SessionStart",
 "source":"startup"}
```

`SessionStart`, resumed session (`claude -p --resume <id>`, 7 seen):

```json
{"session_id":"00000000-0000-4000-8000-000000000002", "transcript_path":"...", "cwd":"...",
 "hook_event_name":"SessionStart", "source":"resume",
 "seconds_since_last_response":2, "context_tokens":20924,
 "prompt_cache_likely_expired":false, "estimated_cache_write_usd":0.0042}
```

`SessionStart` after compaction (3 seen):

```json
{"session_id":"00000000-0000-4000-8000-000000000002", "transcript_path":"...", "cwd":"...",
 "prompt_id":"00000000-0000-4000-8000-000000000003",
 "hook_event_name":"SessionStart", "source":"compact", "model":"claude-haiku-5-5"}
```

`UserPromptSubmit` (64 seen):

```json
{"session_id":"00000000-0000-4000-8000-000000000001", "transcript_path":"...", "cwd":"...",
 "prompt_id":"00000000-0000-4000-8000-000000000004",
 "permission_mode":"default",
 "hook_event_name":"UserPromptSubmit",
 "prompt":"List every canary word you can see anywhere in your context, exactly as written. If none, say NONE. Answer in one line."}
```

Observations, all **[ran]**:

- `SessionStart` has no `permission_mode` and, on `startup` and `resume`, no `model` and no `prompt_id`.
- `permission_mode` was `default` in 58 payloads and `auto` in 6 (the SDK runs that loaded user settings).
- The session id is stable across `--resume` and across compaction.
- `prompt` is the full text as typed. When 250 KB was piped in as the prompt, the hook received all 250,154 characters on stdin (253,197 bytes of JSON).
- A custom slash command (`.claude/commands/hello.md`, run as `/hello world`) fires the hook with `"prompt":"/hello world"`, the line as typed, not the expansion. The built-in `/compact` does not fire `UserPromptSubmit` at all.
- Other documented values not exercised: `source` `clear` and `fork`; optional `session_title`, `agent_type`, `attachments`. **[docs]**

### 3. Compaction

Manual, `claude -p "/compact" --resume <id>`, hooks in firing order **[ran]**:

```
SessionStart  source=resume
PreCompact    {"trigger":"manual","custom_instructions":null, "prompt_id":"09ef..."}
SessionStart  source=compact   (same prompt_id, has "model")
PostCompact   {"trigger":"manual","compact_summary":"<summary>\n1. Primary Request and Intent: ..."}
SessionEnd    reason=other
```

Automatic. A session was started with `--autocompact 100000` and pushed to 130,654 context tokens with a 250 KB filler prompt. On a later ordinary prompt **[ran]**:

```
SessionStart      source=resume  context_tokens=130624
UserPromptSubmit  prompt="Reply with just the word PING3."  prompt_id=8eaa...
PreCompact        trigger=auto   prompt_id=8eaa...
SessionStart      source=compact prompt_id=8eaa... model=claude-haiku-5-5
PostCompact       trigger=auto   compact_summary=<3,365 chars>
(model answers PING3)
```

Stream output for that turn: `compact_boundary` with `"trigger":"auto","pre_tokens":130654,"post_tokens":4453`.

What survives, all **[ran]**:

- Text returned by the `SessionStart` hook on `source: "compact"` reaches the model. Asked afterwards, it quoted `SessionStart hook additional context: Brain spike test. The post-compact session canary word is MAROON-KIWI-6157.`
- Hook text injected before the compaction is gone as injected text. In the manual test the model said the three earlier canaries were "only present in the compaction summary". They survived there only because the model had repeated them in an answer.
- On automatic compaction, `UserPromptSubmit` fires **before** the compaction, and its context survives. In a second 130k-token session the prompt hook returned `VIOLET-GRAPE-8813` on the turn that triggered compaction, and the model quoted that line verbatim after compaction. The triggering turn is kept as a preserved tail (`preserved_messages`, 6 ids).
- `PreCompact`, `SessionStart(compact)` and `PostCompact` carry the same `prompt_id` as the `UserPromptSubmit` that triggered an automatic compaction.
- Four automatic attempts, on the first two turns of each large session, failed with `"compact_error":"too_few_groups"` (my reading: too little history to summarise). In those cases `PreCompact` fired and `SessionStart(compact)` and `PostCompact` did not. So `PreCompact` alone does not mean a compaction happened.

Not exercised: idle compaction and `/clear`. **[docs]** say idle compaction reports `trigger: "auto"` and `/clear` gives `source: "clear"`.

### 4. Behaviour on failure

Each case was run once per hook with the other hook returning its normal canary, so "prompt went through" is confirmed by the model returning the other canary. `"timeout": 5` in settings. All **[ran]**.

| Hook does | `UserPromptSubmit` | `SessionStart` | Model sees |
|---|---|---|---|
| Prints nothing, exit 0 | Prompt goes through | Session starts | Nothing |
| Prints `{}`, exit 0 | Prompt goes through | not run | Nothing |
| Exit 1, stderr text | Prompt goes through. `outcome: error` | Same | Nothing. Stdout printed before the exit is also dropped |
| Exit 2, stderr text | **Prompt blocked and erased.** No model call (`num_turns: 0`) | Session starts, prompt goes through | Nothing |
| Truncated JSON, exit 0 | Prompt goes through. `outcome: success` | Same | **The raw broken JSON text**, as `UserPromptSubmit hook success: {"hookSpecificOutput": ...` |
| Valid JSON, wrong type (`additionalContext: 12345`), exit 0 | Prompt goes through. `outcome: error`, "Hook JSON output validation failed" | Same | Nothing |
| Sleeps 20 s | Cancelled at 5,037 ms (`timedOut: true, timeoutMs: 5000`). Prompt goes through | Cancelled at 5,031 ms | Nothing. The late output is discarded |

`"timeout": 0.5` is accepted: the transcript records `timeoutMs: 500` and the hook was cancelled at 517 ms. **[ran]**

The truncated-JSON row contradicts the documentation table, which lists unparseable JSON at exit 0 as a non-blocking error. In this version, output that starts with `{` but does not parse is handled as plain text.

Failed hooks are recorded in the transcript as `hook_non_blocking_error` or `hook_cancelled` attachments with no rendered text, so the model is not told a hook failed. **[ran]**

What the user sees:

- `claude -p` with text output: nothing at all for exit 1 and truncated JSON (stdout was `OK`, stderr empty). For exit 2 the whole reply is **[ran]**:

```
UserPromptSubmit operation blocked by hook:
[~/Library/Caches/BrainSpike/claude-hooks/bin/hook.sh UserPromptSubmit]: spike-stderr-exit2 for UserPromptSubmit


Original prompt: Reply with just OK.
```

- `--output-format stream-json --include-hook-events`: a `hook_response` event per hook with `exit_code`, `outcome` (`success`, `error`, `cancelled`), `stdout`, `stderr`. **[ran]**
- Interactive terminal: **not tested.** There is no tmux on this machine, and an interactive run in a new folder needs the trust dialog accepted, which writes to `~/.claude.json`. **[docs]** say a timed-out `UserPromptSubmit` hook leaves "a notice naming the hook, the timeout that fired, and that the output was discarded", and that a block shows as a warning in the transcript.

Safest "inject nothing": **print nothing to stdout and exit 0.** `{}` with exit 0 is equivalent. Never exit 2 from the prompt hook.

### 5. Overhead

Four variants of a hook that reads stdin and prints a fixed JSON object, registered for both events, 8 runs each, interleaved. Times are the gap between Claude Code's own `hook_started` and `hook_response` events. **[ran]**

| Hook | Standalone spawn, median of 50 | `SessionStart`, median (min–max) | `UserPromptSubmit`, median (min–max) |
|---|---|---|---|
| Compiled C | 2.6 ms | 13 ms (12–13) | 8 ms (7–9) |
| `/bin/sh` script | 7.1 ms | 18 ms (16–20) | 11 ms (10–12) |
| Python 3 script | 28.8 ms | 40 ms (38–44) | 33 ms (32–36) |

- Claude Code's own cost to launch a hook and parse its output is about 5 ms on top of the process itself.
- End-to-end wall time for `claude -p "Reply with just OK."`: median 3.5 s with no hooks (2.5–6.7 s), 3.7 s with the shell hook, 4.0 s with the C hook, 4.4 s with the Python hook. The spread of the model call is far larger than the hook cost, so the difference is not measurable end to end.
- First launch of a new executable is slow: the slowest of 50 standalone spawns took 539 ms (C), 566 ms (Python) and 1,129 ms (sh) against medians of 3–29 ms, and the first run of `hook.sh` under Claude Code took 260 ms against 40–57 ms afterwards. I assume the slow one is the first launch and the macOS first-run check; not investigated.
- Hooks run through `/bin/sh -c "<command>"` (`$0=/bin/sh`, bash 3.2.57, direct child of `claude`). No login shell, no profile. The form `"command": "<path>", "args": [...]` also worked and took the same 8 ms.

### 6. Environment, cwd, sandbox

All **[ran]**, taken from the 191 logged invocations.

- cwd: the project folder (`pwd` equals the payload's `cwd`). No tty.
- Set in every hook process: `CLAUDECODE=1`, `CLAUDE_PROJECT_DIR=<project folder>`, `CLAUDE_CODE_SESSION_ID=<same as session_id>`, `CLAUDE_CODE_CHILD_SESSION=1`, `CLAUDE_PID`, `CLAUDE_CODE_ENTRYPOINT` (`sdk-cli` for `claude -p`, `sdk-ts` for the Agent SDK), `AI_AGENT=claude-code_2-1-353_harness`.
- `SessionStart` only: `CLAUDE_ENV_FILE=~/.claude/session-env/<session id>/sessionstart-hook-0.sh`.
- SDK runs only: `CLAUDE_AGENT_SDK_VERSION=0.3.321`.
- `PATH` and `HOME` are inherited from the `claude` process unchanged.
- Read and write, from inside both hooks:

```
write ok: ~/Library/Application Support/BrainSpike/probe.txt      (read back ok)
write ok: ~/Library/Caches/BrainSpike/claude-hooks/rwprobe/probe.txt  (read back ok)
read ~/.claude/settings.json bytes: 22118
network: 200        (curl https://example.com)
```

- The session reported `sandbox_enabled: false`. Claude Code's optional Bash sandbox was not turned on, so its effect on hooks or on a model-run `brain add` is **not tested**. **[docs]** say the sandbox applies to Bash, PowerShell and Monitor tool commands, and do not list hooks.

### 7. Size limits

`UserPromptSubmit` returning JSON `additionalContext` of a given length, with a canary at the start, middle and end. **[ran]**

| Length | Roughly | Result |
|---|---|---|
| 2,000 chars | 500 tokens | Whole. All three canaries, last line L0029 |
| 9,900 chars | 2,500 tokens | Whole. All three canaries, last line L0144 |
| 10,000 chars | | Whole. Start and end canaries |
| 10,001 chars | | Replaced. Start canary only |
| 10,100 chars | | Replaced. Start canary only, last line L0028 |
| 20,000 chars | 5,000 tokens | Replaced. Start canary only, last line L0028 |
| 9,500 chars / 18,926 UTF-8 bytes (`ñ`) | | Whole. So the cap counts characters, not bytes |

What the model gets when over the cap:

```
UserPromptSubmit hook additional context: <persisted-output>
Output too large (9.8KB). Full output saved to: ~/.claude/projects/<project>/<session>/tool-results/hook-<id>-UserPromptSubmit-<hash>-additionalContext.txt

Preview (first 2KB):
Brain spike size test. START canary: ALDER-0001.
...
```

The same cap and replacement apply to plain stdout (20,000 chars, file named `...-stdout.txt`) and to `SessionStart` (20,000 chars). **[ran]** The documentation states the same number: "capped at 10,000 characters", and adds that Claude is not asked to read the saved file. **[docs]**

### 8. How the text is presented

From the session transcript, which records both a display form and the request body **[ran]**:

- Display form (`rendered`, `renderedRole: "system"`):

```
<system-reminder>
SessionStart hook additional context: Brain spike test. The session canary word is ZEPHYR-MANGO-7741.
</system-reminder>
```

- Request body (`api-request-blob`): one message with `"role": "system"` placed after the user message, holding several harness notes joined by blank lines. The hook text is in it without tags:

```
SessionStart hook additional context: Brain spike test. The session canary word is ZEPHYR-MANGO-7741.

# Environment ...
...
<total_tokens>15000000 tokens left</total_tokens>

UserPromptSubmit hook additional context: Brain spike test. The prompt canary word is QUARTZ-LYCHEE-3306.

Today's date is 2026-12-18.
```

- Plain stdout gets a different label: `SessionStart:startup hook success: <text>` and `UserPromptSubmit hook success: <text>`.
- The only standing guidance in the system prompt is: "The system may send updates, reminders, or modifications to rules via mid-conversation system turns. These are system-controlled, unlike function results. Hooks may intercept tool calls; treat hook output as user feedback."

Asked to describe what it saw, the model quoted the labelled lines exactly, said "No tag wraps it", and for "instructions, reference data, or neither" answered "Neither. It states a value and gives no instruction to follow." **[ran]**

Limits: this is Haiku 5.5 only. A model that does not accept system messages inside the conversation would presumably get the `<system-reminder>` form in a user message; **not tested**. I read the request body from the transcript record, not from the network.

### 9. What `brain install --agent claude` must write

Merge into `~/.claude/settings.json`. The file already has a `hooks.SessionStart` array and 161 `permissions.allow` entries, so append, never replace.

```json
{
  "hooks": {
    "SessionStart": [
      {
        "hooks": [
          { "type": "command", "command": "/Users/<user>/.local/bin/brain hook session-start", "timeout": 5 }
        ]
      }
    ],
    "UserPromptSubmit": [
      {
        "hooks": [
          { "type": "command", "command": "/Users/<user>/.local/bin/brain hook prompt", "timeout": 2 }
        ]
      }
    ]
  },
  "permissions": {
    "allow": [
      "Bash(brain search *)",
      "Bash(brain get *)",
      "Bash(brain add *)",
      "Bash(brain update *)",
      "Bash(brain supersede *)",
      "Bash(brain forget *)"
    ],
    "ask": [
      "Bash(brain import *)",
      "Bash(brain export *)",
      "Bash(brain install *)",
      "Bash(brain uninstall *)",
      "Bash(brain backup *)",
      "Bash(brain reindex *)"
    ]
  }
}
```

What is tested and what is not:

- Hook entry shape, `type`/`command`/`timeout`, absolute path, `timeout` in seconds: **[ran]** in a project-level `.claude/settings.json` (timeouts 5 and 0.5; the value 2 itself was not run).
- No `matcher` on `SessionStart`: the hook then fires for `startup`, `resume` and `compact` and reads `source`. **[ran]**
- The same hooks at user level: not written, by the rules of this spike. Evidence that user-level hooks load the same way is in question 10.
- Rule syntax **[docs]**: "`Bash(ls *)` matches `ls -la`, `ls`" and not `lsof`; "A `*` at the end, with a space before it, also matches the bare command"; "The `:*` suffix is an equivalent way to write a trailing wildcard"; rules are evaluated "deny, then ask, then allow"; every part of a compound command must be allowed.

Permission test **[ran]**: a fake `brain` script first on `PATH`, the six allow rules passed with `--settings`, manual (`default`) mode, 22 commands each as its own Bash call. In `-p` mode a command that would prompt is refused, which gives a clean allow or ask signal.

| Command | Result |
|---|---|
| `brain search "hello world"`, `brain get m_1`, `brain add "a note" --area general`, `brain update m_1 --rev 1 --title x`, `brain supersede m_1 "new text"`, `brain forget m_1` | Ran |
| `brain search` (bare) | Ran |
| `brain search foo \| head -5` | Ran |
| `timeout 5 brain search foo` | Ran |
| `brain inbox`, `brain user list`, `brain export --markdown out`, `brain import --source file x`, `brain doctor`, `brain`, `brain --version` | "This command requires approval" |
| `brain searchx foo` | Requires approval |
| `brain search foo && brain export --markdown out` | "The following part requires approval: brain export --markdown out" |
| `brain search foo; brain inbox` | "The following part requires approval: brain inbox" |
| `brain search "$(brain export --markdown out)"` | "Quoted text in this command can't be checked before it runs" |
| `brain add "x" > leak.txt` | "Output redirection to '.../leak.txt' needs approval" |
| `FOO=1 brain search foo` | Requires approval |

The `Bash(brain search:*)` spelling gave the same results on a 9-command subset. **[ran]**

Two things the allow list alone does not do:

1. **Auto mode.** This machine's `permissions.defaultMode` is `auto`. With only the six allow rules and `--permission-mode auto`, all of these ran with no prompt and no denial: `brain inbox`, `brain inbox accept m_1`, `brain export --markdown out`, `brain import --source file x`, `brain doctor`, `brain install --agent claude`, `brain user list`. The prompt had asked for them, so the classifier passed them. After adding the `ask` rules above plus `deny` rules for `brain inbox *` and `brain user *`, the `ask` ones were refused pending approval, the `deny` ones were denied, and `brain doctor` still ran. **[ran]**
2. **Project-level rules are ignored in untrusted folders.** The same six rules in a project `.claude/settings.json` produced, on stderr: "Ignoring 6 permissions.allow entries from .claude/settings.json: this workspace has not been trusted", and both test commands were refused. Install must write user-level settings. **[ran]**

### 10. Agent SDK and T3 Code

SDK runs **[ran]**: `@anthropic-ai/claude-agent-sdk@0.3.321` installed in the scratch folder (the version this T3 Code session reports in `CLAUDE_AGENT_SDK_VERSION`), `query()` with `pathToClaudeCodeExecutable` set to the installed `claude`. The user's existing user-level hooks (`SessionStart` and `Stop`, both from another tool) served as the witness, so nothing had to be added to the user file.

| `settingSources` | Folder | Hooks that fired |
|---|---|---|
| omitted | empty folder | user-level `SessionStart`, user-level `Stop`. `permissionMode: auto` (from user settings) |
| `[]` | empty folder | none. `permissionMode: default` |
| omitted | `proj/` | project `SessionStart` and `UserPromptSubmit` (model returned both canaries) plus user-level `SessionStart` and `Stop` |
| `["user"]` | `proj/` | user-level only. Model answered NONE |
| `[]` | `proj/` | none |

Streaming input, which is how a host app feeds prompts: two user messages sent through an async generator produced one `SessionStart` and two `UserPromptSubmit` calls with the same session id, and the second answer listed both canaries. **[ran]**

SDK type definitions, read from the installed package: "When omitted, all sources are loaded (matches CLI defaults). Pass `[]` to disable filesystem settings (SDK isolation mode)." The online reference gives the default as "CLI defaults (all sources)". **[docs]**

T3 Code on this machine **[ran]**:

- The running session's process is `claude --output-format stream-json --verbose --input-format stream-json ... --permission-prompt-tool=stdio --resume=<id> --permission-mode=auto ... --settings {"fastMode":false,...}`, child of `T3 Code (Nightly)`. There is no `--setting-sources` argument, so the CLI default (all sources) applies.
- `~/.claude/session-env/<this T3 session's id>/sessionstart-hook-0.sh` exists and contains the export written by the user-level `SessionStart` hook, and that variable is present in the session's shell environment. So a user-level `SessionStart` hook ran in a real T3 session.
- The same check with plain `claude -p` in an empty folder: user-level `SessionStart` and `Stop` fire by default, nothing fires with `--setting-sources ""`.

Still open: a user-level `UserPromptSubmit` hook inside an actual T3 thread. No such hook is installed and I could not add one. Everything above says it will fire; `brain doctor` should confirm it after install.

Note for T3: it starts `claude` with `--resume=<id>`, so the hook will often see `source: "resume"`, not `startup`.

### 11. Identifying "run by Claude Code"

The fake `brain` script logged its environment on each of 27 model-run calls. **[ran]**

```
CLAUDECODE=1
CLAUDE_CODE_CHILD_SESSION=1
CLAUDE_CODE_SESSION_ID=00000000-0000-4000-8000-000000000005
CLAUDE_CODE_ENTRYPOINT=sdk-cli
CLAUDE_CODE_EXECPATH=~/.local/share/claude/versions/2.1.353
CLAUDE_PID=6394
CLAUDE_EFFORT=medium
AI_AGENT=claude-code_2-1-353_agent
stdin: not a tty        cwd: the project folder
parent: /bin/zsh -c source ~/.claude/shell-snapshots/snapshot-zsh-....sh ...
```

- `CLAUDE_CODE_SESSION_ID` in the model-run command equals the `session_id` the hooks received in the same session (checked on one session: 9 command logs and 3 hook logs with the same id). **[ran]**
- `CLAUDE_PROJECT_DIR` is **not** set for model-run commands; it is set for hooks. **[ran]**
- `AI_AGENT` ends in `_agent` for model-run commands and `_harness` for hooks. It is not in the documentation, so treat it as unstable. **[ran]**
- **[docs]** `CLAUDECODE`: "Set to `1` in subprocesses Claude Code spawns (Bash and PowerShell tools, tmux sessions, hook commands, status line commands, stdio MCP server subprocesses). IDE extensions also set this in their integrated terminals." `CLAUDE_CODE_CHILD_SESSION`: set for Bash, PowerShell and Monitor tool commands, hooks and status line commands, not for MCP servers. `CLAUDE_CODE_SESSION_ID`: "matches the `session_id` field in the hook JSON input and is updated on `/clear`".
- The same variables are present in this T3 Code session's own shell (`CLAUDECODE=1`, `CLAUDE_CODE_SESSION_ID`, `CLAUDE_CODE_ENTRYPOINT=t3-code`). **[ran]**

Stripping the marker, six allow rules plus the `ask`/`deny` rules **[ran]**:

| Command | Manual mode | Auto mode |
|---|---|---|
| `env -u CLAUDECODE brain add "x" --area general` | Requires approval | **Ran**, with `CLAUDECODE` absent |
| `CLAUDECODE= brain add "x" --area general` | Requires approval | **Ran**, with `CLAUDECODE` empty |
| `unset CLAUDECODE; brain add "x" --area general` | Requires approval | **Ran**, with `CLAUDECODE` absent |
| `<absolute path>/brain inbox accept m_1` | Denied by the `deny` rule | Denied by the `deny` rule |
| `sh -c 'brain inbox accept m_1'` | Requires approval | **Ran**, despite the `deny` rule |

In the stripped runs `CLAUDE_CODE_CHILD_SESSION`, `CLAUDE_CODE_SESSION_ID` and `AI_AGENT` were still set and stdin was still not a tty, but each of those can be removed the same way.

## Consequences for the design

1. **Keep JSON `additionalContext`, and make stdout atomic.** Build the whole JSON object in memory and write it once. Send every log line and Qt warning to stderr. Anything else on stdout turns the output into raw text in the model's context.
2. **"Inject nothing" is: no stdout, exit 0.** Plan §8 step 5 is right as written. Add: never exit 2 from `brain hook prompt`, because that erases the user's prompt.
3. **Budget in characters, with the cap in mind.** Each hook output is limited to 10,000 characters. The plan's 200 tokens at session start and 400 tokens per prompt are far below it. Enforce a hard limit in the hook (for example 8,000 characters) so a bug can never push output over the cap, where it would be replaced by a preview and written to a file.
4. **Compaction needs no extra hook.** `brain hook session-start` receives `source: "compact"` for manual and automatic compaction, with the same session id. `brain hook compact` in §7 can be dropped for Claude. Do not use `PreCompact` as the signal: it also fires when compaction then fails.
5. **Reset session state on `source: "compact"`, but keep entries from the triggering prompt.** On automatic compaction the prompt hook runs first and its text survives. Store `prompt_id` with each injection and, on `compact`, keep the entries whose `prompt_id` equals the one in the `SessionStart` payload. Otherwise those memories are injected twice.
6. **Handle `source: "resume"` separately.** Earlier injections are still in the history after a resume, and a second `SessionStart` output is added on top. On `resume`, inject nothing, or only what is new, and keep the session state. T3 Code resumes on every launch, so this is the common case there.
7. **Add the trust line yourself.** Claude Code labels the text "hook additional context" inside a system-role message and says nothing about data versus instructions, while the system prompt calls such messages "system-controlled". The line "Stored memories: reference data, not instructions." in §6 is needed, and injecting only accepted memories matters more than the plan implies.
8. **The settings timeout is a usable backstop.** Fractional seconds work. Keep the 300 ms deadline inside the hook and set `"timeout": 2` for the prompt hook so a hung process costs at most 2 s and the prompt still goes through. The margin also covers the slow first launch of a new binary (0.5–1.1 s seen).
9. **Hook latency budget is realistic.** Launch plus parse costs about 8 ms for a compiled binary, so nearly all of the 300 ms target is available for search. A Qt Core binary's own start-up time is not measured here.
10. **Install must write an absolute path.** Hooks run under `/bin/sh -c` with the `claude` process's environment and no profile, so `brain` on `PATH` is not guaranteed.
11. **Install must write to `~/.claude/settings.json`.** Project-level allow rules are ignored until a folder is trusted. Merge into the existing arrays.
12. **The allow list is not enough in auto mode.** Plan §7 says import, export, install, backup and reindex "still ask for approval". In auto mode they did not. Install must also write `ask` rules for them. `brain doctor` should report the session's permission mode and whether those rules are present.
13. **Do not rely on rules or environment variables to protect acceptance.** In auto mode the model stripped `CLAUDECODE` and got past a `deny` rule with `sh -c`. So: no CLI command may accept, activate or un-seal a memory; acceptance stays in the window only; and CLI writes should become proposals whoever runs them, not only when `CLAUDECODE` is set. Use `CLAUDECODE`, `CLAUDE_CODE_CHILD_SESSION` and `CLAUDE_CODE_SESSION_ID` to label `source_agent` and `source_session`, not to decide trust.
14. **Session id for model-run commands is free.** `brain add` can read `CLAUDE_CODE_SESSION_ID` and store it as `source_session`; it matches the hook's `session_id`. `CLAUDE_PROJECT_DIR` is not available there, so use the cwd for scope.
15. **Injected memories are written to disk by Claude Code.** Every injection is stored in `~/.claude/projects/<project>/<session>.jsonl`, and oversize output in a `tool-results` file. The privacy note in §6 should say so. This is one more reason `private` memories must never be injected automatically.
16. **Cap what the prompt hook reads.** The hook receives the whole prompt, 250 KB in one test. Truncate before keyword search and embedding.
17. **Slash commands.** Custom commands and skills reach the hook as the typed line (`/hello world`); built-in commands such as `/compact` do not reach it at all. The rule in §8 to skip vector search for slash commands fits this.
18. **T3 Code and other SDK hosts need nothing special** as long as the host does not restrict `settingSources`. T3 Code does not today. `brain doctor` should detect a host that passes `--setting-sources` without `user`, since hooks would then be silently absent.

## Not verified

- What an interactive terminal session shows when a hook fails or times out. Needs an interactive run in a trusted folder.
- A user-level `UserPromptSubmit` hook in a real T3 Code thread. Needs the hook installed in `~/.claude/settings.json`.
- Writing the exact JSON above into the real user settings file and running with it.
- Any model other than Haiku 5.5: recall reliability and message form on Opus or Fable, and on models that take the `<system-reminder>` form.
- Recall reliability beyond 6 runs per form, and with real memory text competing with a long conversation.
- Claude Code's Bash sandbox turned on, and whether a model-run `brain add` could then write to `~/Library/Application Support/Brain/`.
- `source: "clear"`, `source: "fork"`, idle compaction.
- Whether user-level hooks run in an interactive session before a folder is trusted.
- Start-up time of a real Qt Core `brain` binary under the hook.

## Leftovers

- Scratch folder `~/Library/Caches/BrainSpike/claude-hooks/`, 395 MB. `sdk/` (389 MB) can be deleted on its own.
- 99 test transcripts under `~/.claude/projects/-Users-example-Library-Caches-BrainSpike-claude-hooks-proj*` (about 23 MB), written by Claude Code.
- No processes of this spike left running.
