import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs as Dialogs
import QtCore

ApplicationWindow {
    id: win
    width: 1150
    height: 742
    minimumWidth: 990
    minimumHeight: 650
    visible: true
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
    function setFloating(on) {
        const place = brain.floatingMap()
        if (!brain.saveFloatingMap(on, place.size)) return
        floating = on
        // Closing the floating map while this window is hidden closes Brain, as closing its last window would.
        if (!on && !visible) Qt.quit()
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
    readonly property var clusters: groupsForMap(mapTopics, memoryMap.labelLimit, "Other topics", topic)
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
    function groupsForMap(ranked, limit, overflow, selected) {
        const visible = ranked.slice()
        const hidden = visible.length > limit ? visible.splice(limit - 1) : []
        const index = hidden.findIndex(g => g.name === selected)
        if (index >= 0) {
            const chosen = hidden.splice(index, 1)[0]
            hidden.unshift(visible.pop())
            visible.push(chosen)
        }
        let project = 0, collection = mapColors.length - 1
        const groups = visible.map(g => ({name:g.name, ids:g.ids, files:g.files || 0,
            color:mapColors[g.files ? collection-- : project++]}))
        if (hidden.length) {
            const ids = []
            for (const g of hidden)
                for (const id of g.ids) ids.push(id)
            while (ranked.some(g => g.name === overflow)) overflow += "…"
            groups.push({name:overflow, color:dark ? "#a5b7da" : "#455588", ids, hidden})
        }
        return groups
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
    // Tab counts. Overlaps are counted on every Activity tab, unlike `comparisons`, which hides held notes.
    property int suggestionCount: 0
    property int overlapCount: 0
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
        if (inbox && (!!m.fragment !== (reviewMode === 2) || heldIds.has(m.id)))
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
    property var comparisons: []
    property string comparisonKey: ""
    readonly property bool comparing: inbox && reviewMode === 3
    property bool crossOnly: false
    readonly property var crossPairs: comparisons.filter(p => p.left.agent !== p.right.agent &&
        providerIds.includes(p.left.agent) && providerIds.includes(p.right.agent))
    readonly property var matches: (crossOnly ? crossPairs : comparisons).filter(p => !query.text ||
        [p.left, p.right].some(n => [n.agent, n.project, n.area, n.title, n.body].join(" ").toLowerCase().includes(query.text.toLowerCase())))
    readonly property var pair: matches.find(p => p.key === comparisonKey) || matches[0] || null
    readonly property var heldIds: {
        const ids = new Set();
        for (const p of comparisons) {
            if (p.left.pending) ids.add(p.left.id);
            if (p.right.pending) ids.add(p.right.id);
        }
        return ids;
    }
    function loadComparisons() {
        const priority = p => (p.left.pending || p.right.pending ? 8 : 0)
                           + (p.kind === "conflict" ? 4 : p.kind === "duplicate" ? 2 : 0)
                           + (p.left.agent !== p.right.agent ? 1 : 0);
        const pairs = brain.comparisons().sort((a, b) => priority(b) - priority(a));
        overlapCount = pairs.length;
        // Saved notes share ids with pair members, so the Saved tab must not hide them.
        comparisons = savedView ? [] : pairs;
        return pairs;
    }
    // Where recall can use a note, in words rather than an area path.
    function reach(area) {
        if (!area) return "";
        if (area === "prefs") return "All projects (preference)";
        if (area === "general") return "All projects";
        if (area.startsWith("project/")) return area.slice(8).split("/").map(caption).join(" / ") + " only";
        return area.split("/").map(caption).join(" / ");
    }
    function editVersion(id) {
        const suggestion = brain.browse(true, "active", "").find(m => m.id === id);
        if (suggestion)
            decide(suggestion, "edit");
        else
            refresh("");
    }
    // Keep a little context around the first difference, even deep in a long import.
    readonly property var comparisonPreview: {
        if (!comparing || !pair)
            return { excerpts: [], reason: "" };
        const sides = [pair.left, pair.right].map(n => (n.passage || n.body).trim().split(/\s+/));
        let first = 0;
        const shorter = Math.min(sides[0].length, sides[1].length);
        while (first < shorter && sides[0][first] === sides[1][first])
            ++first;
        let suffix = 0;
        while (suffix < shorter - first && sides[0][sides[0].length - suffix - 1] === sides[1][sides[1].length - suffix - 1])
            ++suffix;
        const changes = sides.map(words => words.slice(first, words.length - suffix).join(" "));
        const concise = first + suffix >= 2 && changes.every(s => s.length > 0 && s.length <= 32);
        if (first === shorter && sides[0].length === sides[1].length)
            first = 0;
        const excerpts = sides.map(words => {
            const start = words.length > 22 ? Math.max(0, first - 8) : 0;
            const end = start + 22;
            return (start ? "… " : "") + words.slice(start, end).join(" ") + (words.length > end ? " …" : "");
        });
        return { excerpts, reason: concise ? "“" + changes[0] + "” vs “" + changes[1] + "”" : pair.reason };
    }
    function resolve(key, choice) {
        const index = matches.findIndex(p => p.key === key);
        const success = brain.resolveComparison(key, choice);
        refresh("");
        if (!crossPairs.length) crossOnly = false;
        comparisonKey = matches[Math.min(index, matches.length - 1)]?.key || "";
        if (success && choice === "both") {
            toastText.text = "Marked as compatible. Nothing was saved or removed.";
            toast.open();
        }
    }
    function comparisonLabel(p) {
        return p.kind === "conflict" ? "Possible conflict" : p.kind === "duplicate" ? "Matching text" : "Related notes";
    }
    function removeVersion(key, note) {
        const verb = note.pending ? "Dismiss suggestion" : "Archive note";
        const message = note.pending ? "This dismisses the whole suggestion. The other version stays unchanged." :
            "This moves the whole note to Archive, including any other details it contains. You can restore it later.";
        confirm(verb + "?", message, verb, () => resolve(key, note.id), true);
    }
    property int reviewMode: 0
    property bool filtersOpen: false
    property var learning: ({})
    readonly property bool brainPaused: providers.some(p => learning[p.id]?.brain_paused)
    readonly property var activeProviders: providers.filter(p => learning[p.id]?.enabled)
    readonly property bool learningOn: activeProviders.length > 0
    readonly property int waitingSessions: providers.reduce((sum, p) => sum + (learning[p.id]?.queued || 0), 0)
    property bool changing: false
    property string selectedKey: ""
    readonly property bool savedView: inbox && reviewMode === 0
    readonly property int sources: dataRows.filter(m => m.fragment && !heldIds.has(m.id)).length
    readonly property var groups: {
        if (!inbox)
            return [];
        let result = [];
        let seen = new Map();
        for (let m of filtered) {
            let group = seen.get(m.groupKey);
            if (!group) {
                group = {
                    key: m.groupKey,
                    project: m.project,
                    folderGroup: m.folderGroup,
                    title: m.groupTitle || m.title,
                    items: [],
                    agent: m.source_agent || "Agent",
                    date: m.created_at,
                    imported: m.origin === "import"
                };
                seen.set(m.groupKey, group);
                result.push(group);
            }
            group.items.push(m);
            if (m.created_at > group.date) group.date = m.created_at;
        }
        result.sort((a, b) => (savedView ? 0 : a.project.localeCompare(b.project)) || b.date.localeCompare(a.date));
        return result;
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
        const ids = items.map(m => m.id);
        const count = ids.length;
        const verb = dismiss ? "Dismiss" : "Save";
        const changes = items.filter(m => m.action !== "add").length;
        const flagged = items.filter(m => (m.flags || []).length || m.reviewReason).length;
        const scope = acrossGroups ? "all matching groups" : "this group";
        let message = dismiss ? "Remove matching entries from " + scope + ". Your source files won’t change." :
                                "Save every match in " + scope + ", including those out of view.";
        if (!dismiss && changes)
            message += " " + changes + (changes === 1 ? " change affects an existing memory." : " changes affect existing memories.");
        const instructions = items.filter(m => (m.flags || []).includes("instruction-like")).length;
        const warning = dismiss || !flagged ? "" : instructions === flagged
            ? flagged + (flagged === 1 ? " suggestion contains instructions." : " suggestions contain instructions.")
            : flagged + (flagged === 1 ? " suggestion has a warning." : " suggestions have warnings.");
        confirm(verb + " " + count + (dismiss ? " sources?" : " suggestions?"), message, verb + " " + count, function () {
            if (brain.acceptMany(ids, dismiss))
                refresh("", true);
        }, dismiss, warning);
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
        } else if (op === "accept" && m.action === "forget")
            confirm("Archive this memory?", "Agents will stop using it. You can restore it from Archive.", "Archive", () => perform(op), true);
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
        if (updated && !editing && (savedView || page === 0))
            refresh(current.id, inbox);
        else if (updated && inbox && !editing)
            loadComparisons();
    }
    function select(m) {
        if (m && m.groupKey)
            selectedKey = m.groupKey;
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
            view.contentY = item.y + Math.min(mark.offset, item.height - 1);
            view.returnToBounds();
        }
    }
    function refresh(prefer, keepPlace = false) {
        loadRows(prefer,keepPlace,false)
    }
    function loadRows(prefer, keepPlace, searching) {
        const groupKey = session.key;
        const oldIndex = groups.findIndex(g => g.key === groupKey);
        const notes = keepPlace ? anchor(reviewList, session.items, "id") : null;
        const sidebar = keepPlace ? anchor(groupList, groups, "key") : null;
        let pairs = [];
        if (inbox) {
            pending = brain.pending();
            pairs = loadComparisons();
        } else {
            comparisons = [];
        }
        if (page === 0 && !searching) {
            library = brain.browse(false,"active","")
            scanDelay.restart()
            picked = picked.filter(id => library.some(m => m.id===id && m.sensitivity!=="sealed"))
            if (!prefer) detailOpen = false
        }
        dataRows = page===0 && !query.text.trim() ? library : comparing ? [] : brain.browse(inbox, savedView ? "saved" : page === 2 ? status.currentText : "active", query.text.trim());
        if (inbox) {
            const held = new Set();
            for (const p of pairs)
                for (const n of [p.left, p.right])
                    if (n.pending) held.add(n.id);
            const rows = savedView || comparing || query.text.trim() ? brain.browse(true, "active", "") : dataRows;
            suggestionCount = rows.filter(m => !m.fragment && !held.has(m.id)).length;
        }
        searchApplied = page === 0 && !!query.text.trim()
        if (searchApplied) browseAll = false
        if (keepPlace && oldIndex >= 0 && groups.length && !groups.some(g => g.key === groupKey))
            selectedKey = groups[Math.min(oldIndex, groups.length - 1)].key;
        select(filtered.find(m => m.id === prefer && m.fileId === current.fileId) ||
               filtered.find(m => m.id === prefer) || (inbox ? session.items[0] : filtered[0]));
        if (!current.id || searching) detailOpen = false
        if (keepPlace) {
            restoreAnchor(groupList, groups, "key", sidebar);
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
    function navigate(index) { openPage(index, "") }
    // From a notification: the suggestions in Activity, with the notified group selected.
    function showSuggestion(id) {
        guard(function () {
            editing = false;
            openPage(1, "");
            reviewMode = 1;
            refresh(id);
        });
    }
    function openPage(index, compareKey) {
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
            // Suggestions first when any wait; otherwise show what was saved automatically.
            reviewMode = compareKey ? 3 : index === 1 && brain.pending() > 0 ? 1 : 0;
            if (compareKey) {
                crossOnly = false
                comparisonKey = compareKey
            }
            filtersOpen = false;
            query.clear();
            areaFilter.clear();
            source.clear();
            kindFilter.currentIndex = 0;
            levelFilter.currentIndex = 0;
            refresh("");
            if (index===0) query.forceActiveFocus()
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
        enabled: page === 0 && !dialog.visible && !fileText.opened && !documents.busy && !exportPicker.visible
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
    Component.onCompleted: {
        brain.keepRunning(floating)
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
            if (value !== pending && inbox && !savedView && !editing)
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
                    if (inbox || page === 2) select(filtered[0])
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
                    visible: !comparing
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
                    onTextEdited: { detailOpen=false; select(filtered[0]) }
                }
                Field {
                    id: source
                    visible: inbox
                    placeholderText: "Agent or batch"
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    onTextEdited: select(filtered[0])
                }
                Pick {
                    id: kindFilter
                    model: ["All kinds"].concat(kinds)
                    Layout.preferredWidth: 135
                    onActivated: { detailOpen=false; select(filtered[0]) }
                }
                Pick {
                    id: levelFilter
                    objectName: "levelFilter"
                    model: ["All privacy"].concat(levels)
                    Layout.preferredWidth: 120
                    onActivated: { detailOpen=false; select(filtered[0]) }
                }
                Btn {
                    text: "Clear"
                    onClicked: {
                        topic = ""; detailOpen = false
                        areaFilter.clear();
                        source.clear();
                        kindFilter.currentIndex = 0;
                        levelFilter.currentIndex = 0;
                        select(filtered[0]);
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
                            Layout.margins: 12
                            spacing: 2
                            enabled: !editing
                            Repeater {
                                // Import leftovers (mode 2) open from a link inside Suggestions.
                                // Static, so count changes never recreate the buttons.
                                model: [{name: "Suggestions", mode: 1}, {name: "Saved", mode: 0}, {name: "Overlaps", mode: 3}]
                                Button {
                                    id: tab
                                    required property var modelData
                                    readonly property int mode: modelData.mode
                                    readonly property int count: mode === 1 ? suggestionCount : mode === 3 ? overlapCount : 0
                                    readonly property bool selected: mode === reviewMode || (mode === 1 && reviewMode === 2)
                                    Layout.fillWidth: true
                                    // Equal thirds of the panel, minus its margins and spacing.
                                    Layout.preferredWidth: (memoryPanel.width - 28) / 3
                                    horizontalPadding: 5
                                    implicitHeight: 33
                                    objectName: "activity-" + modelData.name
                                    Accessible.name: modelData.name + (count ? ", " + count : "")
                                    contentItem: Row {
                                        spacing: 6
                                        Item { width: Math.max(0, (tab.availableWidth - label.implicitWidth - (badge.visible ? badge.width + 6 : 0)) / 2); height: 1 }
                                        Txt {
                                            id: label
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: tab.modelData.name
                                            font.pixelSize: 13
                                            font.weight: tab.selected ? Font.DemiBold : Font.Normal
                                            color: tab.selected ? accent : muted
                                        }
                                        Rectangle {
                                            id: badge
                                            objectName: "activityCount-" + tab.modelData.name
                                            visible: tab.count > 0
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: Math.max(18, number.implicitWidth + 10)
                                            height: 18
                                            radius: 9
                                            color: tab.selected ? accent : win.hoverFill
                                            Txt {
                                                id: number
                                                anchors.centerIn: parent
                                                text: tab.count
                                                font.pixelSize: 11
                                                font.weight: Font.DemiBold
                                                color: tab.selected ? win.accentInk : ink
                                            }
                                        }
                                    }
                                    background: Rectangle {
                                        radius: 6
                                        color: tab.selected ? win.selectedFill : tab.hovered ? win.hoverFill : "transparent"
                                        border.color: tab.visualFocus ? accent : "transparent"
                                    }
                                    onClicked: {
                                        const index = mode;
                                        if (index === 3) {
                                            filtersOpen = false;
                                            crossOnly = false;
                                            comparisonKey = "";
                                        }
                                        reviewMode = index;
                                        selectedKey = "";
                                        refresh("");
                                    }
                                }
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
                        CheckBox {
                            objectName: "crossOnly"
                            visible: comparing && (crossPairs.length > 0 || crossOnly)
                            enabled: !editing
                            Layout.leftMargin: 10
                            Layout.bottomMargin: 6
                            text: "Across providers (" + crossPairs.length + ")"
                            font.pixelSize: 13
                            palette.windowText: ink
                            palette.text: ink
                            checked: crossOnly
                            onToggled: crossOnly = checked
                        }
                        ListView {
                            id: comparisonList
                            clip: true
                            visible: comparing
                            enabled: !editing
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            model: comparing ? matches : []
                            currentIndex: pair ? matches.findIndex(p => p.key === pair.key) : -1
                            ScrollBar.vertical: ScrollBar {}
                            delegate: ItemDelegate {
                                id: candidate
                                required property var modelData
                                width: ListView.view.width
                                height: summary.implicitHeight + 26
                                horizontalPadding: 22
                                onClicked: comparisonKey = modelData.key
                                background: Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: 2
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    radius: 8
                                    color: candidate.ListView.isCurrentItem ? win.selectedFill : candidate.hovered ? win.hoverFill : "transparent"
                                }
                                contentItem: ColumnLayout {
                                    id: summary
                                    spacing: 5
                                    Hint {
                                        Layout.fillWidth: true
                                        color: candidate.modelData.kind === "conflict" ? win.warningInk : accent
                                        font.weight: Font.DemiBold
                                        text: comparisonLabel(candidate.modelData)
                                    }
                                    Txt {
                                        Layout.fillWidth: true
                                        text: candidate.modelData.left.title
                                        font.weight: Font.DemiBold
                                    }
                                    Txt {
                                        Layout.fillWidth: true
                                        text: candidate.modelData.right.title
                                    }
                                    Hint {
                                        Layout.fillWidth: true
                                        text: [candidate.modelData.left, candidate.modelData.right].map(n => caption(n.agent) + (n.pending ? " (pending)" : "")).join("  ·  ")
                                    }
                                }
                            }
                        }
                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            id: groupList
                            objectName: "groupList"
                            visible: inbox && !comparing
                            clip: true
                            model: groups
                            ScrollBar.vertical: ScrollBar {}
                            delegate: ItemDelegate {
                                id: task
                                required property var modelData
                                required property int index
                                readonly property bool first: !modelData.folderGroup && (index === 0 || groups[index - 1]?.project !== modelData.project || groups[index - 1]?.folderGroup)
                                width: ListView.view.width
                                height: content.implicitHeight + 24 + (first ? 37 : 0)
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
                                        visible: task.first
                                        text: task.modelData.project
                                        font.weight: Font.DemiBold
                                        color: accent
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
                                            text: caption(task.modelData.agent) + (task.modelData.imported ? " import" : "") + "  ·  " + task.modelData.items.length + (task.modelData.items.length === 1 ? " item" : " items") + "  ·  " + Qt.formatDateTime(new Date(task.modelData.date), "MMM d")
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
                        visible: page !== 0 && !fresh && (comparing ? !pair : inbox ? !session.items.length : !current.id)
                        spacing: 12
                        Txt {
                            Layout.alignment: Qt.AlignHCenter
                            font.pixelSize: 22
                            font.weight: Font.DemiBold
                            text: comparing ? (query.text ? "No matches" : "No overlapping notes") : inbox ? (query.text || filtersOpen ? "No matches" : savedView ? "No saved suggestions" : reviewMode === 2 ? "No leftover import entries" : "No suggestions") : page === 2 ? "Nothing archived" : query.text || areaFilter.text ? "No matches" : "Your memory library"
                        }
                        Hint {
                            Layout.alignment: Qt.AlignHCenter
                            text: comparing ? "Notes that repeat or contradict each other show up here, so you can keep one or both." : inbox ? (reviewMode === 2 ? "Imported headings and references appear here." : savedView ? "Saved suggestions appear here and in Library." : "Suggestions stay out of agent recall unless you save them.") : page === 2 ? "Archived memories stay here." : "Save a decision, a preference or a useful detail."
                        }
                        Btn {
                            visible: page === 0 || (inbox && !comparing && !learningOn && !query.text)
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
                        anchors.fill: parent
                        anchors.margins: win.width < 1100 ? 18 : 26
                        visible: comparing && !!pair && !editing
                        spacing: 14
                        RowLayout {
                            Layout.fillWidth: true
                            Txt {
                                Layout.fillWidth: true
                                font.pixelSize: 22
                                font.weight: Font.DemiBold
                                text: pair ? comparisonLabel(pair) : ""
                            }
                            Btn {
                                objectName: "compatible"
                                text: "Both valid"
                                onClicked: resolve(pair.key, "both")
                            }
                        }
                        Txt {
                            Layout.fillWidth: true
                            objectName: "comparisonReason"
                            text: comparisonPreview.reason
                            color: muted
                            wrapMode: Text.Wrap
                        }
                        Hint {
                            Layout.fillWidth: true
                            text: "Saved notes stay active. Pending suggestions stay out of agent recall."
                            wrapMode: Text.Wrap
                        }
                        Rule {}
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            spacing: 16
                            Repeater {
                                model: comparing && pair ? [pair.left, pair.right] : []
                                ColumnLayout {
                                    id: version
                                    required property var modelData
                                    required property int index
                                    property bool expanded: false
                                    readonly property string preview: comparisonPreview.excerpts[index] || ""
                                    // Equal thirds of the panel, minus its margins and spacing.
                                    Layout.preferredWidth: (memoryPanel.width - 28) / 3
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    spacing: 10
                                    Txt {
                                        Layout.fillWidth: true
                                        color: accent
                                        font.weight: Font.DemiBold
                                        text: caption(version.modelData.agent) + (version.modelData.pending ? "  ·  Pending" : "  ·  Saved")
                                    }
                                    Hint {
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        text: [version.modelData.project || version.modelData.area, caption(version.modelData.privacy), Qt.formatDateTime(new Date(version.modelData.date), "MMM d, yyyy")].join("  ·  ")
                                    }
                                    Txt {
                                        Layout.fillWidth: true
                                        font.weight: Font.DemiBold
                                        font.pixelSize: 17
                                        maximumLineCount: 3
                                        wrapMode: Text.Wrap
                                        text: version.modelData.title
                                    }
                                    ScrollView {
                                        id: passageScroll
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        clip: true
                                        contentWidth: availableWidth
                                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                                        TextArea {
                                            objectName: "versionText" + version.index
                                            readOnly: true
                                            selectByMouse: true
                                            padding: 0
                                            rightPadding: 11
                                            font.pixelSize: 15
                                            wrapMode: TextEdit.Wrap
                                            textFormat: TextEdit.PlainText
                                            color: ink
                                            background: null
                                            text: version.expanded ? version.modelData.body : version.preview
                                        }
                                    }
                                    Btn {
                                        objectName: "expandVersion" + version.index
                                        visible: version.preview !== version.modelData.body
                                        text: version.expanded ? "Show less" : "Read full note"
                                        quiet: true
                                        onClicked: {
                                            version.expanded = !version.expanded;
                                            passageScroll.contentItem.contentY = 0;
                                        }
                                    }
                                    Rule {}
                                    RowLayout {
                                        Btn {
                                            objectName: "editVersion" + version.index
                                            visible: version.modelData.pending
                                            text: "Edit"
                                            quiet: true
                                            onClicked: win.editVersion(version.modelData.id)
                                        }
                                        Btn {
                                            objectName: "removeVersion" + version.index
                                            text: version.modelData.pending ? "Dismiss suggestion" : "Archive note"
                                            danger: true
                                            onClicked: win.removeVersion(pair.key, version.modelData)
                                        }
                                    }
                                }
                            }
                        }
                    }
                    ColumnLayout {
                        visible: inbox && !comparing && !editing && session.items.length > 0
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
                                Layout.fillWidth: true
                                text: (session.folderGroup ? session.items.length + (session.items.length === 1 ? " note" : " notes") : session.project || "") + "  ·  " + caption(session.agent) + (session.imported ? " import" : " session") + (session.date ? "  ·  " + Qt.formatDateTime(new Date(session.date), "MMM d, yyyy") : "")
                            }
                            Btn {
                                visible: !!session.items[0]?.import_batch_id
                                text: session.folderGroup ? "Undo entire import" : "Undo batch"
                                quiet: true
                                onClicked: undoBatch(session.items[0].import_batch_id)
                            }
                        }
                        Txt {
                            text: reviewMode === 2 ? "Headings, keywords and references from an import that didn’t become notes. Dismiss any you don’t need." : savedView ? (session.items.some(m => m.canUndoSave) ? "Undo save moves just that note to Archive." : "These memories are in your library.") : "Agents can’t use suggestions unless you save them."
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: muted
                            font.pixelSize: 13
                        }
                        Rule {}
                        ListView {
                            id: reviewList
                            objectName: "reviewList"
                            clip: true
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            model: session.items
                            ScrollBar.vertical: ScrollBar {}
                            delegate: ColumnLayout {
                                id: suggestion
                                objectName: "suggestion-" + m.id
                                required property var modelData
                                property var m: modelData
                                width: ListView.view.width - 12
                                spacing: 9
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 9
                                    Txt {
                                        text: suggestion.m.title || ""
                                        font.pixelSize: 16
                                        font.weight: Font.DemiBold
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        visible: text !== session.title
                                    }
                                    Hint {
                                        color: accent
                                        text: (suggestion.m.autoSaved ? "Auto-saved  ·  " : suggestion.m.action && suggestion.m.action !== "add" ? caption(suggestion.m.action) + "  ·  " : "") + caption(suggestion.m.kind) + "  ·  " + caption(suggestion.m.sensitivity) + (suggestion.m.area ? "  ·  " + reach(suggestion.m.area) : "")
                                    }
                                }
                                Txt {
                                    visible: !!suggestion.m.target_id && details.visible
                                    text: "Current memory\n" + (suggestion.m.previous?.body || "")
                                    wrapMode: Text.Wrap
                                    color: muted
                                    Layout.fillWidth: true
                                }
                                Txt {
                                    visible: !!text
                                    text: [suggestion.m.reviewReason, ...(suggestion.m.flags || []).map(x => x === "instruction-like" ? "Contains instructions" : x.startsWith("similar:") ? "Similar to an existing memory" : x)].filter(Boolean).join("  ·  ")
                                    color: win.warningInk
                                    Layout.fillWidth: true
                                    wrapMode: Text.Wrap
                                }
                                Txt {
                                    objectName: "preview-" + suggestion.m.id
                                    visible: !details.visible && text !== suggestion.m.title && text !== session.title
                                    text: excerpt(suggestion.m).replace(/\s+/g, " ")
                                    maximumLineCount: 2
                                    wrapMode: Text.Wrap
                                    font.pixelSize: 15
                                    Layout.fillWidth: true
                                }
                                TextEdit {
                                    objectName: "full-" + suggestion.m.id
                                    visible: details.visible
                                    readOnly: true
                                    selectByMouse: true
                                    text: visible ? excerpt(suggestion.m) : ""
                                    color: ink
                                    textFormat: TextEdit.PlainText
                                    font.pixelSize: 15
                                    wrapMode: Text.Wrap
                                    Layout.fillWidth: true
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 4
                                    Layout.bottomMargin: 9
                                    Btn {
                                        quiet: true
                                        objectName: "details-" + suggestion.m.id
                                        text: details.visible ? "Show less" : "Show more"
                                        onClicked: details.visible = !details.visible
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
                                        visible: !savedView
                                        onClicked: decide(suggestion.m, "reject")
                                    }
                                    Btn {
                                        text: "Edit"
                                        quiet: true
                                        visible: !savedView && suggestion.m.action !== "forget"
                                        onClicked: decide(suggestion.m, "edit")
                                    }
                                    Btn {
                                        text: savedView ? "Open in library" : suggestion.m.action === "forget" ? "Archive" : suggestion.m.action === "update" ? "Apply edit" : suggestion.m.action === "supersede" ? "Replace" : "Save"
                                        primary: !savedView && reviewMode !== 2 && session.items.length === 1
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
                                Txt {
                                    id: details
                                    visible: false
                                    Layout.fillWidth: true
                                    Layout.bottomMargin: 12
                                    color: muted
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                    objectName: "details-text-" + suggestion.m.id
                                    // The banner above already says suggestions are invisible to agents.
                                    text: ["Used in  " + reach(suggestion.m.area),
                                           !savedView ? "" : suggestion.m.sensitivity === "private" ? "Private: agents see it only when they search for it in a personal folder." : suggestion.m.sensitivity === "sealed" ? "Hidden from agents." : "Agents can recall it there."].filter(x => x).join("\n")
                                }
                                Rule {}
                            }
                        }
                        RowLayout {
                            visible: !savedView && (session.items.length > 1 || filtered.length > 1)
                            Layout.fillWidth: true
                            Btn {
                                quiet: true
                                text: reviewMode === 2 ? "Dismiss all " + filtered.length + " sources" : "Save all " + filtered.length + " results"
                                visible: reviewMode === 2 || filtered.length > session.items.length
                                onClicked: many(filtered, reviewMode === 2, true)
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
                        Hint {
                            objectName: "detailTopic"
                            visible: page === 0 && !editing && !!current.topic
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: current.topic || ""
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
                                    if (h.kind === "conflict") lines.push("Another note may contradict this one.")
                                    if (h.kind === "duplicate") lines.push("Another note has matching text.")
                                    if (h.kind === "overlap") lines.push("Another note has similar wording.")
                                    return lines.join(" ")
                                }
                            }
                            Btn {
                                objectName: "compareMemory"
                                visible: !!currentHint?.pair
                                text: "Compare"
                                quiet: true
                                onClicked: openPage(1, currentHint.pair)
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
