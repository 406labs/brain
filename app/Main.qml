import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs as Dialogs
import QtCore

ApplicationWindow {
    id: win
    // Read once at launch, like the floating map below.
    readonly property var place: brain.windowPlace()
    width: place.width
    height: place.height
    Binding on x { when: place.x !== undefined; value: place.x }
    Binding on y { when: place.y !== undefined; value: place.y }
    minimumWidth: 990
    minimumHeight: 650
    // Saved when the window closes, hides or minimizes, and only what changed since it opened: a place
    // that was adjusted to the screens connected now doesn't replace the one from before.
    property size keptSize
    property point keptPosition
    property int lastVisibility: Window.Hidden
    onVisibilityChanged: {
        const left = win.visibility === Window.Hidden || win.visibility === Window.Minimized
        // Full screen isn't a place to come back to.
        if (left && (lastVisibility === Window.Windowed || lastVisibility === Window.Maximized)) {
            if ((width !== keptSize.width || height !== keptSize.height) && brain.saveWindowSize(width, height))
                keptSize = Qt.size(width, height)
            if ((x !== keptPosition.x || y !== keptPosition.y) && brain.saveWindowPosition(x, y))
                keptPosition = Qt.point(x, y)
        }
        lastVisibility = win.visibility
    }
    // Starts hidden when the floating map was left on; clicking the map opens it.
    // Read once at launch: later changes go through setFloating and showMap.
    visible: !brain.floatingMap().enabled
    title: "Brain"
    color: paper
    SystemPalette { id: systemColors }
    property bool dark: systemColors.window.hslLightness < systemColors.windowText.hslLightness
    readonly property color paper: dark ? "#152235" : "#ffffff"
    readonly property color ink: dark ? "#eef5ff" : "#152e4b"
    readonly property color muted: dark ? "#adc3dc" : "#506884"
    readonly property color accent: dark ? "#82baff" : "#175cc9"
    readonly property color accentInk: dark ? "#071c34" : "#ffffff"
    readonly property color accentHover: dark ? "#a4ceff" : "#104dab"
    readonly property color accentDown: dark ? "#68aaf6" : "#103e88"
    readonly property color edge: dark ? "#34485f" : "#dce6f0"
    readonly property color outline: dark ? "#506985" : "#c9d8ea"
    readonly property color subtle: dark ? "#101c2c" : "#f3f7fc"
    readonly property color hoverFill: dark ? "#213550" : "#eaf2ff"
    readonly property color selectedFill: dark ? "#264360" : "#e2efff"
    readonly property color warningInk: dark ? "#ffc982" : "#865016"
    readonly property color dangerInk: dark ? "#ff998d" : "#a23c2d"
    readonly property color healthy: dark ? "#54dfbd" : "#008569"
    readonly property color mapGround: dark ? "#0b1728" : "#eef6ff"
    palette.window: paper
    palette.base: paper
    palette.text: ink
    palette.windowText: ink
    palette.button: paper
    palette.buttonText: ink
    palette.highlight: accent
    palette.highlightedText: accentInk
    palette.placeholderText: muted
    palette.toolTipBase: ink
    palette.toolTipText: paper
    property int page: 0
    property alias settingsTab: settingsView.tab
    property bool inbox: page === 1
    property var library: []
    // Only the latest automatic delivery while this window is open. Never log prompt text.
    property var lastDelivery: null
    readonly property LiveAccess live: LiveAccess { host: win }
    property bool floating: brain.floatingMap().enabled
    readonly property alias floatingMap: floatingLoader.item
    readonly property bool mapFlat: memoryMap.flat
    readonly property bool mapByMeaning: memoryMap.byMeaning
    function setFloating(on) {
        const place = brain.floatingMap()
        if (!brain.saveFloatingMap(on, place.size)) return
        floating = on
        // The floating map stands in for this window; clicking it brings the window back.
        if (on) hide()
        // Closing the floating map while this window is hidden closes Brain, as closing its last window would.
        else if (!visible) Qt.quit()
    }
    function showMap() {
        if (visibility === Window.Minimized || !visible) showNormal()
        raise()
        requestActivate()
        if (editing) return
        navigate(0)
        if (live.ids.length) Qt.callLater(() => memoryMap.reveal(live.ids[0]))
    }
    onFloatingChanged: { brain.keepRunning(floating); brain.showInDock(visible || !floating) }
    onVisibleChanged: brain.showInDock(visible || !floating)
    Loader {
        id: floatingLoader
        active: win.floating
        sourceComponent: FloatingMap { host: win }
    }
    property bool detailOpen: false
    property bool readingNote: false
    readonly property bool collectionOpen: page === 0 && detailOpen && !editing && !readingNote &&
        (!!current.fileId || !!current.fileCount || documents.rows.length > 1 ||
         (documents.rows.length === 1 && documents.rows[0].name.includes("/")))
    function backFromDetail() {
        if (collectionOpen && collectionLoader.item && collectionLoader.item.back()) return
        if (readingNote) readingNote = false
        else if (detailOpen) detailOpen = false
        else clearSearch()
    }
    onDetailOpenChanged: if (!detailOpen) readingNote = false
    property bool optionsOpen: false
    readonly property var documents: brain.documents
    readonly property bool canAttach: editing && page === 0
    readonly property int characterCount: Array.from(body.text).length
    readonly property bool canSave: !documents.busy && characterCount <= 20000 &&
                                    (inbox || body.text.trim().length > 0 || documents.rows.length > 0)
    property bool retrySearch: false
    property string listHover: ""
    property var picked: []
    property string topic: ""
    property bool browseAll: false
    // Wait for the first lookup so typing never lights up the entire library.
    property bool searchApplied: false
    readonly property bool hasFilters: !!(topic || areaFilter.text || levelFilter.currentIndex || kindFilter.currentIndex)
    readonly property bool narrowed: hasFilters || (!!query.text.trim() && (page !== 0 || searchApplied))
    readonly property bool libraryList: page === 0 && !fresh && (browseAll || filtersOpen || narrowed)
    onLibraryListChanged: if (!libraryList) listHover = ""
    property bool hideSealedFolders: brain.hideSealedFolders()
    readonly property var mapColors: dark
        ? ["#64b2ff", "#d19aff", "#50dfc1", "#ffab69", "#ff82b0", "#b7df72",
           "#e2b598", "#9bb9ff", "#ff9382", "#5bd4f9", "#ae9bff", "#ffd672"]
        : ["#125ad4", "#9145cb", "#008579", "#d66018", "#be386e",
        "#547c24", "#83573e", "#4265a3", "#b54436", "#08759b", "#69458b", "#ad7310"]
    readonly property var mapTopics: rankTopics(library)
    property var mapSlots: brain.mapSlots()
    readonly property var clusters: groupsForMap(mapTopics, mapSlots)
    // Maps draw at most 700 memories. Keep the ones in first, such as a recall, in view.
    function mapClusters(first, narrowed) {
        if (library.length<=700) return clusters
        // A recall may refer to the oldest note, even inside a very large topic.
        const visibleIds = new Set()
        for (const id of first) {
            if (visibleIds.size >= 700) break
            if (topicById[id]) visibleIds.add(id)
        }
        if (!narrowed) {
            for (const c of clusters) {
                if (visibleIds.size >= 700) break
                visibleIds.add(c.ids[0])
            }
        }
        for (const rows of narrowed ? [filtered, library] : [library]) {
            for (const row of rows) {
                if (visibleIds.size >= 700) break
                if (topicById[row.id]) visibleIds.add(row.id)
            }
        }
        return clusters.map(c=>Object.assign({}, c, {ids:c.ids.filter(id=>visibleIds.has(id))})).filter(c=>c.ids.length)
    }
    function rankTopics(rows) {
        const byName = new Map(), collections = []
        for (const m of rows) {
            if (m.fileCount) {
                const sealed = m.sensitivity === "sealed"
                const name = sealed && (hideSealedFolders || !m.collectionRoot) ? "Sealed collection"
                    : m.collectionRoot || m.title || "Collection"
                // Each doubling adds one point. A large folder stays one pin.
                collections.push({name, ids: [m.id], weight: 1 + Math.log2(m.fileCount), files: m.fileCount})
                continue
            }
            const key = m.mapTopic || m.topic || "General"
            if (!byName.has(key)) byName.set(key, {name: key, ids: [], weight: 0})
            const group = byName.get(key)
            group.ids.push(m.id)
            group.weight++
        }
        const all = Array.from(byName.values())
        // A folder and a project may share a name but must filter independently.
        const used = new Set(byName.keys())
        for (const group of collections.sort((a,b) => a.ids[0].localeCompare(b.ids[0]))) {
            const base = group.name
            for (let n = 2; used.has(group.name); ++n) group.name = base + " (" + n + ")"
            used.add(group.name)
        }
        return all.concat(collections).sort((a,b) => b.weight - a.weight || a.name.localeCompare(b.name))
    }
    // A note's collection is keyed by its ID, so renaming or sealing its folder keeps the color.
    function colorKey(group) { return group.files ? "files:" + group.ids[0] : "topic:" + group.name }
    // Known topics keep their slot. New ones take a free one: topics from the front of the
    // palette and collections from the back, then both continue past its end.
    function assignColors(ranked, known) {
        const slots = Object.assign({}, known), used = new Set(Object.values(slots)), n = mapColors.length
        const next = () => { let i = 0; while (used.has(i)) ++i; return i }
        const last = () => { let i = n - 1; while (i >= 0 && used.has(i)) --i; return i < 0 ? next() : i }
        for (const files of [false, true])
            for (const g of ranked) {
                const key = colorKey(g)
                if (!!g.files !== files || slots[key] !== undefined) continue
                slots[key] = files ? last() : next()
                used.add(slots[key])
            }
        return slots
    }
    // Every topic gets its own color. Past the palette, hues follow the golden angle.
    function groupsForMap(ranked, known) {
        const slots = assignColors(ranked, known || {}), n = mapColors.length
        const color = i => i < n ? mapColors[i]
            : Qt.hsla((.09 + .618034 * (i - n)) % 1, dark ? .78 : .62, dark ? .7 : .4, 1).toString()
        return ranked.map(g => ({name:g.name, ids:g.ids, files:g.files || 0, color:color(slots[colorKey(g)])}))
    }
    // Saved, so a project keeps its color when another one outgrows it.
    function keepColors(rows) {
        const slots = assignColors(rankTopics(rows), mapSlots)
        if (Object.keys(slots).length === Object.keys(mapSlots).length) return
        if (brain.addMapSlots(slots)) mapSlots = brain.mapSlots()
    }
    readonly property var topicById: {
        let result = {}
        for (const group of clusters)
            for (const id of group.ids) result[id] = group
        return result
    }
    function openMemory(id) {
        openResult(filtered.find(m => m.id === id))
    }
    function openResult(row) {
        if (!row || delay.running) return
        guard(() => {
            readingNote = false
            select(row)
            detailOpen = true
            if (libraryList) resultList.positionViewAtIndex(filtered.indexOf(row),ListView.Contain)
        })
    }
    function togglePick(id) {
        if (delay.running) return
        picked = picked.includes(id) ? picked.filter(n => n!==id) : picked.concat([id])
    }
    function copyNotes(notes) {
        const send = approved => { if (brain.copyContext(notes, approved)) picked = [] }
        if (notes.some(n => n.sensitivity === "private"))
            confirm("Copy private memories?", "Your selection includes private text. Other apps may read your clipboard. Paste only where you want to share it.", "Copy selection", () => send(true))
        else send(false)
    }
    function filterTopic(name) {
        if (delay.running) { delay.stop(); loadRows("",false,true) }
        browseAll = false
        topic = topic === name ? "" : name
        detailOpen = false
        select(filtered[0])
    }
    function clearSearch() {
        delay.stop()
        browseAll = false
        expandedResults = false
        query.clear()
        areaFilter.clear()
        source.clear()
        kindFilter.currentIndex = levelFilter.currentIndex = 0
        topic = ""
        filtersOpen = false
        detailOpen = false
        refresh("")
        query.forceActiveFocus()
    }
    function focusResults() {
        if (page === 0) {
            if (delay.running) { delay.stop(); loadRows("",false,true) }
            if (!narrowed) browseAll = true
        }
        if (resultList.visible && filtered.length) {
            resultList.currentIndex = 0
            resultList.positionViewAtBeginning()
            resultList.forceActiveFocus()
        }
    }
    property var dataRows: []
    property var current: ({})
    property var libraryHints: ({})
    readonly property var currentHint: page === 0 && detailOpen && !editing ? libraryHints[current.id] : null
    property int pending: 0
    // The agents' recommendations Activity shows now.
    property string recommendations: ""
    // The same for suggestions beside a similar note, by the card's check.
    property string similarAdvice: "{}"
    readonly property var similarPicks: JSON.parse(similarAdvice)
    // Text the owner opened. Kept here because a refresh rebuilds the cards.
    property var unfolded: ({})
    function unfold(key) { unfolded = Object.assign({}, unfolded, {[key]: !unfolded[key]}) }
    // Suggestions waiting for a decision, for the Activity header.
    property int suggestionCount: 0
    property bool editing: false
    property bool fresh: false
    property bool busy: false
    property string progress: ""
    property int modelRevision: 0
    property string activeModel: {
        modelRevision;
        return brain.active();
    }
    property string lastBatch: ""
    readonly property var kinds: ["fact", "preference", "decision", "procedure", "person", "event", "reference"]
    readonly property var levels: ["normal", "private", "sealed"]
    property bool expandedResults: false
    readonly property int primaryCount: {
        if (page !== 0 || !query.text.trim() || matchingRows.length <= 5) return matchingRows.length
        const minimum = matchingRows[0].rankScore * 0.45
        const split = matchingRows.findIndex((m, i) => i >= 5 && m.rankScore < minimum)
        return split === -1 ? matchingRows.length : split
    }
    readonly property var filtered: expandedResults || primaryCount === matchingRows.length
        ? matchingRows : matchingRows.slice(0, primaryCount)
    readonly property var matchingRows: dataRows.filter(function (m) {
        if (page===0 && topic && topicById[m.id]?.name !== topic) return false
        if (inbox && !!m.fragment !== (reviewMode === 2))
            return false;
        if (areaFilter.text && !(m.area || "").toLowerCase().startsWith(areaFilter.text.toLowerCase()))
            return false;
        if (kindFilter.currentIndex > 0 && m.kind !== kindFilter.currentText)
            return false;
        if (levelFilter.currentIndex > 0 && m.sensitivity !== levelFilter.currentText)
            return false;
        if (inbox && source.text && ![m.source_agent, m.import_batch_id].includes(source.text))
            return false;
        return (!inbox && page === 0) || !query.text || ([m.project, m.groupTitle, m.title, m.body].join(" ")).toLowerCase().includes(query.text.toLowerCase());
    })
    readonly property var providers: brain.providerOptions()
    readonly property var providerIds: providers.map(p => p.id)
    // Activity sections. "Needs you" holds what a person must decide; everything else saves in batches.
    function needsYou(m) {
        return !m.saved && (m.needsReview || []).some(r => r !== "sensitive");
    }
    function reviewLabels(m) {
        const reasons = m.needsReview || [];
        if (m.check)
            return [m.check.verdict === "duplicate" ? "Two notes say the same" : m.check.verdict === "outdated" ? "May be outdated" : "Two notes disagree"];
        return [reasons.includes("instruction-like") ? "Contains instructions" : "",
                reasons.some(r => r.startsWith("conflict:")) ? "Contradicts another note" : "",
                reasons.includes("changes-your-note") ? "Changes a note you wrote or confirmed" : "",
                reasons.includes("unusable-area") ? "Area that folders don’t recall" : ""].filter(Boolean);
    }
    function decisionTag(m) {
        const labels = reviewLabels(m);
        if (labels.length) return labels.join("  ·  ");
        if ((m.similar || []).length) return "Similar to a saved note";
        if (m.action === "update") return "Edits a note";
        if (m.action === "supersede") return "Replaces a note";
        if (m.action === "forget") return "Archives a note";
        return m.sensitivity && m.sensitivity !== "normal" ? caption(m.sensitivity) : "";
    }
    // Moves the queue's selection up or down a row.
    function stepGroup(delta) {
        const i = groups.findIndex(g => g.key === session.key);
        const next = groups[i + delta];
        if (next) chooseGroup(next);
    }
    readonly property int sessionIndex: groups.findIndex(g => g.key === session.key)
    function receipt(g) {
        const count = g.items.length + (g.items.length === 1 ? " note" : " notes");
        const by = g.acceptedBy === "auto" ? "Auto-saved" : g.acceptedBy === "agent" ? "Saved for you by " + caption(g.agent) : "Saved by you";
        return by + (g.items[0]?.agentThread ? " from an agent’s thread" : "") + "  ·  " + count + (g.decidedAt ? "  ·  " + Qt.formatDateTime(new Date(g.decidedAt), "MMM d") : "");
    }
    // Where recall can use a note, in words rather than an area path.
    function reach(area) {
        if (!area) return "";
        if (area === "prefs") return "All projects (preference)";
        if (area === "general") return "All projects";
        if (area.startsWith("project/")) return area.slice(8).split("/").map(caption).join(" / ") + " only";
        return area.split("/").map(caption).join(" / ");
    }
    // 1: Activity (Needs you, Ready to save, Saved); 2: leftover import entries.
    property int reviewMode: 1
    // Activity's list: 0 the review queue (Needs you, Ready to save), 1 the history of saves.
    property int activityTab: 0
    property bool filtersOpen: false
    property var learning: ({})
    readonly property bool brainPaused: providers.some(p => learning[p.id]?.brain_paused)
    readonly property var activeProviders: providers.filter(p => learning[p.id]?.enabled)
    readonly property bool learningOn: activeProviders.length > 0
    readonly property int waitingSessions: providers.reduce((sum, p) => sum + (learning[p.id]?.queued || 0), 0)
    property bool changing: false
    property string selectedKey: ""
    readonly property bool savedView: inbox && session.section === "saved"
    readonly property int sources: dataRows.filter(m => m.fragment).length
    // Pending suggestions that can be saved together; "Needs you" items are decided one by one.
    readonly property var readyRows: filtered.filter(m => !m.saved && !needsYou(m) && !(m.similar || []).length)
    readonly property var sectionNames: ({needs: "Needs you", ready: "Ready to save", saved: "Saved recently"})
    readonly property var groups: {
        if (!inbox)
            return [];
        let result = [];
        let seen = new Map();
        for (let m of filtered) {
            if (reviewMode === 1 && (activityTab === 1) !== !!m.saved)
                continue;
            const key = m.activityKey || m.groupKey;
            let group = seen.get(key);
            if (!group) {
                group = {
                    key: key,
                    section: m.saved ? "saved" : needsYou(m) ? "needs" : "ready",
                    project: m.project,
                    folderGroup: m.folderGroup,
                    // Receipts and imports read as batches; a suggestion is its own row.
                    title: m.saved || m.origin === "import" ? m.batchLabel || m.groupTitle || m.title : m.title,
                    items: [],
                    agent: m.source_agent || "Agent",
                    date: m.created_at,
                    decidedAt: m.decidedAt || "",
                    acceptedBy: m.acceptedBy || "",
                    batch: m.batch || "",
                    imported: m.origin === "import",
                    order: result.length
                };
                seen.set(key, group);
                result.push(group);
            }
            group.items.push(m);
            if (m.created_at > group.date) group.date = m.created_at;
            if ((m.decidedAt || "") > group.decidedAt) group.decidedAt = m.decidedAt;
        }
        const order = {needs: 0, ready: 1, saved: 2};
        result.sort((a, b) => order[a.section] - order[b.section] ||
                    (a.section === "saved" ? b.decidedAt.localeCompare(a.decidedAt) : a.project.localeCompare(b.project) || b.date.localeCompare(a.date)) ||
                    a.order - b.order);
        // Receipts are a recent history, not the whole library.
        const firstSaved = result.findIndex(g => g.section === "saved");
        return firstSaved < 0 ? result : result.slice(0, firstSaved + 20);
    }
    readonly property var session: groups.find(g => g.key === selectedKey) || groups[0] || ({
            items: []
        })
    function caption(s) {
        return s ? s.charAt(0).toUpperCase() + s.slice(1) : "";
    }
    function excerpt(m) {
        let raw = (m.body || "").trim();
        if (m.origin === "import" && !m.fragment)
            raw = raw.replace(/^#{1,3} [^\n]*\n+/, "").replace(/^- /gm, "• ").replace(/\x60/g, "");
        return raw;
    }
    function chooseGroup(g) {
        guard(function () {
            selectedKey = g.key;
            select(g.items[0]);
            reviewList.positionViewAtBeginning();
        });
    }
    function many(items, dismiss, acrossGroups) {
        // A suggestion like a saved note waits for its own card's choice, even in a group save.
        const alike = dismiss ? 0 : items.filter(m => (m.similar || []).length).length;
        if (alike)
            items = items.filter(m => !(m.similar || []).length);
        if (!items.length)
            return;
        const ids = items.map(m => m.id);
        const count = ids.length;
        const verb = dismiss ? "Dismiss" : "Save";
        const changes = items.filter(m => m.action !== "add").length;
        // Privacy is shown on every row, so only the other review reasons count as warnings here.
        const flagged = items.filter(m => (m.flags || []).length || m.reviewReason ||
                                          (m.needsReview || []).some(r => r !== "sensitive")).length;
        const scope = acrossGroups ? "all matching groups" : "this group";
        let message = dismiss ? "Remove matching entries from " + scope + ". Your source files won’t change." :
                                "Save every match in " + scope + ", including those out of view.";
        if (!dismiss && changes)
            message += " " + changes + (changes === 1 ? " change affects an existing memory." : " changes affect existing memories.");
        if (alike)
            message += " " + alike + (alike === 1 ? " suggestion is like a saved note and stays for you to compare." : " suggestions are like saved notes and stay for you to compare.");
        const instructions = items.filter(m => (m.flags || []).includes("instruction-like")).length;
        const conflicts = items.filter(m => (m.needsReview || []).some(r => r.startsWith("conflict:"))).length;
        const warning = dismiss || !flagged ? "" : instructions === flagged
            ? flagged + (flagged === 1 ? " suggestion contains instructions." : " suggestions contain instructions.")
            : conflicts === flagged
            ? flagged + (flagged === 1 ? " suggestion contradicts another note." : " suggestions contradict other notes.")
            : flagged + (flagged === 1 ? " suggestion has a warning." : " suggestions have warnings.");
        confirm(verb + " " + count + (dismiss ? " sources?" : " suggestions?"), message, verb + " " + count, function () {
            if (brain.acceptMany(ids, dismiss))
                refresh("", true);
        }, dismiss, warning);
    }
    function undoSessionBatch(key) {
        confirm("Undo this batch?", "Notes it saved move to Archive, edits go back to what they were, and replaced notes return. Anything you changed since stays as it is.", "Undo batch", () => {
            const r = brain.undoSession(key);
            if (r.undone === undefined)
                return;
            const kept = (r.skipped || []).length;
            toastText.text = "Undid " + r.reversed + (r.reversed === 1 ? " change" : " changes") +
                             (kept ? ". Kept " + kept + (kept === 1 ? " note" : " notes") + " you changed since." : ".");
            toast.open();
            refresh("", true);
        }, true);
    }
    function settleConflict(m, c, choice, similar) {
        const saved = brain.resolveConflict(m.id, c.otherId, choice, c.otherRev || 0);
        if (saved < 0) {
            refresh("", true);
            return;
        }
        toastText.text = similar ? (choice === "replace" ? "Kept the new note. The saved one moved to Archive."
                                    : choice === "dismiss" ? "Kept the saved note. The suggestion was dismissed."
                                    : "Saved. Both notes stay.")
            : choice === "dismiss" ? "Dismissed the suggestion."
            : choice === "replace" ? (c.otherPending ? "Saved this one and dismissed the other." : "Saved. The old note moved to Archive.")
            : saved === 2 ? "Saved both suggestions."
            : c.otherPending ? "Saved this one. The other suggestion still needs your review."
            : "Saved. Both notes stay.";
        toast.open();
        refresh("", true);
    }
    // What an agent recommends for a finding. It never decides: the matching button only stands out.
    function adviceText(check) {
        if (!check.advice) return "";
        const by = (check.adviceAgent ? caption(check.adviceAgent) : "An agent") + " recommends ";
        const sides = check.sides;
        if (sides.length < 2) return by + (check.advice === "keep" ? "keeping this note." : "archiving this note.");
        if (check.advice === "keep") return by + "keeping both.";
        return by + "keeping only “" + sides.find(s => s.id !== check.advice).title.replace(/\.$/, "") + "”.";
    }
    function similarAdviceText(pick) {
        return !pick.choice ? "" : (pick.agent ? caption(pick.agent) : "An agent") + " recommends keeping "
            + (pick.choice === "both" ? "both." : pick.choice === "replace" ? "only the new suggestion." : "only the saved note.");
    }
    function changeAdviceText(pick, action) {
        return !pick.choice ? "" : (pick.agent ? caption(pick.agent) : "An agent") + " recommends "
            + (pick.choice === "dismiss" ? "leaving the saved note as it is." : action === "forget" ? "archiving the saved note."
               : action === "supersede" ? "replacing the saved note." : "applying this edit.")
    }
    function settleCheck(m, choice) {
        const sides = m.check.sides;
        if (brain.settleCheck(m.id, choice, sides[0].rev, sides[1]?.rev || 0)) {
            toastText.text = choice !== "keep" ? "Moved to Archive. You can restore it there."
                           : sides.length > 1 ? "Kept both notes. Brain won’t ask again unless one changes." : "Kept the note.";
            toast.open();
        }
        refresh("", true);
    }
    function editNote(id) {
        navigate(0);
        refresh(id);
        if (current.id !== id)
            return;
        detailOpen = true;
        editing = true;
        body.forceActiveFocus();
    }
    function undoSave(id) {
        if (brain.apply("undoSave", id, 1, {})) {
            toastText.text = "Moved to Archive. You can restore it there.";
            toast.open();
            refresh("", true);
        }
    }
    function undoBatch(batch) {
        confirm("Undo the entire batch?", "This affects every group in the batch. Pending suggestions will be dismissed and unchanged saved notes will move to Archive.", "Undo batch", () => {
            lastBatch = batch;
            perform("rollback");
        }, true);
    }
    function decide(m, op) {
        select(m);
        if (op === "edit") {
            editing = true;
            body.forceActiveFocus();
        } else if (op === "accept" && m.action === "forget") {
            const id = m.id;
            confirm("Archive this memory?", "Agents will stop using it. You can restore it from Archive.", "Archive", () => {
                const target = dataRows.find(x => x.id === id && !x.saved);
                if (!target) return;
                select(target);
                perform(op);
            }, true);
        }
        else
            perform(op);
    }
    function updateLearning(op, agent) {
        changing = true;
        brain.changeLearning(op, agent);
    }
    function readLearning() {
        let state = brain.learning();
        let updated = providers.some(p => state[p.id]?.saved !== learning[p.id]?.saved);
        if (JSON.stringify(state) !== JSON.stringify(learning))
            learning = state;
        if (updated && !editing && (inbox || page === 0))
            refresh(current.id, inbox);
    }
    // After a search or filter change. Text fields have their own select(), hence win; and the
    // handler runs before the filtered rows update, hence later.
    function selectFirst() {
        Qt.callLater(() => win.select(inbox ? session.items[0] : filtered[0]));
    }
    function select(m) {
        if (m && (m.activityKey || m.groupKey))
            selectedKey = m.activityKey || m.groupKey;
        current = m || {};
        optionsOpen = false
        fresh = false;
        editing = false;
        documents.reset(inbox ? "" : current.id || "")
        headline.text = current.title || "";
        body.text = current.body || "";
        area.text = current.area || "general";
        kind.currentIndex = Math.max(0, kinds.indexOf(current.kind));
        level.currentIndex = Math.max(0, levels.indexOf(current.sensitivity));
        if (current.import_batch_id)
            lastBatch = current.import_batch_id;
    }
    // Replacing a JS array resets ListView. Anchor the first visible delegate by
    // identity, since the notes above it can have very different heights.
    function anchor(view, rows, key) {
        const index = view.indexAt(1, view.contentY + 1);
        const item = view.itemAtIndex(index);
        return item && rows[index] ? { index, id: rows[index][key], offset: view.contentY - item.y } : null;
    }
    function restoreAnchor(view, rows, key, mark) {
        if (!mark || !rows.length)
            return;
        const found = rows.findIndex(row => row[key] === mark.id);
        view.forceLayout();
        if (found < 0 && mark.index >= rows.length) {
            view.positionViewAtEnd();
            return;
        }
        const index = found < 0 ? mark.index : found;
        view.positionViewAtIndex(index, ListView.Beginning);
        const item = view.itemAtIndex(index);
        if (item && found >= 0 && mark.offset > 0) {
            const place = () => {
                view.contentY = item.y + Math.min(mark.offset, item.height - 1);
                view.returnToBounds();
            };
            place();
            // A rebuilt card gets its full height only when the window lays it out for the next frames.
            if (view.contentY < item.y + mark.offset)
                settle = { view, item, index, place, wanted: mark.offset, at: view.contentY, tries: 5 };
        }
    }
    property var settle: null
    onAfterAnimating: {
        const s = settle;
        if (!s) return;
        settle = null;
        // Anyone who scrolled meanwhile stays where they went.
        if (!s.item || s.view.moving || s.view.contentY !== s.at || s.view.itemAtIndex(s.index) !== s.item) return;
        s.view.forceLayout();
        s.place();
        if (s.view.contentY < s.item.y + s.wanted && --s.tries)
            settle = Object.assign(s, { at: s.view.contentY });
    }
    // Pending suggestions and recent saves, each keyed by the Activity group it belongs to.
    function activityRows() {
        const waiting = brain.browse(true, "active", "");
        const saved = reviewMode === 2 ? [] : brain.browse(true, "saved", "");
        // Imports stay grouped, as the user ran them as one batch; an agent's suggestions queue one by one.
        for (const m of waiting)
            m.activityKey = needsYou(m) ? "needs/" + m.id : m.origin === "import" ? "ready/" + m.groupKey : "ready/item/" + m.id;
        for (const m of saved)
            m.activityKey = "saved/" + (m.batch || m.groupKey) + "/" + (m.acceptedBy || "");
        return waiting.concat(saved);
    }
    function refresh(prefer, keepPlace = false) {
        loadRows(prefer,keepPlace,false)
    }
    function loadRows(prefer, keepPlace, searching) {
        settle = null;
        const groupKey = session.key;
        const oldIndex = groups.findIndex(g => g.key === groupKey);
        const notes = keepPlace ? anchor(reviewList, session.items, "id") : null;
        const sidebar = keepPlace ? anchor(groupList, groups, "key") : null;
        if (inbox) {
            pending = brain.pending();
            recommendations = brain.recommendations();
            similarAdvice = brain.similarAdvice();
        }
        if (page === 0 && !searching) {
            const rows = brain.browse(false,"active","")
            keepColors(rows)
            library = rows
            scanDelay.restart()
            picked = picked.filter(id => library.some(m => m.id===id && m.sensitivity!=="sealed"))
            if (!prefer) detailOpen = false
        }
        dataRows = page===0 && !query.text.trim() ? library : inbox ? activityRows() : brain.browse(false, page === 2 ? status.currentText : "active", query.text.trim());
        if (inbox)
            suggestionCount = dataRows.filter(m => !m.saved && !m.fragment).length;
        // With nothing waiting, Activity opens on what was saved.
        if (inbox && reviewMode === 1 && !keepPlace && !suggestionCount)
            activityTab = 1;
        searchApplied = page === 0 && !!query.text.trim()
        if (searchApplied) browseAll = false
        if (keepPlace && oldIndex >= 0 && groups.length && !groups.some(g => g.key === groupKey))
            selectedKey = groups[Math.min(oldIndex, groups.length - 1)].key;
        select(filtered.find(m => m.id === prefer && m.fileId === current.fileId) ||
               filtered.find(m => m.id === prefer) || (inbox ? session.items[0] : filtered[0]));
        if (!current.id || searching) detailOpen = false
        if (keepPlace) {
            restoreAnchor(groupList, groups, "key", sidebar);
            if (sessionIndex >= 0) groupList.positionViewAtIndex(sessionIndex, ListView.Contain);
            if (groupKey === session.key)
                restoreAnchor(reviewList, session.items, "id", notes);
        }
    }
    function guard(fn) {
        if (editing)
            confirm("Discard your edits?", "Your unsaved changes will be lost.", "Discard edits", fn, true);
        else
            fn();
    }
    function confirm(heading, message, label, fn, destructive = false, warning = "") {
        if (dialog.visible)
            return;
        dialog.heading = heading;
        dialog.message = message;
        dialog.label = label;
        dialog.destructive = destructive;
        dialog.warning = warning;
        dialog.callback = fn;
        dialog.open();
    }
    function navigate(index) { openPage(index) }
    // From a notification: the suggestions in Activity, with the notified group selected.
    function showSuggestion(id) {
        guard(function () {
            editing = false;
            openPage(1, "");
            reviewMode = 1;
            activityTab = 0;
            refresh(id);
        });
    }
    function openPage(index) {
        guard(function () {
            delay.stop()
            browseAll = false
            detailOpen = false
            picked = []
            listHover = ""
            topic = ""
            dataRows = [];
            page = index;
            selectedKey = "";
            reviewMode = 1;
            activityTab = 0;
            filtersOpen = false;
            query.clear();
            areaFilter.clear();
            source.clear();
            kindFilter.currentIndex = 0;
            levelFilter.currentIndex = 0;
            refresh("");
            if (index===0) query.forceActiveFocus()
            // Activity is worked by keyboard, so the search field shouldn't hold focus there.
            else if (index===1) groupList.forceActiveFocus()
        });
    }
    function perform(op) {
        if (op === "save" && !canSave) return
        let fields = {};
        if (op === "save" || op === "replace" || (op === "accept" && editing)) {
            fields = {
                title: headline.text,
                body: body.text,
                area: area.text,
                kind: kind.currentText,
                sensitivity: level.currentText
            };
            if (!fields.title.trim() && (fresh || op === "replace"))
                delete fields.title;
            if (op === "accept")
                for (let k in fields)
                    if (fields[k] === current[k])
                        delete fields[k];
        }
        if (brain.apply(op, op === "rollback" ? lastBatch : (current.id || ""), current.rev || 0, fields)) {
            if (op === "rollback")
                lastBatch = "";
            let id = current.id;
            editing = false;
            if (fresh) {
                page = 0;
                query.clear();
                topic = ""
                areaFilter.clear();
                kindFilter.currentIndex = 0;
                levelFilter.currentIndex = 0;
            }
            refresh(id, inbox && (op === "reject" || op === "accept"));
        }
    }
    function note() {
        guard(function () {
            page = 0;
            browseAll = false
            topic = ""
            detailOpen = false
            delay.stop()
            query.clear();
            filtersOpen = false
            source.clear();
            areaFilter.clear();
            levelFilter.currentIndex = kindFilter.currentIndex = 0;
            refresh("");
            select({});
            fresh = true;
            editing = true;
            body.forceActiveFocus();
        });
    }
    function addFiles(urls) {
        if (!editing) note()
        if (canAttach) documents.add(urls)
    }
    Connections {
        target: win.documents
        function onAttached() {
            level.currentIndex = 2
            if (fresh && kind.currentIndex === 0) kind.currentIndex = kinds.indexOf("reference")
        }
    }
    Dialogs.FileDialog {
        id: filePicker
        title: "Attach files to this memory"
        fileMode: Dialogs.FileDialog.OpenFiles
        nameFilters: ["Documents and images (*.pdf *.png *.jpg *.jpeg *.txt *.md *.csv *.json *.html *.htm)", "All files (*)"]
        onAccepted: win.addFiles(selectedFiles)
    }
    Dialogs.FolderDialog {
        id: folderPicker
        title: "Attach a folder and its subfolders"
        onAccepted: win.addFiles([selectedFolder])
    }
    Dialogs.FileDialog {
        id: exportPicker
        property int fileIndex
        title: "Save a copy"
        fileMode: Dialogs.FileDialog.SaveFile
        onAccepted: documents.saveCopy(fileIndex, selectedFile)
    }
    DropArea {
        anchors.fill: parent
        z: 20
        objectName: "memoryDrop"
        enabled: page === 0 && !dialog.visible && !fileText.opened && !folderChooser.opened && !documents.busy && !exportPicker.visible
        onEntered: drag => { drag.accepted = drag.hasUrls }
        onDropped: drop => {
            if (!drop.hasUrls) return
            win.addFiles(drop.urls)
            drop.accept(Qt.CopyAction)
        }
        Rectangle {
            visible: parent.containsDrag
            anchors.fill: parent
            anchors.margins: 10
            radius: 12
            border.color: accent
            border.width: 2
            color: dark ? "#f50b1728" : "#f5eef6ff"
            Column {
                anchors.centerIn: parent
                spacing: 12
                Glyph { symbol: "attach"; ink: accent; width: 34; height: 34; anchors.horizontalCenter: parent.horizontalCenter }
                Txt { text: editing ? "Drop to attach files or folders" : "Drop to create a memory"; font.pixelSize: 23; font.weight: Font.DemiBold; anchors.horizontalCenter: parent.horizontalCenter }
                Txt { text: "Subfolders are included. Files stay on this device when you save."; color: muted }
            }
        }
    }
    Dialog {
        id: fileText
        objectName: "filePreview"
        modal: true
        focus: true
        anchors.centerIn: parent
        width: Math.min(720, win.width - 100)
        height: win.height - 110
        padding: 22
        property string filename
        property string extracted
        background: Rectangle { color: paper; radius: 12; border.color: edge }
        contentItem: ColumnLayout {
            spacing: 12
            RowLayout {
                Txt { text: fileText.filename; font.pixelSize: 18; font.bold: true; Layout.fillWidth: true; Layout.minimumWidth: 0 }
                IconButton { text: "Close preview"; symbol: "close"; onClicked: fileText.close() }
            }
            Hint { text: "Searchable text · Check the original for scan accuracy." }
            Rule {}
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                TextArea {
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    text: fileText.extracted
                    color: ink
                    font.pixelSize: 15
                    wrapMode: Text.Wrap
                    background: null
                }
            }
        }
        onClosed: extracted = ""
    }
    Dialog {
        id: folderChooser
        objectName: "folderChooser"
        property int index: -1
        property string filename
        property string problem
        property var choices: []
        readonly property string current: filename.split("/").slice(0, -1).join("/")
        function choose(file, name) {
            index = file
            filename = name
            problem = ""
            newFolder.text = ""
            choices = documents.folders().concat("")
            open()
        }
        function move(folder) {
            // The rows are rebuilt, which would scroll a long list back to its start.
            const y = files.contentY
            problem = documents.move(index, folder)
            if (problem) return
            files.forceLayout()
            files.contentY = y
            close()
        }
        modal: true
        focus: true
        anchors.centerIn: parent
        width: Math.min(460, win.width - 48)
        padding: 22
        header: null
        footer: null
        Overlay.modal: Rectangle { color: dark ? "#99040911" : "#6611221e" }
        background: Rectangle { color: paper; radius: 13; border.color: edge }
        onOpened: newFolder.forceActiveFocus()
        contentItem: ColumnLayout {
            spacing: 12
            Accessible.role: Accessible.Dialog
            Accessible.name: "Move to folder"
            RowLayout {
                Txt { Layout.fillWidth: true; text: "Move to folder"; font.pixelSize: 19; font.weight: Font.DemiBold }
                IconButton { text: "Cancel"; symbol: "close"; onClicked: folderChooser.close() }
            }
            Hint { Layout.fillWidth: true; Layout.minimumWidth: 0; text: folderChooser.filename.split("/").pop(); elide: Text.ElideMiddle }
            ListView {
                id: folderList
                objectName: "folderList"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(6, count) * 36
                clip: true
                model: folderChooser.choices
                ScrollBar.vertical: ScrollBar {}
                delegate: ItemDelegate {
                    id: folderRow
                    required property string modelData
                    required property int index
                    readonly property bool chosen: modelData === folderChooser.current
                    objectName: "chooseFolder" + index
                    width: folderList.width - 10
                    height: 36
                    enabled: !chosen
                    Accessible.name: modelData || "No folder"
                    onClicked: folderChooser.move(modelData)
                    background: Rectangle { radius: 7; color: folderRow.hovered || folderRow.visualFocus ? win.hoverFill : "transparent" }
                    contentItem: RowLayout {
                        spacing: 9
                        Glyph { symbol: folderRow.modelData ? "folder" : "document"; ink: accent; Layout.preferredWidth: 17; Layout.preferredHeight: 17 }
                        Txt {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: folderRow.modelData.split("/").join("  /  ") || "No folder"
                            color: folderRow.modelData ? ink : muted
                            elide: Text.ElideMiddle
                        }
                        Glyph { symbol: "check"; ink: accent; visible: folderRow.chosen; Layout.preferredWidth: 14; Layout.preferredHeight: 14 }
                    }
                }
            }
            Rule {}
            RowLayout {
                spacing: 8
                Field {
                    id: newFolder
                    objectName: "newFolder"
                    Layout.fillWidth: true
                    placeholderText: "New folder, such as Contracts/2026"
                    Accessible.name: "New folder"
                    onTextEdited: folderChooser.problem = ""
                    onAccepted: if (text.trim()) folderChooser.move(text)
                }
                Btn {
                    objectName: "createFolder"
                    text: "Move"
                    primary: true
                    enabled: !!newFolder.text.trim()
                    onClicked: folderChooser.move(newFolder.text)
                }
            }
            Txt {
                Layout.fillWidth: true
                visible: !!folderChooser.problem
                text: folderChooser.problem
                color: win.dangerInk
                wrapMode: Text.Wrap
                elide: Text.ElideNone
            }
        }
    }
    Component.onCompleted: {
        keptSize = Qt.size(width, height)
        keptPosition = Qt.point(x, y)
        brain.keepRunning(floating)
        brain.showInDock(visible || !floating)
        readLearning();
        refresh("");
        query.forceActiveFocus()
    }
    Shortcut {
        enabled: page === 0 && !editing && !dialog.visible && !fileText.visible &&
                 !exportPicker.visible && (detailOpen || libraryList || !!query.text)
        sequence: "Escape"
        onActivated: backFromDetail()
    }
    // The review queue by keyboard. Single letters only fire outside text fields.
    // Keys belong to whatever field or picker has focus (a combo box keeps it after its popup closes).
    readonly property bool typingFocus: !!activeFocusItem && (activeFocusItem instanceof TextInput ||
        (activeFocusItem instanceof TextEdit && !activeFocusItem.readOnly) || activeFocusItem instanceof ComboBox)
    readonly property bool queueKeys: page === 1 && reviewMode === 1 && activityTab === 0 && !editing && !dialog.visible &&
                                      !typingFocus && session.items.length === 1 && !savedView && !session.items[0].check
    // S is for what needs no closer look: "Needs you" items and comparison cards get a deliberate click.
    readonly property bool canQuickSave: queueKeys && session.section === "ready" && !(session.items[0]?.similar || []).length
    // A held key must not decide several suggestions, so decisions don't repeat.
    Shortcut { objectName: "saveKey"; enabled: canQuickSave; autoRepeat: false; sequence: "S"; onActivated: decide(session.items[0], "accept") }
    Shortcut { objectName: "dismissKey"; enabled: queueKeys; autoRepeat: false; sequence: "D"; onActivated: decide(session.items[0], "reject") }
    Shortcut { objectName: "editKey"; enabled: queueKeys && session.items[0]?.action !== "forget"; autoRepeat: false; sequence: "E"; onActivated: decide(session.items[0], "edit") }
    Shortcut { enabled: page === 1 && !editing && !dialog.visible && !typingFocus; sequences: ["Down", "J"]; onActivated: stepGroup(1) }
    Shortcut { enabled: page === 1 && !editing && !dialog.visible && !typingFocus; sequences: ["Up", "K"]; onActivated: stepGroup(-1) }
    Shortcut {
        enabled: !dialog.visible
        sequences: [StandardKey.New]
        onActivated: note()
    }
    Shortcut {
        enabled: !dialog.visible
        sequences: [StandardKey.Find]
        onActivated: if (!editing) {
            if (page!==0) navigate(0)
            query.forceActiveFocus()
            query.selectAll()
        }
    }
    Shortcut {
        enabled: !dialog.visible
        sequences: [StandardKey.Save]
        onActivated: if (editing && canSave && !fileText.visible)
            perform(inbox ? "accept" : "save")
    }
    // A Qt Quick window has no menu bar, so nothing gives it Cmd+W for free.
    // close() runs onClosing, which still asks before discarding edits.
    Shortcut {
        enabled: !dialog.visible
        sequences: [StandardKey.Close]
        onActivated: win.close()
    }
    onClosing: function (close) {
        if (editing) {
            close.accepted = false;
            guard(function () {
                editing = false;
                win.close();
            });
        }
    }
    Connections {
        target: brain
        function onLibraryScanned(hints) { win.libraryHints = hints }
        function onRecalled(agent, ids) {
            lastDelivery = {agent: caption(agent), ids: ids, time: new Date()}
        }
        function onLearningChanged() {
            changing = false;
            readLearning();
        }
        function onNotice(message) {
            toastText.text = message;
            toast.open();
        }
        function onOpenSuggestion(id) {
            if (win.visibility === Window.Minimized || win.visibility === Window.Hidden)
                win.showNormal();
            win.raise();
            win.requestActivate();
            showSuggestion(id);
        }
        // Opening Brain again brings back its window, even while only the floating map shows.
        function onReopened() {
            if (win.visibility === Window.Minimized || !win.visible)
                win.showNormal();
            win.raise();
            win.requestActivate();
        }
        function onActivity(text, running) {
            busy = running;
            progress = text;
        }
        function onSearchFailed() { retrySearch = true }
        function onModelChanged() {
            retrySearch = false
            modelRevision++;
        }
        function onRanked(rows) {
            if (!editing && page === 0 && !delay.running && !exportPicker.visible && !fileText.visible) {
                if (detailOpen && !rows.some(m=>m.id===current.id)) return
                dataRows = rows;
                if (detailOpen && !filtered.some(m => m.id === current.id)) expandedResults = true
                if (!detailOpen) select(filtered.find(m => m.id === current.id && m.fileId === current.fileId) || filtered[0]);
            }
        }
    }
    Timer {
        interval: 2500
        running: true
        repeat: true
        onTriggered: {
            readLearning();
            if ((page===0 || !visible) && !editing && !exportPicker.visible && !fileText.visible && brain.libraryChanged()) refresh(current.id)
            let value = brain.pending();
            const advice = inbox ? brain.recommendations() : recommendations;
            if (inbox) similarAdvice = brain.similarAdvice();
            if ((value !== pending || advice !== recommendations) && inbox && !editing)
                refresh(current.id, inbox);
            pending = value;
        }
    }
    Timer {
        id: scanDelay
        interval: 350
        onTriggered: brain.scanLibrary()
    }
    Timer {
        interval: 3600000
        running: page === 0
        repeat: true
        onTriggered: brain.scanLibrary()
    }
    Timer {
        id: delay
        interval: 170
        onTriggered: if (!editing)
            loadRows("",false,true)
    }
    component Txt: Label {
        color: ink
        font.pixelSize: 14
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    component Hint: Txt {
        color: muted
        font.pixelSize: 12
    }
    component Rule: Rectangle {
        color: edge
        implicitHeight: 1
        Layout.fillWidth: true
    }
    // What an agent recommends for a suggestion. Fixed height, so an answer that arrives moves no choice.
    component AdviceBox: Flickable {
        id: box
        property string name
        property string summary
        property var pick: ({})
        objectName: name + "Footer"
        Layout.fillWidth: true
        Layout.minimumHeight: 104
        Layout.maximumHeight: 104
        clip: true
        // The list keeps the scroll wheel unless there is more to read here.
        interactive: contentHeight > height
        contentHeight: boxText.implicitHeight
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: boxText
            width: box.width - 12
            spacing: 6
            Hint {
                visible: !box.pick.choice
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "Not sure? Copy the review prompt and paste it into an agent in this project. Its recommendation appears here."
            }
            Txt {
                objectName: box.name + "Advice"
                visible: !!box.pick.choice
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.weight: Font.DemiBold
                text: box.summary
            }
            Txt {
                objectName: box.name + "AdviceWhy"
                visible: !!box.pick.choice
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: box.pick.why || ""
            }
        }
    }
    component Btn: Button {
        id: b
        property bool quiet: false
        property bool primary: false
        property bool danger: false
        implicitHeight: 34
        leftPadding: 14
        rightPadding: 14
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            radius: 7
            color: b.primary ? (b.down ? win.accentDown : b.hovered ? win.accentHover : accent) : (b.down ? win.selectedFill : b.hovered ? win.hoverFill : b.quiet ? "transparent" : win.paper)
            border.color: b.activeFocus ? accent : b.primary ? accent : b.quiet ? "transparent" : edge
        }
        contentItem: Txt {
            font.pixelSize: 13
            text: b.text
            font.weight: Font.DemiBold
            color: b.primary ? win.accentInk : b.danger ? win.dangerInk : b.quiet ? muted : ink
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
    function commandDelete(editor, event) {
        // Qt maps the Mac Command key to Control and the key labelled Delete to Backspace.
        if (event.key !== Qt.Key_Backspace || event.modifiers !== Qt.ControlModifier ||
            (Qt.platform.os !== "osx" && Qt.platform.os !== "macos") ||
            editor.readOnly || editor.inputMethodComposing) return
        const end = editor.selectionEnd
        const start = editor.selectionStart !== end ? editor.selectionStart :
                      editor === body ? brain.visualLineStart(body.textDocument, end) : 0
        if (start < end) editor.remove(start, end)
        event.accepted = true
    }
    component Field: TextField {
        id: f
        Keys.onPressed: event => win.commandDelete(f, event)
        implicitHeight: 36
        leftPadding: 11
        rightPadding: 10
        selectByMouse: true
        color: ink
        font.pixelSize: 14
        placeholderTextColor: muted
        background: Rectangle {
            radius: 7
            border.color: f.activeFocus ? accent : edge
            color: win.paper
        }
    }
    component Pick: ComboBox {
        id: p
        implicitHeight: 34
        leftPadding: 12
        rightPadding: 32
        font.pixelSize: 13
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            radius: 7
            color: p.down ? win.selectedFill : p.hovered ? win.hoverFill : win.paper
            border.color: p.activeFocus || p.popup.visible ? accent : edge
        }
        contentItem: Txt {
            text: p.displayText
            font: p.font
            verticalAlignment: Text.AlignVCenter
        }
        indicator: Glyph {
            symbol: "chevron"
            ink: p.popup.visible ? accent : muted
            width: 14
            height: 14
            x: p.width - width - 12
            y: (p.height - height) / 2
            rotation: p.popup.visible ? 180 : 0
            Behavior on rotation { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
        delegate: ItemDelegate {
            id: d
            required property int index
            required property var modelData
            readonly property bool chosen: p.currentIndex === index
            width: ListView.view.width
            implicitHeight: 30
            leftPadding: 9
            rightPadding: 8
            highlighted: p.highlightedIndex === index
            contentItem: RowLayout {
                spacing: 8
                Txt {
                    Layout.fillWidth: true
                    text: d.modelData
                    font.pixelSize: 13
                    font.weight: d.chosen ? Font.DemiBold : Font.Normal
                    color: d.chosen ? accent : ink
                }
                Glyph {
                    objectName: "pickCheck"
                    symbol: "check"
                    ink: accent
                    visible: d.chosen
                    Layout.preferredWidth: 13
                    Layout.preferredHeight: 13
                }
            }
            background: Rectangle {
                radius: 5
                color: d.down ? win.selectedFill : d.highlighted || d.hovered ? win.hoverFill : "transparent"
            }
        }
        popup: Popup {
            y: p.height + 4
            width: p.width
            padding: 4
            implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, win.height - 40)
            enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 90 } }
            exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 70 } }
            contentItem: ListView {
                clip: true
                spacing: 2
                implicitHeight: contentHeight
                model: p.popup.visible ? p.delegateModel : null
                currentIndex: p.highlightedIndex
                boundsBehavior: Flickable.StopAtBounds
                ScrollIndicator.vertical: ScrollIndicator {}
            }
            background: Item {
                // Two faint offset layers stand in for a shadow; Qt 6.4 has no MultiEffect.
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -1
                    anchors.topMargin: 1
                    anchors.bottomMargin: -4
                    radius: 10
                    color: dark ? "#40000000" : "#14152e4b"
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.bottomMargin: -2
                    radius: 9
                    color: dark ? "#33000000" : "#0f152e4b"
                }
                Rectangle {
                    anchors.fill: parent
                    radius: 9
                    color: win.paper
                    border.color: win.outline
                }
            }
        }
    }
    Dialog {
        id: dialog
        objectName: "confirmation"
        property string heading
        property string message
        property string label
        property string warning
        property bool destructive
        property var callback: null
        modal: true
        focus: true
        anchors.centerIn: parent
        width: Math.min(434, win.width - 48)
        padding: 24
        closePolicy: Popup.CloseOnEscape
        header: null
        footer: null
        Overlay.modal: Rectangle {
            color: dark ? "#99040911" : "#6611221e"
        }
        background: Rectangle {
            objectName: "confirmationSurface"
            color: win.paper
            radius: 13
            border.color: win.edge
        }
        contentItem: ColumnLayout {
            spacing: 10
            Accessible.role: Accessible.Dialog
            Accessible.name: dialog.heading
            Accessible.description: dialog.message + " " + dialog.warning
            Txt {
                objectName: "confirmationHeading"
                Layout.fillWidth: true
                text: dialog.heading
                font.pixelSize: 19
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                elide: Text.ElideNone
            }
            Txt {
                objectName: "confirmationMessage"
                Layout.fillWidth: true
                text: dialog.message
                wrapMode: Text.Wrap
                lineHeight: 1.2
                elide: Text.ElideNone
            }
            Txt {
                objectName: "confirmationWarning"
                Layout.fillWidth: true
                visible: !!dialog.warning
                text: dialog.warning
                color: win.warningInk
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                elide: Text.ElideNone
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 12
                spacing: 10
                Item { Layout.fillWidth: true }
                Btn {
                    id: cancelConfirmation
                    objectName: "cancelConfirmation"
                    text: "Cancel"
                    onClicked: dialog.reject()
                }
                Btn {
                    objectName: "acceptConfirmation"
                    text: dialog.label
                    primary: !dialog.destructive
                    danger: dialog.destructive
                    onClicked: dialog.accept()
                }
            }
        }
        onOpened: cancelConfirmation.forceActiveFocus()
        onRejected: callback = null
        onAccepted: {
            const run = callback;
            callback = null;
            if (run)
                run();
        }
    }
    Popup {
        id: toast
        x: (win.width - width) / 2
        y: win.height - height - 28
        padding: 14
        background: Rectangle {
            color: ink
            radius: 8
        }
        contentItem: Txt {
            id: toastText
            objectName: "toastMessage"
            color: win.paper
            width: Math.min(implicitWidth, 680)
            wrapMode: Text.Wrap
        }
        Timer {
            interval: 4200
            running: toast.visible
            onTriggered: toast.close()
        }
    }
    component IconButton: Button {
        id: control
        required property string symbol
        property bool active: false
        property int count: 0
        implicitWidth: 38
        implicitHeight: 38
        Accessible.name: text
        ToolTip.visible: hovered
        ToolTip.delay: 480
        ToolTip.text: text
        background: Rectangle {
            radius: 9
            color: control.active || control.hovered ? win.hoverFill : "transparent"
            border.color: control.visualFocus ? accent : "transparent"
        }
        contentItem: Item {
            Glyph { anchors.centerIn: parent; symbol: control.symbol; ink: control.active ? win.accent : win.ink }
            Rectangle {
                objectName: control.objectName + "Count"
                visible: control.count > 0
                x: parent.width / 2 + 2
                y: -3
                width: Math.max(16, countText.implicitWidth + 8)
                height: 16
                radius: 8
                color: win.accent
                Text {
                    id: countText
                    anchors.centerIn: parent
                    text: control.count > 99 ? "99+" : control.count
                    font.pixelSize: 10
                    font.weight: Font.DemiBold
                    color: win.accentInk
                }
            }
        }
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 23
            Layout.rightMargin: 22
            Layout.topMargin: 15
            Layout.bottomMargin: 15
            spacing: 9
            Button {
                id: brand
                Accessible.name: "Brain home"
                Layout.preferredWidth: Math.max(136, win.width*.164)
                implicitHeight: 43
                onClicked: navigate(0)
                background: Rectangle { color: "transparent"; border.color: brand.visualFocus ? accent : "transparent"; radius: 8 }
                contentItem: RowLayout {
                    spacing: 9
                    Glyph { symbol: "home"; ink: accent; Layout.preferredWidth: 32; Layout.preferredHeight: 32 }
                    Txt { text: "Brain"; font.pixelSize: 24; font.letterSpacing: -.7; font.weight: Font.Bold; Layout.fillWidth: true }
                }
            }
            Field {
                id: query
                objectName: "query"
                visible: page !== 3
                enabled: !editing
                Layout.fillWidth: true
                Layout.maximumWidth: 680
                Layout.preferredWidth: 620
                implicitHeight: 44
                leftPadding: 44
                rightPadding: 48
                font.pixelSize: 16
                placeholderText: inbox ? "Search activity" : page === 2 ? "Search archive" : "Search your memories"
                Accessible.name: placeholderText
                background: Rectangle {
                    radius: 12
                    border.color: query.activeFocus ? accent : win.outline
                    color: query.activeFocus ? win.paper : win.subtle
                }
                Glyph { anchors.left: parent.left; anchors.leftMargin: 14; anchors.verticalCenter: parent.verticalCenter; symbol: "search"; ink: muted }
                Hint {
                    anchors.verticalCenter: parent.verticalCenter; anchors.right: parent.right; anchors.rightMargin: 14
                    text: Qt.platform.os === "osx" ? "⌘ F" : "Ctrl F"
                    visible: !query.text
                }
                IconButton {
                    visible: !!query.text
                    text: "Clear search"; symbol: "close"
                    anchors.verticalCenter: parent.verticalCenter; anchors.right: parent.right; anchors.rightMargin: 3
                    onClicked: clearSearch()
                }
                Keys.onEscapePressed: backFromDetail()
                Keys.onDownPressed: focusResults()
                onAccepted: {
                    if (delay.running) { delay.stop(); loadRows("",false,true) }
                    if (page === 0 && !narrowed) { focusResults(); return }
                    if (page === 0 && filtered.length) openResult(filtered[0])
                }
                onTextEdited: {
                    expandedResults = false
                    detailOpen = false
                    if (inbox || page === 2) selectFirst()
                    else if (!text.trim()) { delay.stop(); browseAll = false; refresh("") }
                    else delay.restart()
                }
            }
            Btn {
                visible: page===3
                text: "Back to memories"
                quiet: true
                onClicked: navigate(0)
            }
            Item { Layout.fillWidth: true; Layout.minimumWidth: 8 }
            Btn {
                objectName: "browseMemories"
                visible: page === 0 && !editing && !collectionOpen
                Layout.minimumWidth: 112
                text: libraryList ? "Close list" : picked.length ? "Browse (" + picked.length + " selected)" : "Browse"
                implicitHeight: 38
                leftPadding: 36
                Glyph {
                    anchors.left: parent.left; anchors.leftMargin: 11
                    anchors.verticalCenter: parent.verticalCenter
                    symbol: "list"; ink: win.ink; width: 18; height: 18
                }
                onClicked: {
                    if (libraryList) clearSearch()
                    else {
                        browseAll = true
                        if (detailOpen) resultList.positionViewAtIndex(filtered.findIndex(m => m.id === current.id), ListView.Contain)
                    }
                }
            }
            Btn {
                text: "New memory"
                primary: true
                leftPadding: 37
                implicitHeight: 38
                Glyph { anchors.left: parent.left; anchors.leftMargin: 11; anchors.verticalCenter: parent.verticalCenter; symbol: "plus"; ink: win.accentInk; width: 18; height: 18 }
                onClicked: note()
            }
            IconButton { symbol: "activity"; text: pending ? "Activity, " + pending + " to review" : "Activity"; count: pending; active: inbox; objectName: "activityButton"; onClicked: navigate(inbox ? 0 : 1) }
            IconButton {
                symbol: "settings"
                text: "Settings"
                active: page === 3
                objectName: "settingsButton"
                onClicked: {
                    if (page !== 3) settingsTab = 5
                    navigate(page === 3 ? 0 : 3)
                }
            }
        }
        Rule {}
        Loader {
            id: collectionLoader
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: active
            active: win.collectionOpen
            sourceComponent: CollectionView {
                host: win
                onSaveCopy: index => {
                    exportPicker.fileIndex = index
                    exportPicker.selectedFile = StandardPaths.writableLocation(StandardPaths.DownloadLocation) +
                                                "/" + encodeURIComponent(documents.rows[index].basename)
                    exportPicker.open()
                }
            }
        }
        ColumnLayout {
            visible: page !== 3 && !collectionOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            RowLayout {
                visible: page !== 0
                Layout.margins: 12
                spacing: 8
                IconButton { symbol: "back"; text: "Back to memories"; onClicked: navigate(0) }
                Txt { text: inbox ? "Activity" : "Archive"; font.pixelSize: 21; font.weight: Font.DemiBold }
                Item { Layout.fillWidth: true }
                Pick {
                    id: status
                    visible: page === 2
                    enabled: !editing
                    model: ["archived", "superseded"]
                    onActivated: refresh("")
                }
                Btn {
                    text: filtersOpen ? "Hide filters" : "Filters"
                    enabled: !editing
                    onClicked: filtersOpen = !filtersOpen
                }
                Btn { text: "Refresh"; enabled: !editing; onClicked: refresh(current.id, inbox) }
            }
            RowLayout {
                Layout.topMargin: 10
                visible: filtersOpen
                Layout.leftMargin: 18
                Layout.rightMargin: 18
                Layout.bottomMargin: 15
                enabled: !editing
                Field {
                    id: areaFilter
                    placeholderText: "Area"
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    onTextEdited: { detailOpen=false; selectFirst() }
                }
                Field {
                    id: source
                    visible: inbox
                    placeholderText: "Agent or batch"
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    onTextEdited: selectFirst()
                }
                Pick {
                    id: kindFilter
                    model: ["All kinds"].concat(kinds)
                    Layout.preferredWidth: 135
                    onActivated: { detailOpen=false; selectFirst() }
                }
                Pick {
                    id: levelFilter
                    objectName: "levelFilter"
                    model: ["All privacy"].concat(levels)
                    Layout.preferredWidth: 120
                    onActivated: { detailOpen=false; selectFirst() }
                }
                Btn {
                    text: "Clear"
                    onClicked: {
                        topic = ""; detailOpen = false
                        areaFilter.clear();
                        source.clear();
                        kindFilter.currentIndex = 0;
                        levelFilter.currentIndex = 0;
                        selectFirst();
                    }
                }
            }
            Rule {}
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0
                Rectangle {
                    id: memoryPanel
                    objectName: "memoryPanel"
                    visible: page !== 0 || libraryList
                    Layout.preferredWidth: Math.max(330, Math.min(415, win.width * 0.323))
                    Layout.fillHeight: true
                    color: win.paper
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0
                        RowLayout {
                            visible: inbox
                            Layout.fillWidth: true
                            Layout.leftMargin: 25; Layout.rightMargin: 15
                            Layout.topMargin: reviewMode === 2 ? 16 : 12; Layout.bottomMargin: reviewMode === 2 ? 6 : 0
                            spacing: 9
                            IconButton {
                                objectName: "backToActivity"
                                visible: reviewMode === 2
                                symbol: "back"
                                text: "Back to Activity"
                                enabled: !editing
                                onClicked: {
                                    reviewMode = 1;
                                    selectedKey = "";
                                    refresh("");
                                }
                            }
                            // The page header already says Activity; only the leftovers view needs a title.
                            Txt {
                                objectName: "activityTitle"
                                visible: reviewMode === 2
                                Layout.fillWidth: true
                                text: "Import leftovers"
                                font.pixelSize: 20; font.weight: Font.DemiBold; font.letterSpacing: -.4
                            }
                            Repeater {
                                model: reviewMode === 1 ? [{name: "tabReview", label: "To review" + (suggestionCount ? " (" + suggestionCount + ")" : "")},
                                                           {name: "tabHistory", label: "History"}] : []
                                Btn {
                                    required property var modelData
                                    required property int index
                                    objectName: modelData.name
                                    text: modelData.label
                                    quiet: activityTab !== index
                                    enabled: !editing
                                    onClicked: if (activityTab !== index) {
                                        activityTab = index;
                                        selectedKey = "";
                                        refresh("", true);
                                    }
                                }
                            }
                            Item { visible: reviewMode === 1; Layout.fillWidth: true }
                        }
                        RowLayout {
                            visible: inbox && reviewMode === 1 && activityTab === 0 && readyRows.length > 1
                            Layout.fillWidth: true
                            Layout.leftMargin: 25; Layout.rightMargin: 15; Layout.topMargin: 6
                            Item { Layout.fillWidth: true }
                            Btn {
                                // Bulk save lives with the queue; what needs you is still decided one by one.
                                objectName: "saveAllReady"
                                enabled: !editing
                                quiet: true
                                text: "Save all " + readyRows.length + " ready"
                                onClicked: many(readyRows, false, true)
                            }
                        }
                        RowLayout {
                            visible: !inbox
                            Layout.fillWidth: true
                            Layout.leftMargin: 24; Layout.rightMargin: 15
                            Layout.topMargin: 16; Layout.bottomMargin: 9
                            spacing: 9
                            Txt {
                                text: topic || (narrowed ? "Results" : "Memories")
                                font.pixelSize: 20; font.weight: Font.DemiBold; font.letterSpacing: -.4
                                Layout.maximumWidth: 165
                                ToolTip.visible: truncated && headingHover.hovered
                                ToolTip.text: text
                                HoverHandler { id: headingHover }
                            }
                            Hint { text: filtered.length; font.pixelSize: 14 }
                            Item { Layout.fillWidth: true }
                            IconButton { visible: hasFilters; symbol: "close"; text: "Clear filters"; enabled: !editing; onClicked: clearSearch() }
                            IconButton { symbol: "filter"; text: "Filters"; active: filtersOpen; enabled: !editing; onClicked: filtersOpen=!filtersOpen }
                        }
                        RowLayout {
                            visible: page === 0 && !detailOpen && !!current.matchLabel && !editing
                            Layout.fillWidth: true
                            Layout.leftMargin: 24; Layout.rightMargin: 15; Layout.bottomMargin: 8
                            Hint {
                                objectName: "searchMatch"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: current.matchLabel || ""
                                color: accent
                                ToolTip.visible: truncated && matchHover.hovered
                                ToolTip.text: text
                                HoverHandler { id: matchHover }
                            }
                            Btn {
                                objectName: "showRelated"
                                visible: matchingRows.length > primaryCount
                                quiet: true
                                text: expandedResults ? "Show fewer" : "Show " + (matchingRows.length - primaryCount) + " more"
                                onClicked: {
                                    expandedResults = !expandedResults
                                    if (!expandedResults) {
                                        select(filtered[0])
                                        resultList.positionViewAtBeginning()
                                    }
                                }
                            }
                        }
                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            id: groupList
                            objectName: "groupList"
                            visible: inbox
                            // Follows the selection, so keyboard moves scroll it into view and Space opens it.
                            currentIndex: sessionIndex
                            onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                            // Replacing the model resets currentIndex and breaks the binding above.
                            onModelChanged: Qt.callLater(() => currentIndex = Qt.binding(() => sessionIndex))
                            clip: true
                            model: groups
                            ScrollBar.vertical: ScrollBar {}
                            delegate: ItemDelegate {
                                id: task
                                required property var modelData
                                required property int index
                                // Activity heads each section; import leftovers keep their project headings.
                                readonly property bool first: reviewMode === 2
                                    ? !modelData.folderGroup && (index === 0 || groups[index - 1]?.project !== modelData.project || groups[index - 1]?.folderGroup)
                                    : index === 0 || groups[index - 1]?.section !== modelData.section
                                width: ListView.view.width
                                height: content.implicitHeight + 24 + (first ? 37 : 0)
                                objectName: "activityGroup-" + modelData.section + "-" + index
                                Accessible.name: modelData.project + " " + modelData.title
                                background: Rectangle {
                                    anchors.fill: parent
                                    anchors.leftMargin: 9
                                    anchors.rightMargin: 9
                                    anchors.topMargin: task.first ? 37 : 1
                                    radius: 8
                                    color: task.modelData.key === session.key ? win.selectedFill : task.hovered ? win.hoverFill : "transparent"
                                    border.color: task.visualFocus ? accent : "transparent"
                                }
                                contentItem: Item {
                                    Txt {
                                        objectName: task.first ? "section-" + task.modelData.section : ""
                                        visible: task.first
                                        text: reviewMode === 2 ? task.modelData.project : sectionNames[task.modelData.section] +
                                              (task.modelData.section === "needs" ? " (" + groups.filter(g => g.section === "needs").length + ")" : "")
                                        font.weight: Font.DemiBold
                                        color: task.modelData.section === "needs" && reviewMode !== 2 ? win.warningInk : accent
                                        font.pixelSize: 13
                                        x: 13
                                        y: 4
                                        width: parent.width - 30
                                    }
                                    ColumnLayout {
                                        id: content
                                        anchors.left: parent.left
                                        anchors.leftMargin: 13
                                        anchors.right: parent.right
                                        anchors.rightMargin: 15
                                        y: (task.first ? 37 : 0) + 5
                                        spacing: 6
                                        Txt {
                                            Layout.fillWidth: true
                                            font.weight: Font.DemiBold
                                            text: task.modelData.title || "Untitled"
                                            maximumLineCount: 2
                                            wrapMode: Text.Wrap
                                        }
                                        Hint {
                                            Layout.fillWidth: true
                                            wrapMode: Text.Wrap
                                            color: task.modelData.section === "needs" ? win.warningInk : muted
                                            text: task.modelData.section === "needs"
                                                  ? [task.modelData.project, ...reviewLabels(task.modelData.items[0])].join("  ·  ")
                                                  : task.modelData.section === "saved"
                                                  ? task.modelData.project + "  ·  " + receipt(task.modelData)
                                                  : task.modelData.imported
                                                  ? task.modelData.project + "  ·  " + caption(task.modelData.agent) + " import  ·  " + task.modelData.items.length + (task.modelData.items.length === 1 ? " item" : " items") + "  ·  " + Qt.formatDateTime(new Date(task.modelData.date), "MMM d")
                                                  : [task.modelData.project, decisionTag(task.modelData.items[0]), caption(task.modelData.agent), Qt.formatDateTime(new Date(task.modelData.date), "MMM d")].filter(Boolean).join("  ·  ")
                                        }
                                    }
                                }
                                onClicked: chooseGroup(task.modelData)
                            }
                        }
                        Btn {
                            visible: inbox && reviewMode === 1 && sources > 0
                            text: "Review " + sources + " leftover import " + (sources === 1 ? "entry" : "entries")
                            Layout.margins: 14
                            Layout.fillWidth: true
                            enabled: !editing
                            onClicked: {
                                reviewMode = 2;
                                selectedKey = "";
                                refresh("");
                            }
                        }
                        ListView {
                            id: resultList
                            objectName: "results"
                            visible: !inbox
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: !inbox ? filtered : []
                            spacing: 2
                            bottomMargin: 9
                            ScrollBar.vertical: ScrollBar {}
                            Keys.onReturnPressed: if (page===0 && filtered[currentIndex]) openResult(filtered[currentIndex])
                            Keys.onSpacePressed: if (page===0 && filtered[currentIndex] && !filtered[currentIndex].fileId && filtered[currentIndex].sensitivity !== "sealed") togglePick(filtered[currentIndex].id)
                            delegate: ItemDelegate {
                                id: card
                                required property var modelData
                                required property int index
                                readonly property bool chosen: !modelData.fileId && picked.includes(modelData.id)
                                readonly property bool viewing: (detailOpen || page===2) && modelData.id === current.id && modelData.fileId === current.fileId
                                readonly property var group: topicById[modelData.id]
                                width: ListView.view.width
                                height: 104
                                Accessible.name: modelData.filePath || modelData.title
                                onHoveredChanged: {
                                    if (hovered) listHover = modelData.id
                                    else if (listHover === modelData.id) listHover = ""
                                }
                                background: Rectangle {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10; anchors.rightMargin: 10
                                    radius: 10
                                    border.color: resultList.activeFocus && card.ListView.isCurrentItem ? accent : "transparent"
                                    color: card.chosen || card.viewing ? win.selectedFill : card.hovered ? win.subtle : "transparent"
                                }
                                contentItem: ColumnLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 24; anchors.rightMargin: 24
                                    anchors.topMargin: 12; anchors.bottomMargin: 12
                                    spacing: 4
                                    RowLayout {
                                        spacing: 7
                                        Rectangle { width: 8; height: 8; radius: 4; color: card.group?.color || muted }
                                        Hint {
                                            Layout.fillWidth: true; font.weight: Font.Medium
                                            text: card.modelData.filePath ? card.modelData.title + " · " + card.modelData.filePath :
                                                  card.modelData.fileCount ? "Collection · " + card.modelData.fileCount + " files" :
                                                  card.modelData.topic || card.modelData.area
                                            elide: card.modelData.filePath ? Text.ElideMiddle : Text.ElideRight
                                            ToolTip.visible: truncated && topicHover.hovered
                                            ToolTip.text: text
                                            HoverHandler { id: topicHover }
                                        }
                                        Hint { text: Qt.formatDate(new Date(card.modelData.updated_at),"MMM d") }
                                    }
                                    Txt {
                                        Layout.fillWidth: true
                                        Layout.rightMargin: page===0 ? 27 : 0
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                        text: card.modelData.filePath ? card.modelData.filePath.split("/").pop() :
                                              (card.modelData.title || "Untitled").replace(/^([a-z0-9]+-){2,}[a-z0-9-]+$/,t=>caption(t.replace(/-/g," ")))
                                        maximumLineCount: 1
                                    }
                                    Hint {
                                        Layout.fillWidth: true
                                        Layout.rightMargin: page===0 ? 27 : 0
                                        font.pixelSize: 13
                                        text: (card.modelData.snippet || card.modelData.body || "").replace(/\s+/g," ")
                                        color: muted
                                        wrapMode: Text.Wrap
                                        maximumLineCount: 2
                                    }
                                }
                                CheckBox {
                                    id: pickNote
                                    visible: page===0 && !card.modelData.fileId && card.modelData.sensitivity !== "sealed"
                                    checked: card.chosen
                                    anchors.right: parent.right; anchors.rightMargin: 15
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 34; height: 34
                                    Accessible.name: "Select " + card.modelData.title
                                    indicator: Rectangle {
                                        anchors.centerIn: parent; width: 17; height: 17; radius: 5
                                        color: pickNote.checked ? accent : win.paper
                                        border.color: pickNote.hovered || pickNote.checked || pickNote.visualFocus ? accent : win.outline
                                        Glyph { anchors.fill: parent; anchors.margins: 1; visible: pickNote.checked; ink: win.accentInk; symbol: "check" }
                                    }
                                    onClicked: togglePick(card.modelData.id)
                                }
                                Rectangle {
                                    anchors.bottom: parent.bottom; x: 24; width: parent.width-48
                                    height: 1; color: edge; visible: !card.hovered && !card.chosen && !card.viewing
                                }
                                onClicked: if (page===0) openResult(modelData); else guard(() => select(card.modelData))
                            }
                            ColumnLayout {
                                visible: page===0 && !filtered.length && !editing
                                width: parent.width - 46
                                x: 23; y: 28; spacing: 12
                                Txt { text: narrowed ? "No matching memories" : "Start with a memory"; font.pixelSize: 18; font.weight: Font.DemiBold }
                                Hint {
                                    Layout.fillWidth: true; font.pixelSize: 14; wrapMode: Text.Wrap
                                    text: narrowed ? "Try another phrase or clear the filters." : "Save a useful detail here. Search by topic or select memories to copy into a chat."
                                }
                                Btn { primary: true; text: narrowed ? "Clear search" : "New memory"; onClicked: narrowed ? clearSearch() : note() }
                                Btn { visible: !narrowed && !learningOn && !brainPaused; text: "Connect an agent"; onClicked: { settingsTab=3; navigate(3) } }
                            }
                        }
                        RowLayout {
                            visible: page===0 && picked.length > 0
                            Layout.fillWidth: true; Layout.margins: 14
                            Btn { text: "Clear"; quiet: true; onClicked: picked=[] }
                            Btn {
                                objectName: "copyPicked"
                                Layout.fillWidth: true; primary: true
                                text: "Copy " + picked.length + " for chat"
                                onClicked: copyNotes(library.filter(n=>picked.includes(n.id)))
                            }
                        }
                    }
                }
                Rectangle {
                    visible: memoryPanel.visible
                    implicitWidth: 1
                    Layout.fillHeight: true
                    color: edge
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    MemoryMap {
                        id: memoryMap
                        objectName: "memoryMap"
                        anchors.fill: parent
                        host: win
                        visible: page===0 && !editing && !detailOpen
                    }
                    ColumnLayout {
                        anchors.centerIn: parent
                        visible: page !== 0 && !fresh && (inbox ? !session.items.length : !current.id)
                        spacing: 12
                        Txt {
                            Layout.alignment: Qt.AlignHCenter
                            font.pixelSize: 22
                            font.weight: Font.DemiBold
                            text: inbox ? (query.text || filtersOpen ? "No matches" : reviewMode === 2 ? "No leftover import entries" : activityTab === 1 ? "Nothing saved yet" : "All caught up") : page === 2 ? "Nothing archived" : query.text || areaFilter.text ? "No matches" : "Your memory library"
                        }
                        Hint {
                            Layout.alignment: Qt.AlignHCenter
                            text: inbox ? (reviewMode === 2 ? "Imported headings and references appear here." : activityTab === 1 ? "Notes you save from suggestions appear here." : "What agents suggest waits here until you save it.") : page === 2 ? "Archived memories stay here." : "Save a decision, a preference or a useful detail."
                        }
                        Btn {
                            visible: page === 0 || (inbox && !learningOn && !query.text)
                            Layout.alignment: Qt.AlignHCenter
                            Layout.topMargin: 8
                            text: inbox ? "Learning settings" : "New memory"
                            primary: true
                            onClicked: {
                                if (inbox) {
                                    settingsTab = 0;
                                    navigate(3);
                                } else note();
                            }
                        }
                    }
                    ColumnLayout {
                        visible: inbox && !editing && session.items.length > 0
                        anchors.fill: parent
                        anchors.margins: win.width < 1100 ? 18 : 26
                        spacing: 12
                        Txt {
                            Layout.fillWidth: true
                            font.pixelSize: 22
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            text: session.title || ""
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Hint {
                                objectName: "sessionSummary"
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: savedView ? (session.project || "") + "  ·  " + receipt(session)
                                      : (session.folderGroup ? session.items.length + (session.items.length === 1 ? " note" : " notes") : session.project || "") + "  ·  " + caption(session.agent) + (session.imported ? " import" : session.items[0]?.check ? " compared your saved notes" : session.items[0]?.agentThread ? " thread run by an agent" : " session") + (session.date ? "  ·  " + Qt.formatDateTime(new Date(session.date), "MMM d, yyyy") : "")
                            }
                            Btn {
                                visible: !!session.items[0]?.import_batch_id && (savedView || session.imported)
                                text: session.folderGroup ? "Undo entire import" : "Undo batch"
                                quiet: true
                                onClicked: undoBatch(session.items[0].import_batch_id)
                            }
                            Btn {
                                objectName: "copyReviewPrompt"
                                visible: !!session.items[0]?.check || (!savedView && session.items.some(m => (m.similar || []).length || m.changeCheck))
                                text: "Copy review prompt"
                                quiet: true
                                onClicked: brain.copy("decide")
                            }
                            Btn {
                                objectName: "undoReceipt"
                                visible: savedView && session.batch.startsWith("session:") && !session.items[0]?.import_batch_id
                                text: "Undo batch"
                                quiet: true
                                onClicked: undoSessionBatch(session.batch)
                            }
                        }
                        Txt {
                            objectName: "sessionHelp"
                            text: reviewMode === 2 ? "Headings, keywords and references from an import that didn’t become notes. Dismiss any you don’t need."
                                : savedView ? (session.acceptedBy === "agent" && session.items[0]?.decidedReason ? caption(session.items[0].decidedReason) + ". " : "") +
                                              (session.items.some(m => m.canUndoSave) ? "Undo save moves just that note to Archive." : "These memories are in your library.")
                                : session.items[0]?.check ? "Agents keep using " + (session.items[0].check.sides.length > 1 ? "both notes" : "this note") + " until you decide."
                                : session.section === "needs" ? "This needs your own decision before agents can use it."
                                : session.imported ? "Agents can’t use these until you save them."
                                : ""
                            visible: !!text
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: muted
                            font.pixelSize: 13
                        }
                        Repeater {
                            model: session.section === "needs" ? (session.items[0]?.conflicts || []) : []
                            ColumnLayout {
                                id: clash
                                required property var modelData
                                objectName: "conflictCard"
                                Layout.fillWidth: true
                                spacing: 8
                                Txt {
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                    font.weight: Font.DemiBold
                                    color: win.warningInk
                                    text: "Contradicts " + (clash.modelData.otherPending ? "another suggestion" : "a saved note") +
                                          (clash.modelData.otherTitle ? ": " + clash.modelData.otherTitle : "")
                                }
                                Txt {
                                    objectName: "conflictTheirs"
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                    color: muted
                                    text: (clash.modelData.otherPending ? "Other suggestion says: " : "Saved note says: ") + clash.modelData.theirs
                                }
                                Txt {
                                    objectName: "conflictMine"
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                    text: "This suggestion says: " + clash.modelData.mine
                                }
                                RowLayout {
                                    Btn {
                                        objectName: "conflictReplace"
                                        primary: true
                                        text: clash.modelData.otherPending ? "Keep this one" : "Replace old"
                                        onClicked: settleConflict(session.items[0], clash.modelData, "replace")
                                    }
                                    Btn {
                                        objectName: "conflictBoth"
                                        text: "Keep both"
                                        onClicked: settleConflict(session.items[0], clash.modelData, "both")
                                    }
                                    Item { Layout.fillWidth: true }
                                    Btn {
                                        objectName: "conflictDismiss"
                                        text: "Dismiss"
                                        quiet: true
                                        onClicked: settleConflict(session.items[0], clash.modelData, "dismiss")
                                    }
                                }
                            }
                        }
                        Rule { objectName: "sessionRule" }
                        Flickable {
                            id: checkCard
                            readonly property var m: session.items[0] || ({})
                            readonly property var check: m.check || ({})
                            readonly property string finding: m.id || ""
                            onFindingChanged: { contentY = 0; adviceBody.room = 0; }
                            objectName: "noteCheckCard"
                            visible: !!m.check
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            // The scroll bar sits in the pane's margin, so the cards line up with the rules.
                            Layout.rightMargin: -12
                            clip: true
                            contentHeight: checkBody.implicitHeight
                            ScrollBar.vertical: ScrollBar {}
                            ColumnLayout {
                                id: checkBody
                                width: checkCard.width - 12
                                spacing: 12
                                Txt {
                                    objectName: "noteCheckReason"
                                    Layout.fillWidth: true
                                    Layout.topMargin: 9
                                    wrapMode: Text.Wrap
                                    font.weight: Font.DemiBold
                                    color: win.warningInk
                                    text: checkCard.check.reason || ""
                                }
                                Txt {
                                    objectName: "noteCheckChat"
                                    visible: !!checkCard.check.chat
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                    text: "From a chat with " + caption(checkCard.m.source_agent) + ": “" + (checkCard.check.chat || "") + "”"
                                }
                                GridLayout {
                                    Layout.fillWidth: true
                                    columns: width >= 620 ? 2 : 1
                                    columnSpacing: 12
                                    rowSpacing: 12
                                    Repeater {
                                        model: checkCard.check.sides || []
                                        Rectangle {
                                            id: checked
                                            required property var modelData
                                            required property int index
                                            readonly property var other: (checkCard.check.sides || [])[1 - index]
                                            objectName: "noteCheckSide" + index
                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            Layout.preferredWidth: 1
                                            implicitHeight: checkedText.implicitHeight + 28
                                            radius: 10
                                            color: win.subtle
                                            border.color: edge
                                            ColumnLayout {
                                                id: checkedText
                                                anchors { fill: parent; margins: 14 }
                                                spacing: 6
                                                RowLayout {
                                                    Layout.fillWidth: true
                                                    Hint {
                                                        Layout.fillWidth: true
                                                        text: [checked.modelData.stale ? (checkCard.check.verdict === "duplicate" ? "Adds nothing" : "Probably outdated") : "",
                                                               reach(checked.modelData.area),
                                                               Qt.formatDateTime(new Date(checked.modelData.date), "MMM d")].filter(Boolean).join("  ·  ")
                                                    }
                                                    Btn {
                                                        objectName: "noteCheckEdit" + checked.index
                                                        quiet: true
                                                        text: "Edit"
                                                        onClicked: editNote(checked.modelData.id)
                                                    }
                                                }
                                                Txt {
                                                    // Derived titles repeat the body's opening words.
                                                    visible: !checked.modelData.body.startsWith(text.replace(/…$/, ""))
                                                    Layout.fillWidth: true
                                                    wrapMode: Text.Wrap
                                                    text: checked.modelData.title
                                                    font.pixelSize: 15
                                                    font.weight: Font.DemiBold
                                                }
                                                // The passage in question first: a long note can bury it.
                                                Txt {
                                                    visible: !!checked.modelData.quote && checked.modelData.body.length > 300
                                                    Layout.fillWidth: true
                                                    wrapMode: Text.Wrap
                                                    text: "“" + checked.modelData.quote + "”"
                                                }
                                                Text {
                                                    Layout.fillWidth: true
                                                    textFormat: Text.PlainText
                                                    wrapMode: Text.Wrap
                                                    maximumLineCount: 14
                                                    elide: Text.ElideRight
                                                    color: muted
                                                    font.pixelSize: 14
                                                    text: checked.modelData.body
                                                }
                                                Item { Layout.fillHeight: true }
                                                Btn {
                                                    // Settling names the note that goes.
                                                    readonly property string goes: checked.other ? checked.other.id : checked.modelData.id
                                                    objectName: "noteCheckKeep" + checked.index
                                                    Layout.topMargin: 6
                                                    primary: checkCard.check.advice === goes
                                                    text: checked.other ? "Keep only this" : "Archive note"
                                                    onClicked: settleCheck(checkCard.m, goes)
                                                }
                                            }
                                        }
                                    }
                                }
                                Btn {
                                    objectName: "noteCheckBoth"
                                    Layout.alignment: Qt.AlignHCenter
                                    Layout.bottomMargin: 12
                                    primary: checkCard.check.advice === "keep"
                                    text: (checkCard.check.sides || []).length > 1 ? "Both are right" : "Still right"
                                    onClicked: settleCheck(checkCard.m, "keep")
                                }
                                Rule {}
                                // A recommendation can arrive or change while the owner is about to click. It comes after
                                // every choice and keeps the most room it has needed, so it never moves one.
                                ColumnLayout {
                                    id: adviceBody
                                    property real room: 0
                                    onImplicitHeightChanged: room = Math.max(room, implicitHeight)
                                    objectName: "noteCheckFooter"
                                    Layout.fillWidth: true
                                    Layout.minimumHeight: room
                                    Layout.alignment: Qt.AlignTop
                                    spacing: 6
                                    Hint {
                                        visible: !checkCard.check.advice
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        text: "Not sure? Copy the review prompt and paste it into an agent in this project. Its recommendation appears here."
                                    }
                                    Txt {
                                        objectName: "noteCheckAdvice"
                                        visible: !!checkCard.check.advice
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        maximumLineCount: 2
                                        elide: Text.ElideRight
                                        font.weight: Font.DemiBold
                                        text: checkCard.visible ? adviceText(checkCard.check) : ""
                                    }
                                    Txt {
                                        objectName: "noteCheckAdviceWhy"
                                        visible: !!checkCard.check.advice
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        text: checkCard.check.adviceWhy || ""
                                    }
                                    Item { Layout.fillHeight: true }
                                }
                            }
                        }
                        ListView {
                            id: reviewList
                            objectName: "reviewList"
                            visible: !checkCard.visible
                            clip: true
                            Layout.fillWidth: true
                            Layout.rightMargin: -12
                            Layout.fillHeight: true
                            model: session.items
                            ScrollBar.vertical: ScrollBar {}
                            delegate: ColumnLayout {
                                id: suggestion
                                objectName: "suggestion-" + m.id
                                required property var modelData
                                property var m: modelData
                                // A similar note shows the two side by side, with its own choices.
                                readonly property bool comparing: !savedView && (m.similar || []).length > 0
                                // What an agent recommends for a change to a saved note.
                                readonly property var pick: similarPicks[m.changeCheck] || ({})
                                // What an edit or a replacement would change. A forget's own text is already that note's.
                                readonly property string before: !savedView && m.target_id && m.previous?.body !== m.body ? m.previous?.body || "" : ""
                                // Text folds only when that hides a good part of it.
                                readonly property bool open: !!unfolded[m.id]
                                readonly property int foldAbove: 6
                                readonly property bool foldsText: !comparing && wholeText.lineCount > foldAbove
                                readonly property bool foldsBefore: wholeBefore.lineCount > foldAbove
                                width: ListView.view.width - 12
                                spacing: 9
                                Text { id: wholeText; visible: false; width: suggestion.width; wrapMode: Text.Wrap; textFormat: Text.PlainText; font.pixelSize: 15; text: excerpt(suggestion.m) }
                                Text { id: wholeBefore; visible: false; width: suggestion.width; wrapMode: Text.Wrap; textFormat: Text.PlainText; font: beforeText.font; text: suggestion.before }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 9
                                    Txt {
                                        text: suggestion.m.title || ""
                                        font.pixelSize: 16
                                        font.weight: Font.DemiBold
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        visible: text !== session.title && !suggestion.comparing
                                    }
                                    Hint {
                                        color: accent
                                        text: (suggestion.m.autoSaved ? "Auto-saved  ·  " : suggestion.m.action && suggestion.m.action !== "add" ? caption(suggestion.m.action) + "  ·  " : "") + caption(suggestion.m.kind) + "  ·  " + caption(suggestion.m.sensitivity) + (suggestion.m.area ? "  ·  " + reach(suggestion.m.area) : "")
                                    }
                                }
                                Txt {
                                    id: beforeText
                                    objectName: "before-" + suggestion.m.id
                                    visible: !!suggestion.before
                                    text: suggestion.before ? "Current memory\n" + suggestion.before : ""
                                    maximumLineCount: suggestion.foldsBefore && !suggestion.open ? 4 : 100000
                                    elide: Text.ElideRight
                                    wrapMode: Text.Wrap
                                    color: muted
                                    Layout.fillWidth: true
                                }
                                Txt {
                                    visible: !!text
                                    // Similar notes still in the library get their own card below.
                                    text: [suggestion.m.reviewReason, ...(suggestion.m.flags || []).filter(x => !x.startsWith("similar:") || !suggestion.m.similar).map(x => x === "instruction-like" ? "Contains instructions" : x.startsWith("similar:") ? "Similar to an existing memory" : x),
                                           ...((suggestion.m.needsReview || []).some(r => r.startsWith("conflict:")) ? ["Contradicts another note"] : []),
                                           ...((suggestion.m.needsReview || []).includes("changes-your-note") ? ["Changes a note you wrote or confirmed"] : []),
                                           ...((suggestion.m.needsReview || []).includes("unusable-area") ? ["Area that folders don’t recall"] : [])].filter(Boolean).join("  ·  ")
                                    color: win.warningInk
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                }
                                Repeater {
                                    model: savedView ? [] : (suggestion.m.similar || [])
                                    ColumnLayout {
                                        id: alike
                                        required property var modelData
                                        objectName: "similarCard"
                                        Layout.fillWidth: true
                                        Layout.topMargin: 4
                                        spacing: 10
                                        // Long notes start at their first lines; both panels expand together.
                                        readonly property string key: suggestion.m.id + "/" + modelData.otherId
                                        readonly property bool full: !!unfolded[key]
                                        property bool cutMine: false
                                        property bool cutTheirs: false
                                        readonly property var pick: similarPicks[modelData.check] || {}
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Txt {
                                                Layout.fillWidth: true
                                                wrapMode: Text.Wrap
                                                font.weight: Font.DemiBold
                                                color: win.warningInk
                                                text: "This suggestion is similar to a saved note"
                                            }
                                            Btn {
                                                objectName: "similarExpand"
                                                visible: alike.full || alike.cutMine || alike.cutTheirs
                                                quiet: true
                                                text: alike.full ? "Show less" : "Show full notes"
                                                onClicked: unfold(alike.key)
                                            }
                                        }
                                        // New on the left (top when narrow), saved on the right, so the
                                        // choice below reads against two clearly labelled sides.
                                        GridLayout {
                                            Layout.fillWidth: true
                                            columns: width >= 620 ? 2 : 1
                                            columnSpacing: 12
                                            rowSpacing: 12
                                            Repeater {
                                                model: [
                                                    {name: "similarMine", label: "New suggestion", fresh: true,
                                                     title: suggestion.m.title || "", body: excerpt(suggestion.m)},
                                                    {name: "similarTheirs", label: "Saved note", fresh: false,
                                                     title: alike.modelData.otherTitle || "", body: alike.modelData.theirs || ""}
                                                ]
                                                Rectangle {
                                                    id: side
                                                    required property var modelData
                                                    objectName: modelData.name + "Panel"
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true
                                                    Layout.preferredWidth: 1
                                                    implicitHeight: sideText.implicitHeight + 28
                                                    radius: 10
                                                    color: side.modelData.fresh ? "transparent" : win.subtle
                                                    border.color: side.modelData.fresh ? accent : edge
                                                    border.width: side.modelData.fresh ? 1.5 : 1
                                                    ColumnLayout {
                                                        id: sideText
                                                        anchors { fill: parent; margins: 14 }
                                                        spacing: 6
                                                        RowLayout {
                                                            Layout.fillWidth: true
                                                            // As tall as Edit, so both sides' text starts level.
                                                            Layout.minimumHeight: sideEdit.implicitHeight
                                                            Txt {
                                                                objectName: side.modelData.name + "Label"
                                                                Layout.fillWidth: true
                                                                text: side.modelData.label.toUpperCase()
                                                                font.pixelSize: 11
                                                                font.weight: Font.Bold
                                                                font.letterSpacing: .8
                                                                color: side.modelData.fresh ? accent : muted
                                                            }
                                                            Btn {
                                                                id: sideEdit
                                                                // Only the suggestion can be edited here.
                                                                objectName: "similarEdit"
                                                                visible: side.modelData.fresh
                                                                quiet: true
                                                                text: "Edit"
                                                                onClicked: decide(suggestion.m, "edit")
                                                            }
                                                        }
                                                        Txt {
                                                            // Derived titles repeat the body's opening words.
                                                            visible: !!text && !side.modelData.body.startsWith(text.replace(/…$/, ""))
                                                            Layout.fillWidth: true
                                                            wrapMode: Text.Wrap
                                                            text: side.modelData.title
                                                            font.pixelSize: 15
                                                            font.weight: Font.DemiBold
                                                        }
                                                        Text {
                                                            id: sideBody
                                                            objectName: side.modelData.name
                                                            Layout.fillWidth: true
                                                            textFormat: Text.PlainText
                                                            wrapMode: Text.Wrap
                                                            maximumLineCount: alike.full ? 100000 : 8
                                                            elide: Text.ElideRight
                                                            color: side.modelData.fresh ? ink : muted
                                                            font.pixelSize: 14
                                                            text: side.modelData.body
                                                        }
                                                        Binding {
                                                            target: alike
                                                            property: side.modelData.fresh ? "cutMine" : "cutTheirs"
                                                            value: sideBody.truncated
                                                        }
                                                        Item { Layout.fillHeight: true }
                                                        // Each side's button keeps that note: the choice sits on the note it is about.
                                                        Btn {
                                                            objectName: side.modelData.fresh ? "similarReplace" : "similarDismiss"
                                                            Layout.topMargin: 6
                                                            text: "Keep only this"
                                                            primary: alike.pick.choice === (side.modelData.fresh ? "replace" : "dismiss")
                                                            onClicked: settleConflict(suggestion.m, alike.modelData,
                                                                                      side.modelData.fresh ? "replace" : "dismiss", true)
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                        Btn {
                                            objectName: "similarBoth"
                                            Layout.alignment: Qt.AlignHCenter
                                            text: "Keep both"
                                            primary: alike.pick.choice === "both"
                                            onClicked: settleConflict(suggestion.m, alike.modelData, "both", true)
                                        }
                                        AdviceBox {
                                            name: "similar"
                                            pick: alike.pick
                                            summary: similarAdviceText(alike.pick)
                                        }
                                    }
                                }
                                Txt {
                                    objectName: "preview-" + suggestion.m.id
                                    visible: suggestion.foldsText && !suggestion.open
                                    text: excerpt(suggestion.m).replace(/\s+/g, " ")
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                    wrapMode: Text.Wrap
                                    font.pixelSize: 15
                                    Layout.fillWidth: true
                                }
                                TextEdit {
                                    objectName: "full-" + suggestion.m.id
                                    visible: !suggestion.comparing && (suggestion.open || !suggestion.foldsText) && !!text && text !== suggestion.m.title && text !== session.title
                                    readOnly: true
                                    selectByMouse: true
                                    text: wholeText.text
                                    color: ink
                                    textFormat: TextEdit.PlainText
                                    font.pixelSize: 15
                                    wrapMode: Text.Wrap
                                    Layout.fillWidth: true
                                }
                                RowLayout {
                                    visible: !suggestion.comparing || suggestion.foldsBefore
                                    Layout.fillWidth: true
                                    Layout.topMargin: 4
                                    Layout.bottomMargin: 9
                                    Btn {
                                        visible: suggestion.foldsText || suggestion.foldsBefore
                                        quiet: true
                                        objectName: "details-" + suggestion.m.id
                                        text: suggestion.open ? "Show less" : "Show more"
                                        onClicked: unfold(suggestion.m.id)
                                    }
                                    Item {
                                        Layout.fillWidth: true
                                    }
                                    Btn {
                                        objectName: "undoAutoSave"
                                        visible: savedView && !!suggestion.m.canUndoSave
                                        text: "Undo save"
                                        onClicked: undoSave(suggestion.m.id)
                                    }
                                    Btn {
                                        text: "Dismiss"
                                        objectName: "dismiss-" + suggestion.m.id
                                        quiet: true
                                        primary: suggestion.pick.choice === "dismiss"
                                        visible: !savedView && !suggestion.comparing
                                        onClicked: decide(suggestion.m, "reject")
                                    }
                                    Btn {
                                        text: "Edit"
                                        quiet: true
                                        visible: !savedView && suggestion.m.action !== "forget" && !suggestion.comparing
                                        onClicked: decide(suggestion.m, "edit")
                                    }
                                    Btn {
                                        // A forget's receipt shows a note that is now in Archive, not the library.
                                        visible: !(savedView && suggestion.m.status === "archived") && !suggestion.comparing
                                        text: savedView ? "Open in library" : suggestion.m.action === "forget" ? "Archive" : suggestion.m.action === "update" ? "Apply edit" : suggestion.m.action === "supersede" ? "Replace" : "Save"
                                        objectName: "accept-" + suggestion.m.id
                                        primary: suggestion.pick.choice ? suggestion.pick.choice === "replace" : !savedView && reviewMode !== 2 && session.items.length === 1 && !(suggestion.m.conflicts || []).length && !(suggestion.m.similar || []).length
                                        onClicked: {
                                            if (savedView) {
                                                let id = suggestion.m.id;
                                                navigate(0);
                                                refresh(id);
                                                detailOpen = true;
                                            } else
                                                decide(suggestion.m, "accept");
                                        }
                                    }
                                }
                                AdviceBox {
                                    name: "change"
                                    visible: !savedView && !!suggestion.m.changeCheck
                                    pick: suggestion.pick
                                    summary: changeAdviceText(suggestion.pick, suggestion.m.action)
                                }
                                Rule {}
                            }
                        }
                        Hint {
                            objectName: "keysHint"
                            visible: queueKeys
                            text: (canQuickSave ? "S save  ·  " : "") + "D dismiss  ·  " +
                                  (session.items[0]?.action !== "forget" ? "E edit  ·  " : "") + "↑ ↓ move"
                        }
                        RowLayout {
                            visible: !savedView && session.section !== "needs" && (session.items.length > 1 || reviewMode === 2)
                            Layout.fillWidth: true
                            Btn {
                                quiet: true
                                text: "Dismiss all " + filtered.length + " sources"
                                visible: reviewMode === 2
                                onClicked: many(filtered, true, true)
                            }
                            Item {
                                Layout.fillWidth: true
                            }
                            Btn {
                                objectName: "saveGroup"
                                text: (reviewMode === 2 ? "Dismiss group" : "Save group") + " (" + session.items.length + ")"
                                primary: reviewMode === 1
                                visible: session.items.length > 1
                                onClicked: many(session.items, reviewMode === 2, false)
                            }
                        }
                    }
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 26
                        anchors.leftMargin: memoryPanel.visible ? 26 : Math.max(26, (parent.width - 780) / 2)
                        anchors.rightMargin: anchors.leftMargin
                        visible: (editing || (page===0 ? detailOpen : !inbox)) && (!!current.id || fresh)
                        spacing: editing ? 10 : 14
                        RowLayout {
                            IconButton { visible: !editing && page===0; text: readingNote ? "Back to collection" : "Back to map"; symbol:"back"; onClicked: backFromDetail() }
                            Hint {
                                Layout.fillWidth: true
                                font.pixelSize: fresh ? 21 : 12
                                font.weight: fresh ? Font.DemiBold : Font.Normal
                                color: fresh ? ink : muted
                                text: fresh ? "New memory" : inbox ? "Edit suggestion from " + caption(current.source_agent || "import") : caption(current.kind) + "   ·   " + caption(current.sensitivity) + "   ·   " + caption(current.source_agent || "You") + "   ·   Version " + (current.rev || 1)
                            }
                            Btn {
                                visible: fresh && editing
                                text: optionsOpen ? "Hide details" : "Details and privacy"
                                quiet: true
                                leftPadding: 32
                                Glyph { anchors.left: parent.left; anchors.leftMargin: 9; anchors.verticalCenter: parent.verticalCenter; symbol: "privacy"; ink: muted; width: 16; height: 16 }
                                onClicked: optionsOpen = !optionsOpen
                            }
                            Btn {
                                visible: !editing && !!current.import_batch_id && page !== 2
                                quiet: true
                                text: "Undo batch"
                                onClicked: undoBatch(current.import_batch_id)
                            }
                        }
                        Txt {
                            visible: page === 2 && !!current.cleanup
                            Layout.fillWidth: true
                            text: "Archived automatically · " + (current.cleanup || "")
                            color: muted
                        }
                        Txt {
                            visible: inbox && text.length > 0
                            Layout.fillWidth: true
                            text: (current.flags || []).join("   ·   ")
                            color: win.warningInk
                        }
                        Txt {
                            visible: inbox && !!current.target_id
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            color: muted
                            text: "Current   " + ((current.previous || {}).body || "")
                        }
                        Field {
                            id: headline
                            objectName: "headline"
                            visible: editing
                            Layout.fillWidth: true
                            placeholderText: fresh ? "Title (optional)" : "Title"
                            Accessible.name: "Memory title"
                            maximumLength: 200
                            onAccepted: body.forceActiveFocus()
                            font.pixelSize: 19
                            font.weight: Font.DemiBold
                            implicitHeight: 43
                        }
                        Hint {
                            visible: page === 0 && !editing && !!current.matchLabel
                            Layout.fillWidth: true
                            color: accent
                            objectName: "detailMatch"
                            text: current.matchLabel || ""
                        }
                        // The map no longer labels topics, so the topic opens from here.
                        Hint {
                            id: detailTopic
                            objectName: "detailTopic"
                            readonly property string group: topicById[current.id]?.name || ""
                            readonly property string action: topic === group ? "Show every topic" : "Show only " + group
                            visible: page === 0 && !editing && !!current.topic
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: current.topic || ""
                            color: group && topicLink.hovered ? accent : muted
                            font.underline: group && topicLink.hovered
                            Accessible.role: group ? Accessible.Link : Accessible.StaticText
                            Accessible.description: group ? action : ""
                            Accessible.onPressAction: if (group) filterTopic(group)
                            ToolTip.visible: !!group && topicLink.hovered
                            ToolTip.text: action
                            ToolTip.delay: 500
                            HoverHandler { id: topicLink; enabled: !!detailTopic.group; cursorShape: Qt.PointingHandCursor }
                            TapHandler { enabled: !!detailTopic.group; onTapped: filterTopic(detailTopic.group) }
                        }
                        Txt {
                            visible: !editing
                            Layout.fillWidth: true
                            text: current.title || ""
                            font.pixelSize: 24
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                        }
                        RowLayout {
                            visible: !!currentHint
                            Layout.fillWidth: true
                            Hint {
                                objectName: "maintenanceHint"
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                elide: Text.ElideNone
                                color: win.warningInk
                                text: {
                                    const h = currentHint
                                    if (!h) return ""
                                    const lines = []
                                    if (h.expired) lines.push("Expired. Excluded from automatic recall.")
                                    if (h.aging) lines.push("This version or status may be out of date.")
                                    if (h.project) lines.push("This project ID looks temporary. Recall may miss this note in your usual folder.")
                                    if (h.check) lines.push(h.check)
                                    else if (h.kind === "conflict") lines.push("Another note may contradict this one.")
                                    else if (h.kind === "duplicate") lines.push("Another note has matching text.")
                                    else if (h.kind === "overlap") lines.push("Another note has similar wording.")
                                    return lines.join(" ")
                                }
                            }
                            Btn {
                                objectName: "compareMemory"
                                visible: !!currentHint?.other
                                text: "Open the other note"
                                quiet: true
                                onClicked: {
                                    const other = currentHint.other;
                                    clearSearch();
                                    refresh(other);
                                    // Open only that note; a filter or a change since must not open another.
                                    if (current.id === other)
                                        detailOpen = true;
                                    else {
                                        toastText.text = "That note is no longer in your library.";
                                        toast.open();
                                    }
                                }
                            }
                        }
                        RowLayout {
                            visible: editing && (!fresh || optionsOpen)
                            Field {
                                id: area
                                Layout.preferredWidth: 1
                                Layout.fillWidth: true
                                placeholderText: "Area"
                                onTextEdited: if (/^(money|people|health)(\/|$)/i.test(text.trim()) && level.currentIndex === 0)
                                    level.currentIndex = 1
                            }
                            Pick {
                                id: kind
                                model: kinds
                                Layout.preferredWidth: 125
                            }
                            Pick {
                                id: level
                                model: levels
                                Layout.preferredWidth: 111
                            }
                        }
                        Rule { visible: !editing }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: editing ? 104 : 50
                            radius: 9
                            color: paper
                            border.color: !editing ? "transparent" : body.activeFocus ? accent : edge
                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 1
                                spacing: 0
                                RowLayout {
                                    visible: editing
                                    Layout.fillWidth: true
                                    Layout.margins: 5
                                    spacing: 1
                                    Btn {
                                        objectName: "attachFiles"
                                        visible: canAttach
                                        enabled: !documents.busy
                                        quiet: true
                                        text: "Attach files"
                                        leftPadding: 32
                                        Glyph { symbol: "attach"; ink: accent; width: 17; height: 17; anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; anchors.leftMargin: 9 }
                                        onClicked: filePicker.open()
                                    }
                                    IconButton {
                                        objectName: "attachFolder"
                                        visible: canAttach
                                        enabled: !documents.busy
                                        text: "Attach folder and subfolders"
                                        symbol: "folder"
                                        onClicked: folderPicker.open()
                                    }
                                    Rectangle { visible: canAttach; implicitWidth: 1; implicitHeight: 19; color: edge; Layout.rightMargin: 6 }
                                    IconButton { symbol: "list"; text: "Bulleted list"; objectName: "bullets"; onClicked: body.prefix("• ") }
                                    IconButton { symbol: "checklist"; text: "Checklist"; onClicked: body.prefix("- [ ] ") }
                                    IconButton { symbol: "quote"; text: "Quote"; onClicked: body.prefix("> ") }
                                    Item { Layout.fillWidth: true }
                                    Hint {
                                        visible: body.length > 0
                                        text: characterCount.toLocaleString(Qt.locale(), 'f', 0) + " / 20,000"
                                        color: characterCount > 20000 ? win.dangerInk : muted
                                        Layout.rightMargin: 6
                                    }
                                    IconButton { symbol: "undo"; text: "Undo"; enabled: body.canUndo; opacity: enabled ? 1 : .34; onClicked: { body.undo(); body.forceActiveFocus() } }
                                    IconButton { symbol: "redo"; text: "Redo"; enabled: body.canRedo; opacity: enabled ? 1 : .34; onClicked: { body.redo(); body.forceActiveFocus() } }
                                }
                                Rule { visible: editing }
                                ScrollView {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    contentWidth: availableWidth
                                    clip: true
                                    TextArea {
                                        id: body
                                        implicitWidth: 0
                                        Accessible.name: "Memory text"
                                        objectName: "body"
                                        readOnly: !editing
                                        selectByMouse: true
                                        color: ink
                                        wrapMode: Text.Wrap
                                        textFormat: TextEdit.PlainText
                                        placeholderText: !editing ? "" : !canAttach ? "What would you like to remember?" :
                                            documents.rows.length ? "Add a note about these files (optional)" : "Write a memory or drop files or folders here…"
                                        placeholderTextColor: muted
                                        font.pixelSize: 16
                                        padding: editing ? 15 : 5
                                        background: null
                                        function prefix(marker) {
                                            const range = brain.prefixLines(textDocument, selectionStart, selectionEnd, marker)
                                            forceActiveFocus()
                                            select(range[0], range[1])
                                        }
                                        function nextLine(event) {
                                            if (!editing || selectedText || event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier)) return
                                            const line = text.slice(0, cursorPosition).split("\n").pop()
                                            const marker = /^(• |- \[ \] |> )/.exec(line)?.[0]
                                            if (!marker) return
                                            if (line === marker) remove(cursorPosition - marker.length, cursorPosition)
                                            else insert(cursorPosition, "\n" + marker)
                                            event.accepted = true
                                        }
                                        Keys.onPressed: event => win.commandDelete(body, event)
                                        Keys.onReturnPressed: event => { event.accepted = false; nextLine(event) }
                                        Keys.onEnterPressed: event => { event.accepted = false; nextLine(event) }
                                    }
                                }
                            }
                        }
                        RowLayout {
                            visible: !inbox && (!!documents.message || files.count > 3)
                            Hint {
                                Layout.fillWidth: true
                                text: documents.message || (files.count + " attached files")
                                color: documents.busy ? accent : muted
                                maximumLineCount: 2
                                wrapMode: Text.Wrap
                            }
                            Btn {
                                visible: documents.busy
                                text: "Stop reading"
                                quiet: true
                                onClicked: documents.stopReading()
                            }
                        }
                        ListView {
                            id: files
                            objectName: "attachmentList"
                            visible: count > 0 && !inbox
                            model: documents.rows
                            Layout.preferredHeight: Math.min(3, count) * 42
                            Layout.fillWidth: true
                            clip: true
                            ScrollBar.vertical: ScrollBar {}
                            delegate: RowLayout {
                                required property var modelData
                                required property int index
                                width: files.width - 10
                                height: 42
                                spacing: 6
                                Glyph { symbol: "document"; ink: accent; Layout.preferredWidth: 19; Layout.preferredHeight: 19 }
                                Txt {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: modelData.name
                                    elide: Text.ElideMiddle
                                    ToolTip.visible: fileHover.hovered
                                    ToolTip.text: modelData.name.replace(/&/g, "&amp;").replace(/</g, "&lt;")
                                    HoverHandler { id: fileHover }
                                }
                                Hint { text: modelData.size }
                                Btn {
                                    quiet: true
                                    objectName: "previewAttachment" + index
                                    text: !modelData.searchable ? "Name only" : modelData.partial ? "Partial text" : "View text"
                                    enabled: modelData.searchable
                                    onClicked: {
                                        fileText.filename = modelData.name
                                        fileText.extracted = documents.preview(index)
                                        fileText.open()
                                    }
                                }
                                IconButton {
                                    text: "Save a copy"
                                    symbol: "download"
                                    onClicked: {
                                        exportPicker.fileIndex = index
                                        exportPicker.selectedFile = StandardPaths.writableLocation(StandardPaths.DownloadLocation) + "/" + encodeURIComponent(modelData.basename)
                                        exportPicker.open()
                                    }
                                }
                                IconButton {
                                    objectName: "moveAttachment" + index
                                    visible: canAttach
                                    enabled: !documents.busy
                                    text: "Move to folder"
                                    symbol: "folder"
                                    onClicked: folderChooser.choose(index, modelData.name)
                                }
                                IconButton {
                                    visible: canAttach
                                    enabled: !documents.busy
                                    text: "Remove attachment"
                                    symbol: "close"
                                    onClicked: documents.remove(index)
                                }
                            }
                        }
                        Hint {
                            Layout.fillWidth: true
                            visible: editing || page === 0
                            objectName: "recallScope"
                            wrapMode: Text.Wrap
                            text: {
                                const privacy = editing ? level.currentIndex : levels.indexOf(current.sensitivity)
                                const location = editing ? area.text.trim() : current.area
                                if (privacy === 2) return documents.rows.length ? "Sealed · Files and note stay hidden from agents" : "Sealed · Hidden from agents"
                                if (privacy === 1) return "Private · Explicit lookup only in allowed folders"
                                if (documents.rows.length) return "Files stay local · Agents can look up the note, but it won’t be injected automatically"
                                return (location || "general") + "  ·  Automatic recall in allowed folders"
                            }
                        }
                        Rule {}
                        RowLayout {
                            Btn {
                                visible: page === 0 && !fresh && !editing
                                text: "Archive"
                                onClicked: perform("archive")
                            }
                            Btn {
                                visible: inbox && !editing
                                text: "Reject"
                                danger: true
                                onClicked: perform("reject")
                            }
                            Item {
                                Layout.fillWidth: true
                            }
                            Btn {
                                visible: editing
                                objectName: "cancelEdit"
                                text: "Cancel"
                                onClicked: if (fresh)
                                    refresh("")
                                else
                                    select(current)
                            }
                            Btn {
                                visible: page===0 && !editing && current.sensitivity!=="sealed"
                                text: "Copy for chat"
                                primary: true
                                onClicked: copyNotes([current])
                            }
                            Btn {
                                visible: page !== 2 && !editing && current.action !== "forget"
                                text: "Edit"
                                onClicked: editing = true
                            }
                            Btn {
                                visible: editing && !fresh && !inbox && !documents.rows.length && !documents.busy
                                text: "Supersede"
                                onClicked: confirm("Replace this memory?", "The previous version will move to Archive.", "Replace", () => perform("replace"), true)
                            }
                            Btn {
                                visible: inbox || editing
                                objectName: "saveMemory"
                                enabled: !editing || canSave
                                primary: true
                                text: inbox ? "Save to library" : fresh ? "Save memory" : "Save"
                                onClicked: perform(inbox ? "accept" : "save")
                            }
                            Btn {
                                visible: page === 2 && current.status === "archived"
                                primary: true
                                text: current.cleanup ? "Undo automatic archive" : "Restore"
                                onClicked: perform("restore")
                            }
                        }
                    }
                }
            }
        }

        SettingsView {
            id: settingsView
            host: win
            visible: page === 3
            Layout.fillHeight: true
            Layout.fillWidth: true
        }
    }
}
