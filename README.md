# Brain

A local memory library for everyday life and project work. The Qt Quick app, command line, and Codex and Claude Code hooks use the same SQLite store. Start with **New memory**. The library works without an account, a model, or an agent.

## Using the app

Brain follows the system’s light or dark appearance, including both maps. Changing appearance keeps the current selection and view.

- **The window** opens where you left it, at the size you gave it, or smaller if the screen is too small now. If that place was on a monitor that isn't connected, it opens in the middle of the current screen and goes back once the monitor is connected again. Full screen doesn't change the size or place.
- **Browse** opens the full list beside the map. Typing a search or choosing a topic also opens the list. With the search field empty, press ↓ or Return to browse from the keyboard. Escape closes an open memory first, then returns to the full map. Selections stay available across searches.
- **Search** is ready when the window opens. Use ⌘F on macOS or Ctrl+F elsewhere. Press Return to open the first match. Search results show matching words or “Related by meaning”. Common English and Spanish words like “to” are ignored when the query also contains useful terms. Supersede keeps the old note in Archive. Edits check revisions to avoid overwriting another change.
- **Short searches** like `brain cli` show notes containing both words when a full match is available. Brain can still find partial and related matches when there’s no full match. A GitHub CLI search recognizes both `gh` and `GitHub CLI`. The app groups lower-ranked results behind **Show more** when the top results score much higher. Expanding them also updates the map.
- **Narrow a search** with a project name. Try `gh cli usage in player`, `player gh cli usage` or `subtítulos en el proyecto player`. Brain recognizes a trailing phrase like “in Player” when it knows the project from visible memories or the current repository. Use `repo:player` or “on Player repo” to specify the project explicitly. Matching global preferences remain eligible.
- **Choose 3D or 2D** beside the zoom controls. Drag to rotate the 3D brain or pan the flat 2D graph. Scroll to zoom and use Reset view to fit the map. Brain remembers your choice, and whether the **Topics** panel is open. Switching views keeps your search, filters and selection.
- **Explore in 2D.** Connected memories cluster together. Hover over a dot to highlight its direct connections. Zoom in to see clickable titles where there is room. Sealed memories show their titles only on hover or when opened on the map.
- **Memory map** uses local embeddings when available to bring related memories closer, including across projects. Curved lines highlight nearby semantic neighbors. Colors and labels identify topics, and each project keeps its color as the library grows. Distances are approximate in both views. Unindexed notes use topic placement. With keyword search alone, the lines connect notes in the same topic.
- **Map labels** adapt to the height of the window. Choose **Other topics** to see smaller groups and select one to bring it onto the map. Larger collections get more weight and show their file count beside the shared folder name. Turn on **Settings → Privacy → Hide sealed folder names** to use generic labels for sealed collections on the main map.
- **Explore the map** by hovering over a label for its full name, clicking it to filter, or clicking a dot to read a note. In 3D, faint dots are on the far side. Brain can move toward an offscreen result or recalled memory. The map shows up to 700 dots, prioritizing live recalls, selections and matches. The list remains available for larger libraries. See [mesh credits](app/atlas/README.md).
- **Project grouping** recognizes imported task labels that start with a known project name followed by at least two more words. The longest matching project name wins. Project searches also use the name you specify to recognize older task labels. The original topic appears in the list and note details. Stored areas and privacy stay unchanged.
- **Live activity** highlights returned memories in orange, newly learned memories in green and updates in purple on both maps. The badge names the agent and the action. Click a learned or updated badge to open the first changed note. The window watches for saved Normal notes while open and skips earlier changes when it starts. A recall shows what Brain returned. It cannot tell whether the agent used it. The window remembers only the latest automatic delivery until you close it.
- **Copy for chat** combines the checked memories for you to paste. Selections persist across searches. Private notes need confirmation and sealed notes are excluded. The app never submits your selection to a provider.
- **Activity** (clock icon) opens on Saved. Suggestions are optional and stay out of agent recall until saved. They’re grouped by project and session with short previews. Use Show more for the full note. Save or dismiss one suggestion, or save a filtered group. Save all results applies across groups, including entries below the fold. Saved shows accepted suggestions that remain active. Sources separates imported headings, keywords and references. Claude imports use the original project folder stored with each note, including earlier batches. This grouping leaves the saved area and privacy level unchanged. Older Codex imports use task headings as a best-effort grouping when no session ID exists. Undo batch covers the entire original batch.
- **Settings → Controls** opens first. **Pause Brain** stops automatic recall and learning for all agents. Search and editing still work. Resume to restore your previous choices and process queued work. Pausing cannot retract context already shared or cancel a request already sent.
- **Notify about new suggestions** (on by default) shows a desktop notification when agents suggest notes, even while Brain is closed. Each learning batch or agent session becomes one notification. Click it to open **Activity → Suggestions** on that group. Dismissing it leaves the suggestions untouched. **Show suggestion text** is off by default, so notifications name the agent, the count and the project but no memory text. Private suggestions never show text. Use `brain notifications on|off|previews-on|previews-off` from the command line. After each learning run and agent proposal, the bundled `brain-cli` hands new suggestions to the Brain app to post, because macOS accepts notifications only from the app itself. They need the app bundle and appear only for the default data folder. Brain asks for permission when the window opens. Until then, macOS delivers them quietly to Notification Center.
- Each agent has three switches. **Recall** adds memories to sessions and prompts. **Learn** captures new conversation excerpts and processes them in the background. **Auto-save** saves eligible notes from learning. With Auto-save off, suggestions stay in Activity. Switching it back on restores your previous policy or starts with explicit preferences.
- **Settings → Learning** lets you choose what qualifies for auto-save. **Usage & limits** shows usage for the selected agent. Expand **Recent runs** to see individual requests.
- **Settings → Search** downloads a specific GGUF only on request. Granite 97M is the smaller option and did well in the local bilingual check. Each download is checked against a pinned hash. A switch keeps the old model active until indexing completes. Pause keeps partial progress. Brain catches up on missing entries at startup. If an update fails, choose Retry search update.
- **Project recall works automatically** in Git repositories, their subfolders and linked worktrees. Brain uses the main checkout’s normalized folder name to match normal notes in `project/<repo>`. Repositories with the same normalized name share an area. Explicit folder rules take priority.
- **Paired frontend and backend repositories** share a topic on the map when they sit under a named project folder. For example, `orchard/frontend` and `orchard/backend` both appear under Orchard. Each repository automatically recalls only its own project notes by default.
- **Share a convention between both repositories** by running `brain scope share-pair /path/to/orchard` and filing it in `project/orchard/shared`. The parent folder and both components can recall Normal notes in that area. Folder rules and exclusions still take priority. Check access with `brain scope test /path/to/orchard/frontend`. Run `brain scope unshare-pair /path/to/orchard` to remove the extra access without moving any notes.
- **Settings → Privacy** shows the last automatic delivery. Choose a folder to check what’s available or turn off project memories for that checkout and its worktrees. General notes and preferences remain available. Previous **Stop sharing** choices stay off. Choose the same folder to turn them back on.
- **Settings → Agent setup** copies short install, import and end-of-session prompts. Start with a dry run. An install changes the selected agent's hook JSON, preserves unrelated entries and saves a backup. It never grants trust or shell permissions. Review hooks in Codex with `/hooks` and start a new session. The doctor reports registration only. Sandboxed CLI calls may still require individual approval.

The app keeps notes and embeddings on this device. Any text recalled into an agent session can reach its provider. A folder rule is a relevance and privacy filter within Brain, and a process running as your user can still read local files or run owner commands. Keep credentials out of notes. Secret detection is best effort.

- **Normal** notes can appear automatically in allowed folders. Outside repositories, the default is `general` and `prefs`. The home folder itself allows every area.
- **Private** notes require an explicit lookup from a personal scope. Agent search needs `--private`. Direct lookup by ID also checks the scope. New notes under money, health, and people default to private.
- **Sealed** notes never appear in agent results or hooks. Owner commands such as history, backups and Markdown exports include sensitive content. Protect those files.

Agent search and direct lookup by ID return only active memories within their validity dates. After you archive or replace a memory, an agent with its old ID gets the same response as for a missing memory. You can still inspect its history.

## Writing and attaching files

Choose **New memory** or drop files or folders onto the library. Add a title and note if you like. Use the toolbar to turn selected lines into bullets, checklists or quotes. Return continues a list and a second Return ends it. Save with ⌘S on macOS or Ctrl+S elsewhere.

**Collections** appear automatically for folder drops and memories with multiple files. Existing notes keep their original privacy and attachments. On the memory map, a dot containing three smaller dots opens a collection. Choose a folder to explore it, or click a file on its 2D or 3D map. **View note** opens the original memory. **Edit** lets you change the note, privacy or attachments together.

Search returns a separate result for each matching document. Open a result to read the extracted text, jump to a matching passage when available or save a copy of the original. Brain suggests up to three related files within the collection using the folder, filenames and a sample of the extracted text. Connections are computed locally. They can be approximate. File results and links stay in the app.

Files can move between folders. Open the collection, choose **Edit**, then the folder icon on a file's row. Pick a folder or type a new one, then save. A loose file added to a saved collection starts in its top folder.

From the terminal:

```sh
brain files list                                       # collections and their IDs
brain files list ID                                    # files, with their folders
brain files add ID ~/Downloads/Lease.pdf --folder Contracts
brain files move ID Lease.pdf --folder Taxes/2026 --create
```

`--folder` takes a full path or just its end. `--create` allows a new folder. `add` needs the command bundled with the app and follows the limits below. To have an agent do this, ask it to. File names stay hidden from agents unless they pass `--on-behalf` with what you asked for. That flag relies on the agent being honest and isn't a security boundary.

Use the folder icon beside **Attach files** or drag a folder into the editor. Brain retains searchable paths such as `Records/2026/Receipt.pdf`. To extend an existing memory, open it and choose **Edit** first. Brain skips hidden items, links, app bundles and unsupported files. Identical contents share one copy per memory. Older attachments without paths appear together at the top level. Dropping their parent folder in Edit adds paths when names and contents match. Check the count and any skipped files before saving. Stop reading keeps completed files in the draft. Cancel discards the draft.

**Attach files** accepts PDF, PNG, JPEG, plain text, Markdown, CSV, JSON and HTML. Choose up to 64 files, 20 MiB each and 64 MiB total per memory. Saving keeps a local copy. Changes to the originals do not sync. Use **View text** to check what Brain can search and the download button to save a copy. To remove a file, edit the memory, remove the attachment and save. Archiving keeps the attachments.

Adding a file sets the memory to **Sealed**. The app can search filenames and extracted text. Agents never receive the file index, except names when you ask one to manage files with `brain files`. While a file is attached, automatic recall skips the entire memory, including its title and note. If you change privacy, explicit agent searches and lookups can return the title and note under the new setting. A blank note uses filenames as its text. Sealing controls access through Brain. Files and their text are stored unencrypted in the local database and its backups. Attachments can contain secrets, so only attach files you want to keep there.

On macOS, Brain reads PDF text and uses on-device text recognition for images and PDF pages without text. Recognition can miss or misread words. **Name only** means no text was readable. **Partial text** indicates skipped pages or truncated text. Brain reads up to 100 PDF pages and indexes up to 250,000 characters per file. On other platforms, images and PDFs are searchable by name.

## Automatic recall

Project qualifiers in a prompt narrow recall just as they narrow app and CLI searches. Folder permissions, sensitivity checks and the stricter recall thresholds still apply.

When local embeddings are available, Brain checks for agreement with the prompt before injecting weak keyword matches. A close paraphrase can qualify if it ranks first in both keyword and semantic search. Exact identifiers and distinctive project titles can also support a match.

At session start, Brain first tells the agent what Brain is: the user's memory, separate from the agent's built-in memory, with `brain search` before issues, PRs, commits and project conventions, `brain add` to save something, and whether to offer to save notes. This brief takes at most 290 bytes and is the same for every session-start budget, so a larger budget goes to preferences. When Brain recognizes a request to remember something, that prompt also explains `brain supersede` and the inbox. Brain then ranks eligible notes under `prefs`, plus preferences saved under the current project's `project/<repo>` area, by mentions of the current project and agent, then by preference type, user confirmation and recency, and fits the top entries into the rest of the opening message. To keep a preference to one project, move it there with `brain user update ID --area project/<repo>`. Outside a project, session start carries only preferences about how to talk to you, and the brief does not mention issues or pull requests. It shows only a preference's opening sentences about talking, and stops at the first one about anything else, such as reviews, tests or deleting files. Preferences load once per session, and again after a compaction. Each prompt can recall up to five saved memories within 1,200 bytes, with a 9,000-byte total until compaction. Brain skips revisions already shown.

Some prompts also get a one-line pointer, inside the same budgets. "Remember this", "put it in the brain" and their Spanish equivalents point the agent at `brain add` rather than its own memory. "Do you remember how…", "I told you" and "search the brain" point it at `brain search`. A request to file, open or write an issue, ticket or PR points it at `brain search` for conventions and recalls up to three preference, procedure or decision notes from the current project or `prefs` whose title or keywords name issues, tickets or PRs. These rules rarely share enough words with a request like "flag an issue" to pass the normal recall gate.

For short follow-ups like “go” or “yes, do that”, Brain can use the previous completed exchange as local search terms. This requires learning to be on, a matching provider, session and folder, and a queued reply from the last ten minutes. Brain uses up to 300 characters each from the question and reply. Only matching saved memories go into the hook response. This adds no provider calls and stores no conversation text in the session cache. Without a usable exchange, Brain searches the prompt alone.

Automatic recall favors specific phrases and omits weak secondary matches. For long notes, Brain looks for a complete sentence that fits the excerpt. Use search to see more results or read the full note.

## Background learning on macOS

Recall defaults to on for connected agents. Use `brain learning recall-off --agent codex` or `recall-on` to change it. Substitute `claude` for Claude. With Recall off, hooks exit silently. Learn can still capture excerpts if enabled. Switching either feature off leaves hooks and permissions in place.

Learning starts off for each provider. In **Settings → Learning**, choose **Set up learning** beside Codex or Claude. Preview the changes from the installed bundle with `brain learning enable --agent claude --dry-run` or `brain learning enable --agent codex --dry-run`. Omit `--dry-run` to install the hooks and the selected login helper. For Codex, approve the new Stop hook in `/hooks`. Start a fresh session. The existing prompt hook pairs the first 1,500 characters of each new prompt with the first 2,000 characters of its final reply. This covers all folders using the hooks. Brain drops detected credentials, never reads tool logs or transcripts, and keeps the queue in the local database, including in backups. Detection can miss secrets. Pause before sensitive conversations.

Each provider’s login helper checks every minute, including when the app and harness are closed. After 10 idle minutes it sends up to 12 pairs from one session and project, capped at 14,000 characters, to the originating provider. Codex runs an ephemeral extraction. Claude Code uses Haiku with a signed-in Claude subscription, no session persistence, no user settings, and no shell or MCP tools. The extraction calls cannot trigger another capture. Processed pairs leave the queue. Local digests prevent repeat extraction within the same project for 30 days. The worker removes incomplete pairs after a day. The queues, pause controls, save policies, and usage counters are independent. Both providers contribute to the same library. Recalled memories can be shared with either provider according to your folder and privacy rules.

Brain's usage limits are off by default, including after upgrading. In **Settings → Usage & limits**, select Claude for optional daily and weekly run limits. `brain learning limits --agent claude --daily 4 --weekly-runs 20` limits calls to four per rolling 24 hours and twenty per rolling seven days. Claude reports token counts including cache reads and writes. Brain has no reliable Claude subscription percentage. Failed attempts count toward the run limits.

For Codex, switch on any combination of daily runs (1–1,440 in a rolling 24 hours), weekly budget (0.25–100% in quarter-point steps), and the percentage of your account to keep in reserve (1–99%). Changing a limit takes effect on the next check. Switching it off preserves the value. Background learning and provider-assisted import previews share these limits. Codex's own restrictions and the 30-minute retry delay after failed extractions still apply.

Run `brain learning limits` to inspect the current settings. For example, `brain learning limits --daily 8 --weekly 2.5 --reserve 10` enables all three. Use `brain learning limits --daily off` to remove just the daily limit.

For Codex, Brain estimates usage from account-wide changes with a 0.25 percentage point minimum per run. Reporting lag and concurrent usage prevent an exact cap. Percentage limits require a weekly reading before sending. With a weekly budget, Brain holds the remaining budget during a run and until reset if the final reading fails. Without percentage limits, missing measurements do not block learning. Brain marks incomplete estimates and keeps provisional usage for up to seven days.

Choose a policy for each provider’s background learning in **Settings → Learning**. New installations start with review for everything (`brain learning review`). The preferences option (`brain learning auto`) saves only verbatim preferences beginning with “I prefer”, “I like”, “Prefiero” or “Me gusta”. Routine saving (`brain learning routine`) also accepts a complete sentence copied into both the note and the supporting quote. Auto-saved titles come from the note text. Preferences must come from the user's prompt. Brain files learned preferences under the project unless they explicitly apply globally. Neither mode edits or deletes existing memories. Sensitive notes, potential changes, instruction or similarity warnings and uncertain suggestions stay in **Activity → Suggestions**. An exact quote can still be mistaken or missing context. Manual imports and other agent proposals wait there until you choose to save or dismiss them.

If a captured excerpt reaches its length limit, Brain treats the last sentence as potentially incomplete. That sentence alone cannot authorize an automatic save.

**Activity → Saved → Undo save** moves a single unchanged auto-saved note to Archive, where it can be restored. Use **Undo batch** only to roll back a whole extraction. Attaching a file protects the memory from Undo and stops a batch rollback from moving any of its notes. You can still archive the memory yourself.

Use `brain learning status`, `pause`, `resume` or `disable` to inspect or manage the worker. Disabling unloads the login helper and retains queued work. Learning commands default to Codex. Add `--agent claude` to manage Claude. Use `brain uninstall --agent claude` or `brain uninstall --agent codex` separately to remove the respective recall and capture hooks.

Recent activity shows skipped entries and input and output token counts when available. A malformed response leaves the batch queued for retry. Brief or expired exchanges removed before extraction have a separate cumulative count. `brain learning status --json` also shows cached input tokens, the observed change in weekly account usage in percentage points when available, and the amount counted toward the budget. The percentage covers the whole account. Token counts describe the individual call.

## CLI

```sh
brain doctor
brain add "Use tabs in Makefiles" --area prefs --kind preference
brain inbox list
# Save the suggestion in Activity → Suggestions, then search for it
brain search Makefiles
brain scope test "$PWD"
brain install --agent codex --dry-run
brain import --source codex --limit 30 --dry-run
```

Use `--help` for the complete command list. Commands support JSON. The default add, update, supersede and forget commands only propose changes. Owner operations under `user` and `inbox` apply directly. Use `--rev` for edits based on a previous read. A hook can time out or return no results. Search explicitly for more detail.

Import reads local files only. Claude memory files are split by file, excluding indexes and CLAUDE.md. Codex MEMORY.md and memory_summary.md are split at Markdown headings through level three. Review these sections for mixed topics. Brain uses a project area for recognized Claude project folders, including T3 Code worktrees. Notes from the parent folder of paired frontend and backend repositories go to that pair's shared area. When the folder names no project, a note whose name or heading names exactly one known project goes there. Otherwise it falls back to general. Standalone file imports accept Markdown or a JSON array of memory fields and default to Private. Real imports take a backup, then add proposals in a single transaction. A dry run rolls back the transaction. Inspect counts and rejected items before proceeding. Use `brain import rollback BATCH` to reject pending items and archive accepted items that have not changed. An edited memory stops the rollback. Backups retain ten snapshots. No original source files are modified.

### Automatic privacy

Brain checks new Claude and Codex imports and background suggestions on this device. This check makes no additional provider calls. Import previews show counts by privacy level.

- **Normal** covers ordinary knowledge and preferences, in a project or in general. Links, paths, IDs and saying where a secret is kept are fine. Raw Codex task sections and notes in a guessed project area stay Private until refined or confirmed. A Normal suggestion still has to be saved before agents can recall it.
- **Private** covers personal, family or confidential details, email addresses, phone numbers, amounts of money, credentials written down with their value and text that tries to steer an agent. A provider's sensitive flag and private area settings also keep a note at least Private.
- **Sealed** covers recognizable identity documents, legal paperwork, medical records and similar high-risk material. Brain blocks provider-assisted refinement of batches containing sealed notes.

The local rules check English and Spanish words and common identifiers. They can miss sensitive details or protect a harmless note. Private and Sealed suggestions never auto-save. Existing recall switches and folder rules still apply.

For older imports, `brain privacy classify --dry-run` previews changes to unmodified Private notes without attachments. `brain privacy classify` backs up the library and applies them. It uses the original project folder, a corroborated task heading or a project you already keep notes in. Notes that stay Private still move to their project, so only that folder can reach them. `brain privacy undo --dry-run` shows how many changes can be reversed. `brain privacy undo` restores the previous areas and privacy of unchanged notes, skipping later edits.

### Recall budget

**Settings → Controls → Recall budget** sets how much recall may add to an agent's context. Session start carries the Brain brief and preferences, because there is no prompt yet to judge relevance by: 1,200 bytes by default, the brief plus about four short preferences. Each prompt may add up to 5 memories and 1,200 bytes, and a session up to 9,000 bytes until it is compacted. `brain budget` shows the values and their ranges. Change them with `brain budget --session-start-bytes N --prompt-bytes N --prompt-memories N --session-bytes N`, or restore the defaults with `brain budget reset`. Recalled text goes to the agent's provider, so larger budgets send more.

### Recall statistics

**Settings → Recall stats** shows how recall is used: prompts checked and how many found a memory, the memories recalled most for prompts, those added at session start, direct lookups, and memories automatic recall can reach but has never used. Preferences under `prefs` load at the start of every session in every folder, and project preferences in their own project, so they are listed separately from prompt matches.

Brain keeps counts only: memory IDs, agent names, triggers and dates, never prompts or excerpts. Hooks append events to a small queue in the cache folder, and the window or `brain stats` adds them to the library. `brain stats --days 7 --json` prints the report, which names only Normal memories. `brain stats off` stops counting and deletes the counts. `brain stats reset` clears them.

**Tokens** in the same report covers both sides of the cost. *Added to chats* estimates what session start, prompts and direct lookups put into an agent's context, at 3.5 bytes per token. It counts each text once, although an agent reads it again on every later turn, usually from cache. Sizes are counted from the version that added this, so older recall has no size. *Learning* is the exact count each provider reported for its background runs, including note checks. It comes from the learning history, so `brain stats off` and `brain stats reset` leave it in place.

### Comparing new and saved notes

**Activity → Compare** is optional. Brain sets matching suggestions aside here, outside Suggestions, Sources and group saves. You can leave them indefinitely. Saved notes stay active and pending suggestions stay out of agent recall. The tab shows short excerpts and highlights brief wording differences. Select **Read full note** for more context or **Across providers** for cross-provider pairs.

Comparisons run on this device and never send one provider’s data to another. They include active notes and pending additions, including private imports. Archived, superseded and sealed notes are excluded.

Brain skips unchanged sources and existing normalized title-and-body matches. It also skips an identical, substantial body with a different title when the project, area, privacy, kind, keywords and validity agree. It checks similar wording, related titles, differing values, and opposing language. When saved notes have current embeddings from the selected model, those can also surface related notes. These are suggestions. The checks can miss paraphrases, confuse unrelated values, or miss an exception buried in a longer note. Neither provider gets priority.

**Both valid** records that the pair can coexist. Once all comparisons for a suggestion are cleared, it returns to Suggestions or Sources without being saved. Editing a note reopens the comparison if the match remains. **Dismiss suggestion** rejects a pending note. **Archive note** moves the entire saved note to Archive, where it can be restored. Routine auto-save and CLI acceptance also skip or block held suggestions. Import previews report how many incoming notes would be held for comparison.

Use `brain reconcile --dry-run --json` to count pairs without writing anything. `brain reconcile --json` takes a backup if there are safe duplicates, archives untouched duplicate saved copies or dismisses redundant pending copies, and returns counts only. Automatic retrospective cleanup requires identical titles, text and matching metadata. User-confirmed and revised saved notes are never removed automatically. These local comparisons are computed from the current library, so they need no reimport or provider call.

Brain checks saved notes locally after changes, hourly while open and during enabled learning runs. Unless Brain is paused, it archives untouched Normal agent or import notes with an explicit expiry in the past or an identical saved copy with matching metadata and scope. It skips user-confirmed notes, replacements, attachments and notes with pending edits. Choose **Undo automatic archive** in Archive to restore one. A restored note stays protected from this cleanup.

Open a note to see possible conflicts or overlaps, expired dates and unusual project IDs. A fact or procedure describing a current release, deployment or temporary workaround may get a reminder after 30 days without an edit or confirmation. Age and suspected contradictions alone never trigger an archive. These hints stay local and require no review. Sealed notes are excluded. The read-only CLI report includes counts for `expired`, `possibly_outdated` and `unusual_project`.

### Checking saved notes for conflicts and stale facts

The local hints above compare wording, so they miss two notes that say opposite things in different words. When background learning is on, Brain also asks a model. It works in two ways:

- **From your chats.** When Brain extracts notes from a chat, it also sends the saved notes that chat was shown, up to 600 characters each, to the chat's own provider. That can be more of a note than the excerpt recall added. The model reports any note the chat overturned, such as "from now on keep one backup" against a saved "keep no backups". Brain accepts the report only with an exact quote from the chat.
- **In the background.** Brain groups each note with its closest neighbours and sends small batches of pairs that could be recalled together. It rereads a pair only after one of the notes changes. A pair becomes a question in Activity only when two separate reads agree. A single flag shows as a hint on the note's page. A pair the model gave no usable answer for is tried again a day later, then after two days, four and so on, up to a month.

Findings appear at the top of **Activity**, with the reason and both notes. Choose **Keep only this** to archive the other note, **Both are right** to keep both, or edit either one. If you're not sure, choose **Copy review prompt** and paste it into Codex or Claude Code in that project. The agent reads both notes in full, checks them against the project's code and records a pick with `brain checks recommend`. The card then shows its recommendation with the reason, and highlights the matching button. The decision stays yours, and editing either note discards the recommendation. As with `brain get`, an agent sees only the findings its folder can reach, and `brain checks` counts the others as `outside`. A folder rule that allows every area covers them all in one go. The agent that reviews the notes sends what it reads to its own provider. Brain never edits or archives a note because of a finding. Until you answer, recall marks the note "may be outdated" or "conflicts with" the other note's ID, so an agent knows to check. The other note is named only where the current folder can reach it.

In both cases, only active, current Normal notes without files or detected credentials are sent. Brain checks this again just before sending, and before it records, shows or settles a finding. **Background batches go to Claude, including notes that came from Codex, or to Codex when Claude learning is off.** If Claude reaches a limit or its sign-in fails, checks wait. They do not move to Codex. Checks count toward the same usage limits as learning. With no limits set, a batch runs about every ten minutes while there is something to check. With any limit set, it runs at most once a day, only when no chat is queued, and only if a run is left for the next chat. A limit of one run a day or a week therefore leaves no room for checks. Turn checks off with **Settings → Learning → Check saved notes** or `brain checks off`. `brain checks` shows progress and the open findings for the current folder. Add `--all` for the whole library.

The checks make mistakes. On a real library of about 460 notes, a single read was right about roughly 60% of the conflicts it flagged and all of the duplicates, which is why a second read is required and nothing changes without you.

A new suggestion that resembles a saved note asks the same kind of question, so **Copy review prompt** covers those cards too. The agent recommends the new suggestion, the saved note or both. The pick appears below the choices, and editing the saved note discards it.

### Auditing the whole library

Background checks only compare notes with each other. An audit has a capable agent read every note and check it against your repositories, GitHub and installed apps. It then archives outdated notes, merges duplicates and corrects wrong facts.

- **When you want one:** choose **Settings → Learning → Audit the whole library → Copy prompt** and paste it into Claude Code or Codex. The agent reports first and changes nothing until you approve.
- **On a schedule:** choose **Copy automatic prompt** and use it in a scheduled agent task, with the model set to a strong one. It saves clear fixes. A single change to a note you wrote or confirmed, or one that needs a decision, waits in Activity. A merge that needs you is only described in the agent's report, because Activity can't accept both sides together. Run an audit yourself to approve it.

- **To keep Activity clear:** schedule a task that tells a strong agent to run `brain audit --suggestions` and follow it. It decides the learned suggestions that nobody has to see, mostly from threads that agents ran: it saves the lasting ones, rewording them where that makes the lesson clearer, and dismisses the rest. It also checks the notes that Brain found contradicting, repeating or outliving each other. It corrects them where the evidence settles it, keeps both where both are right, and otherwise leaves the card for you with a recommendation. It reads only those suggestions and checks, and the notes of their projects, so it can run daily. `brain audit history` lists the recent runs, with the command that reverses each one that saved or dismissed something: saved notes move to Archive, and dismissed or reworded suggestions and settled checks return to Activity and stay there for you. Corrections to notes are a separate batch with its own undo command, which the agent reports. Preferences, imports, private suggestions and anything that needs your decision always wait for you. So does what the agent leaves for you, because it says what you want or can't be checked; later runs don't ask about it again. The automatic audit does this too.

Both prompts tell the agent to run `brain audit` or `brain audit --auto`, which prints the current instructions. A saved prompt therefore stays up to date with the app.

The agent uses three commands:

```sh
brain audit overview --json                 # areas, close pairs and broken links
brain audit notes --area project/brain --json
brain audit apply plan.json --model claude-opus-5-6 --approved "What you approved"   # or --auto; add --dry-run to rehearse
```

Before anything changes, Brain makes a backup. It skips notes that changed since the agent read them, and saves each finding completely or not at all. The result names the batch, and `brain inbox undo BATCH` reverses the whole audit.

`audit apply` refuses Haiku and Luna. The agent names its own model, so this catches a wrong setup but can't prove which model ran. An automatic run may ask for at most 50 changes, stops while Brain is paused, and leaves alone notes you restored, audits you undid or dismissed, and notes with a pending suggestion.

An audit sends notes from all projects to the agent's provider. It leaves out sealed notes, projects you excluded from recall, and notes that seem to contain a credential. Private notes are included only if you ask for `--private`, which `audit apply` needs too. Notes with attached files can be archived but not edited, because undo can't reverse an edit to them. Text from a private note never moves into a normal one. If you stopped sharing a project in an early version of Brain, its name wasn't stored, so audits leave out every project until you share that one again.

### Learning and project attribution

From every chat, Brain keeps what would make a later agent act differently: a trap, a choice with its reason, or a limit. It also keeps what you say about how you want things done from now on. It skips finished work, measurements and requests for the current task, so many chats add nothing. It also skips lessons that already wait in Activity.

Brain skips known next-message prediction requests, context handoffs and T3 agent relays. Scheduled T3 tasks and automatic status updates get no recall on their prompts, and Brain excludes them from learning.

There is one exception: threads that another agent starts in T3 Code, whether Claude or Codex runs them. You rarely type there, so Brain learns from the replies to agent messages and status updates. The text of a status update is never stored or sent, and replies under 300 characters are skipped. The same rules decide what is worth keeping, but only a reply counts as evidence. Brain files these lessons under the thread's Git project and never treats them as your preferences. They never save themselves, whatever your save policy. They wait in Activity for you or for a [scheduled agent](#auditing-the-whole-library). For Codex, Brain looks up who started a thread in T3 Code's local database, which it only reads. If a T3 Code update changes that database, those threads are skipped again and `brain doctor` says why under `t3_threads`.

An agent in a scheduled task can still run `brain search`. The next enabled worker run also clears recognized automated entries from the temporary queue. Saved notes and suggestions are unaffected. Recognition uses specific message prefixes and can miss future formats.

A final reply needs the same provider, session and turn ID as its prompt. A missing working folder on Stop keeps the project captured at submission. Relative paths and conflicting projects cannot complete a turn. Linked Git worktrees use the main checkout. If Git metadata is unavailable in a T3 checkout, Brain can suggest a project from the folder layout but keeps the resulting suggestion private and skips automatic saving. This fallback never grants folder access.

**Settings → Usage & limits → Recent runs** shows current waiting counts separately from historical counters. A prompt awaiting a reply can be an ongoing or interrupted turn. Brain never reconstructs it by reading transcripts.

**Settings → Privacy** shows which agents have recall enabled and how many private imports match a selected project. The folder counts describe eligibility. A private import remains excluded from automatic recall until its privacy is changed.

### Optional import cleanup

Use `brain import refine BATCH --dry-run` only with permission to send excerpts to the original provider. Brain routes Codex imports to Codex and Claude imports to Claude. Learning must be enabled for that provider. The entire original batch must still be pending, with at most 250 items and 48 KB of excerpts. The preview counts as one run against that provider’s limits. Brain uses Codex headings as context and skips reference lists and keywords. Claude files retain their project grouping and internal headings. Brain masks common local paths and checks for secrets. The preview records usage and caches a private draft locally without changing the inbox. Each suggestion needs an exact supporting quote from a source section. This check cannot guarantee that the interpretation is correct.

After approval, `brain import refine BATCH --preview ID` applies the cached draft without another call. Brain takes a backup and replaces the original pending sections in one transaction. Any changed source or new duplicate stops the replacement. Brain checks the source and the refined note for sensitive details. All refined suggestions wait for review. Undo the new batch to restore the originals. Original source hashes prevent repeated local imports from recreating the fragments.

## Building

Use CMake 3.21+, C++17, and Qt 6 with Core, Network, Quick, Quick Controls and Test. SQLite is vendored. The pinned llama.cpp submodule builds the local CPU helper. Qt Network is used for local IPC and the app's optional download. The hooks run locally. Each learning worker uses its own signed-in CLI for extraction. The embedding helper starts on demand, uses a local socket, and exits after ten idle minutes. The first 512 tokens of a long note are used for embeddings. Keyword search covers the full text.

```sh
git submodule update --init --depth 1
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The provider registry in `core/src/provider.cpp` defines identifiers, hook and session metadata, import formats, usage meters, settings keys and lock files. One launchd job, `local.brain.learning`, runs `brain learning run --all`, which starts a learning run for each agent with learning on. Adding a provider that uses a new CLI protocol also requires a runtime adapter. The learning tables accept new provider IDs without a schema change.

The macOS development bundle at `build/app/Brain.app` uses the installed Qt libraries. The standalone CLI is `build/cli/brain`. Keep the helper beside it. Use the same executable location for install and uninstall. Set both `BRAIN_DATA_DIR` and `BRAIN_CACHE_DIR` to isolate a profile. Override `CODEX_HOME` and `CLAUDE_CONFIG_DIR` before testing integrations.

### Installing the macOS app

After testing, run `cmake --build build --target install-brain` from the checkout you want to install. The target ad-hoc signs the app and both bundled tools, replaces `~/Applications/Brain.app` without keeping a backup, and reopens Brain only if it was running. It leaves agent hooks and library data alone.

The installer refreshes Brain’s Launch Services registration and compares the icon returned by macOS with the bundled artwork. A mismatch fails the command even if the app was already replaced. To retry the check or repair a generic launcher icon without reinstalling, run `cmake --build build --target refresh-brain-icon`.

See [the design](docs/plan.md), [core specification](docs/phase-1-spec.md), and [local verification](docs/verification.md). MCP, phone support, automatic transcript capture, sync, and distributable packages remain outside this MVP.
