import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

Item {
    id: view
    objectName: "settingsView"
    required property var host
    property int providerIndex: 0
    readonly property var selected: host.providers[providerIndex]
    readonly property string agent: selected.id
    readonly property bool runBased: !selected.percentages
    readonly property string provider: selected.name
    readonly property var stateData: host.learning[agent] || ({})
    readonly property real estimate: Number(stateData.estimate || 0)
    readonly property var limits: stateData.limits || ({})
    readonly property bool hasLimits: !!(limits.daily_enabled || limits.weekly_runs_enabled || limits.weekly_enabled || limits.reserve_enabled)
    readonly property int margin: width < 1080 ? 28 : 44
    readonly property real measure: Math.max(0, Math.min(740, scroll.width - margin * 2))
    readonly property int agentWidth: Math.min(100, Math.floor(measure * 0.44 / host.providers.length))
    property int tab: 5
    property var notify: brain.notifications()
    property var stats: ({})
    property bool noteChecks: brain.noteChecks()
    property var budget: brain.recallBudget()
    property int statsDays: 30
    function refreshStats() {
        if (visible && tab === 7) stats = brain.recallStats(statsDays)
    }
    function plural(n, one, many) { return n + " " + (n === 1 ? one : many) }
    property string expandedAgent: ""
    property url checkedFolder
    property var access: ({})
    property var exclusions: []
    function refreshAccess() {
        if (!visible || tab !== 4) return
        exclusions = brain.excludedProjects()
        access = checkedFolder.toString() ? brain.folderAccess(checkedFolder) : ({})
    }
    function share(root, enable) {
        if (brain.shareProject(root, enable)) refreshAccess()
    }
    FolderDialog {
        id: folderPicker
        title: "Check agent access"
        onAccepted: {
            view.checkedFolder = selectedFolder
        }
    }
    onVisibleChanged: {
        refreshAccess()
        refreshStats()
    }
    onCheckedFolderChanged: refreshAccess()
    onTabChanged: {
        expandedAgent = ""
        if (scroll.contentItem) scroll.contentItem.contentY = 0
        refreshAccess()
        refreshStats()
    }

    function timestamp(seconds) {
        return Qt.formatDateTime(new Date(seconds * 1000), "MMM d, h:mm ap");
    }
    function toggleLearning(index) {
        if (host.brainPaused || host.changing) return
        providerIndex = index
        const spec = host.providers[index]
        const mode = host.learning[spec.id]?.mode
        if (mode === "on" || mode === "paused") {
            host.updateLearning(mode === "on" ? "pause" : "resume", spec.id)
            return
        }
        host.confirm("Set up " + spec.name + " learning?",
            "Brain will add a login helper and " + spec.name + " hooks. Short excerpts from all folders will be saved locally and sent to " + spec.name + " using your allowance. " + spec.hint,
            "Set up learning", () => host.updateLearning("enable", spec.id))
    }

    component CopyText: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        color: view.host.muted
        font.pixelSize: 14
        lineHeight: 1.2
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }
    component Title: CopyText {
        font.pixelSize: 19
        font.weight: Font.DemiBold
        color: view.host.ink
    }
    component Name: CopyText {
        font.pixelSize: 15
        font.weight: Font.DemiBold
        color: view.host.ink
    }
    component Line: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: view.host.edge
    }
    component ActionButton: Button {
        id: button
        property bool primary: false
        property bool quiet: false
        property bool danger: false
        leftPadding: 14
        rightPadding: 14
        implicitHeight: 36
        opacity: enabled ? 1 : 0.5
        background: Rectangle {
            radius: 7
            border.width: button.visualFocus ? 2 : 1
            border.color: button.visualFocus ? view.host.ink : button.primary ? view.host.accent : button.quiet ? "transparent" : view.host.outline
            color: button.primary ? (button.down ? view.host.accentDown : button.hovered ? view.host.accentHover : view.host.accent) : button.down ? view.host.selectedFill : button.hovered ? view.host.hoverFill : button.quiet ? "transparent" : view.host.paper
        }
        contentItem: Label {
            font.pixelSize: 13
            font.weight: Font.DemiBold
            text: button.text
            textFormat: Text.PlainText
            color: button.primary ? view.host.accentInk : button.danger ? view.host.dangerInk : button.quiet ? view.host.accent : view.host.ink
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
    component SettingRow: RowLayout {
        id: row
        required property string name
        required property string description
        spacing: 24
        Layout.fillWidth: true
        Layout.topMargin: 18
        Layout.bottomMargin: 18
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 5
            Name {
                text: row.name
            }
            CopyText {
                text: row.description
                font.pixelSize: 13
            }
        }
    }
    component Section: ColumnLayout {
        Layout.fillWidth: true
        spacing: 0
    }
    component LimitRow: RowLayout {
        id: row
        required property string keyName
        required property string name
        required property string detail
        required property int maximum
        readonly property int scaleBy: keyName === "weekly" ? 4 : 1
        readonly property bool active: !!view.limits[keyName + "_enabled"]
        readonly property real amount: view.limits[keyName] || 1
        Layout.fillWidth: true
        Layout.topMargin: 13
        Layout.bottomMargin: 13
        spacing: 14
        ColumnLayout {
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            spacing: 3
            Name {
                text: row.name
            }
            CopyText {
                font.pixelSize: 13
                text: row.detail
            }
        }
        SpinBox {
            id: amountBox
            objectName: row.keyName + "Amount"
            Accessible.name: row.name + ((row.keyName === "daily" || row.keyName === "weekly_runs") ? " in runs" : " in percent")
            Layout.preferredWidth: 132
            implicitHeight: 34
            enabled: row.active && !view.host.changing
            visible: row.active
            opacity: enabled ? 1 : 0.5
            editable: true
            from: 1
            to: row.maximum * row.scaleBy
            value: row.amount * row.scaleBy
            palette.text: view.host.ink
            palette.highlight: view.host.accent
            validator: DoubleValidator {
                bottom: 1 / row.scaleBy
                top: row.maximum
                decimals: row.scaleBy === 4 ? 2 : 0
                notation: DoubleValidator.StandardNotation
                locale: amountBox.locale.name
            }
            textFromValue: (n, locale) => Number(n / row.scaleBy).toLocaleString(locale, 'f', n % row.scaleBy ? 2 : 0)
            valueFromText: (text, locale) => {
                let n = Number.fromLocaleString(locale, text);
                return isFinite(n) ? Math.round(n * row.scaleBy) : amountBox.value;
            }
            onValueModified: {
                brain.setLearningLimit(view.agent, row.keyName, value / row.scaleBy);
                value = Qt.binding(() => row.amount * row.scaleBy);
            }
            background: Rectangle {
                radius: 6
                color: view.host.paper
                border.color: amountBox.activeFocus ? view.host.accent : view.host.outline
            }
        }
        CopyText {
            visible: row.active
            Layout.fillWidth: false
            Layout.preferredWidth: 32
            text: (row.keyName === "daily" || row.keyName === "weekly_runs") ? "runs" : "%"
            font.pixelSize: 13
        }
        Toggle {
            objectName: row.keyName + "Limit"
            Accessible.name: row.name
            Accessible.description: row.detail
            enabled: !view.host.changing
            value: row.active
            onRequested: on => brain.setLearningLimit(view.agent, row.keyName, on ? row.amount : 0)
        }
    }
    component Toggle: Switch {
        id: toggle
        required property bool value
        signal requested(bool on)
        checked: value
        padding: 4
        opacity: enabled ? 1 : 0.5
        onClicked: {
            // A setup prompt can be cancelled and writes can fail. Follow persisted state.
            const next = checked
            checked = Qt.binding(() => toggle.value)
            requested(next)
        }
        indicator: Rectangle {
            implicitWidth: 40
            implicitHeight: 23
            x: (toggle.width - width) / 2
            y: (toggle.height - height) / 2
            radius: 12
            color: toggle.checked ? view.host.accent : "#73869e"
            border.width: toggle.visualFocus ? 2 : 0
            border.color: view.host.ink
            Rectangle {
                x: toggle.checked ? 20 : 3
                y: 3
                width: 17
                height: 17
                radius: 9
                color: view.host.paper
            }
        }
    }
    component ControlRow: RowLayout {
        id: row
        required property string feature
        required property string title
        required property string detail
        Layout.fillWidth: true
        Layout.topMargin: 17
        Layout.bottomMargin: 17
        spacing: 12
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 4
            Name { text: row.title }
            CopyText { text: row.detail; font.pixelSize: 13 }
        }
        Repeater {
            model: view.host.providers
            Item {
                id: cell
                required property var modelData
                required property int index
                readonly property var status: view.host.learning[modelData.id] || ({})
                readonly property bool learning: status.mode === "on"
                Layout.preferredWidth: view.agentWidth
                implicitHeight: control.implicitHeight
                Toggle {
                    id: control
                    anchors.centerIn: parent
                    objectName: row.feature + "-" + cell.modelData.id
                    Accessible.name: row.title + " for " + cell.modelData.name
                    Accessible.description: row.detail
                    enabled: !view.host.changing && !view.host.brainPaused &&
                             (row.feature !== "autoSave" || cell.learning)
                    value: row.feature === "recall" ? !!cell.status.recall :
                           row.feature === "learn" ? cell.learning : !!cell.status.automatic
                    onRequested: on => {
                        if (row.feature === "learn") view.toggleLearning(cell.index)
                        else if (row.feature === "recall") view.host.updateLearning(on ? "recall-on" : "recall-off", cell.modelData.id)
                        else view.host.updateLearning(on ? "auto-on" : "review", cell.modelData.id)
                    }
                }
            }
        }
    }
    component Choice: RadioButton {
        id: choice
        required property string agentId
        readonly property var status: view.host.learning[agentId] || ({})
        readonly property string saved: status.save_policy || (status.automatic ? "auto" : "review")
        required property string explanation
        required property string policy
        Layout.fillWidth: true
        enabled: !view.host.changing && !view.host.brainPaused
        opacity: enabled ? 1 : 0.6
        autoExclusive: false
        checked: saved === policy
        Accessible.description: explanation
        leftPadding: 4
        rightPadding: 12
        topPadding: 11
        bottomPadding: 11
        spacing: 12
        // Reflect the saved preference, including when a write fails.
        onClicked: {
            checked = Qt.binding(() => saved === policy)
            if (saved !== policy)
                view.host.updateLearning(policy, agentId)
        }
        indicator: Rectangle {
            x: choice.leftPadding
            y: choice.topPadding + 1
            width: 17
            height: 17
            radius: 9
            border.width: choice.checked ? 5 : 1
            border.color: choice.checked ? view.host.accent : view.host.muted
            color: view.host.paper
        }
        background: Rectangle {
            color: choice.down ? view.host.selectedFill : choice.hovered ? view.host.subtle : "transparent"
            border.color: choice.visualFocus ? view.host.accent : "transparent"
            radius: 8
        }
        contentItem: ColumnLayout {
            spacing: 3
            Name {
                Layout.leftMargin: choice.indicator.width + choice.spacing
                text: choice.text
                font.pixelSize: 14
            }
            CopyText {
                Layout.leftMargin: choice.indicator.width + choice.spacing
                text: choice.explanation
                font.pixelSize: 13
            }
        }
    }

    component BudgetRow: RowLayout {
        id: budgetRow
        required property string keyName
        required property string name
        required property string detail
        required property string unit
        readonly property var range: (view.budget.ranges || {})[keyName] || ({min: 1, max: 1, "default": 1})
        Layout.fillWidth: true
        Layout.topMargin: 13
        Layout.bottomMargin: 13
        spacing: 14
        ColumnLayout {
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            spacing: 3
            Name { text: budgetRow.name }
            CopyText {
                font.pixelSize: 13
                text: budgetRow.detail + " Default " + budgetRow.range["default"].toLocaleString() + "."
            }
        }
        SpinBox {
            id: budgetBox
            objectName: budgetRow.keyName + "Budget"
            Accessible.name: budgetRow.name + " in " + budgetRow.unit
            Layout.preferredWidth: 132
            implicitHeight: 34
            editable: true
            from: budgetRow.range.min
            to: budgetRow.range.max
            stepSize: budgetRow.unit === "bytes" ? 100 : 1
            value: view.budget[budgetRow.keyName] || budgetRow.range["default"]
            palette.text: view.host.ink
            palette.highlight: view.host.accent
            onValueModified: {
                brain.setRecallBudget(budgetRow.keyName, value)
                view.budget = brain.recallBudget()
                value = Qt.binding(() => view.budget[budgetRow.keyName] || budgetRow.range["default"])
            }
            background: Rectangle {
                radius: 6
                color: view.host.paper
                border.color: budgetBox.activeFocus ? view.host.accent : view.host.outline
            }
        }
        CopyText {
            Layout.fillWidth: false
            Layout.preferredWidth: 68
            text: budgetRow.unit
            font.pixelSize: 13
        }
    }
    component Disclosure: Button {
        id: link
        property bool expanded: false
        property string detail: ""
        // Wait for the expanded content to be laid out before scrolling it into view.
        onExpandedChanged: if (expanded) scroll.reveal = link
        Accessible.expanded: expanded
        Accessible.description: detail
        implicitHeight: 36
        leftPadding: 0
        rightPadding: 8
        background: Rectangle {
            radius: 6
            color: link.hovered ? view.host.hoverFill : "transparent"
            border.color: link.visualFocus ? view.host.accent : "transparent"
        }
        contentItem: RowLayout {
            spacing: 7
            Glyph {
                symbol: "arrow"
                ink: view.host.accent
                implicitWidth: 15
                implicitHeight: 15
                rotation: link.expanded ? 90 : 0
            }
            Label {
                text: link.text
                color: view.host.accent
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
            Label {
                visible: !!link.detail
                text: link.detail
                color: view.host.muted
                font.pixelSize: 14
            }
        }
    }

    Rectangle {
        id: rail
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: view.width < 1080 ? 222 : 248
        color: view.host.subtle
        Rectangle {
            anchors.right: parent.right
            height: parent.height
            width: 1
            color: view.host.edge
        }
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 16
            spacing: 4
            Title {
                text: "Settings"
                font.pixelSize: 23
                Layout.topMargin: 12
                Layout.leftMargin: 14
                Layout.bottomMargin: 16
            }
            Repeater {
                model: [[5, "Controls", "filter"], [0, "Learning", "home"], [3, "Agent setup", "agents"],
                        [2, "Search", "search"], [4, "Privacy", "privacy"],
                        [1, "Usage & limits", "usage"], [7, "Recall stats", "recall"], [6, "Archive", "archive"]]
                Button {
                    id: entry
                    required property var modelData
                    readonly property bool selected: view.tab === modelData[0]
                    objectName: "settingsNav" + modelData[0]
                    text: modelData[1]
                    Accessible.checkable: modelData[0] !== 6
                    Accessible.checked: selected
                    Layout.fillWidth: true
                    Layout.topMargin: modelData[0] === 6 ? 16 : 0
                    implicitHeight: 42
                    leftPadding: 14
                    background: Rectangle {
                        radius: 8
                        color: entry.selected ? view.host.selectedFill : entry.hovered ? view.host.hoverFill : "transparent"
                        border.color: entry.visualFocus ? view.host.accent : "transparent"
                    }
                    contentItem: RowLayout {
                        spacing: 12
                        Glyph {
                            symbol: entry.modelData[2]
                            ink: entry.selected ? view.host.accent : view.host.muted
                            implicitWidth: 19
                            implicitHeight: 19
                        }
                        Label {
                            Layout.fillWidth: true
                            text: entry.text
                            font.pixelSize: 15
                            font.weight: entry.selected ? Font.DemiBold : Font.Medium
                            color: entry.selected ? view.host.accent : view.host.ink
                        }
                        Glyph {
                            visible: entry.modelData[0] === 6
                            ink: view.host.muted
                            symbol: "arrow"
                            implicitWidth: 15
                            implicitHeight: 15
                        }
                    }
                    onClicked: {
                        if (modelData[0] === 6) view.host.navigate(2)
                        else view.tab = modelData[0]
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }
    }
    RowLayout {
        id: heading
        width: view.measure
        x: rail.width + (scroll.width - width) / 2
        y: 28
        Title {
            font.pixelSize: 23
            text: ["Background learning", "Usage & limits", "Search", "Agent setup", "Privacy", "Controls", "", "Recall stats"][view.tab]
        }
        RowLayout {
            visible: view.tab === 7 && !!view.stats.enabled
            spacing: 4
            Repeater {
                model: [7, 30, 90]
                ActionButton {
                    required property int modelData
                    objectName: "statsDays" + modelData
                    text: modelData + " days"
                    Accessible.checkable: true
                    Accessible.checked: view.statsDays === modelData
                    primary: view.statsDays === modelData
                    onClicked: {
                        view.statsDays = modelData
                        view.refreshStats()
                    }
                }
            }
        }
        RowLayout {
            visible: view.tab === 1
            spacing: 4
            Repeater {
                model: view.host.providers
                ActionButton {
                    required property var modelData
                    required property int index
                    objectName: "choose" + modelData.name
                    text: modelData.name
                    Accessible.checkable: true
                    Accessible.checked: view.agent === modelData.id
                    primary: view.agent === modelData.id
                    enabled: !view.host.changing
                    onClicked: {
                        view.providerIndex = index
                        scroll.contentItem.contentY = 0
                    }
                }
            }
        }
    }
    ScrollView {
        id: scroll
        anchors.top: heading.bottom
        anchors.topMargin: 14
        anchors.left: rail.right
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        contentWidth: availableWidth
        contentHeight: sections.implicitHeight + 28
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        property Item reveal
        onContentHeightChanged: {
            if (!reveal) return
            const link = reveal
            reveal = null
            Qt.callLater(function() {
                if (!link.visible || !link.expanded) return
                const top = link.mapToItem(sections, 0, 0).y
                const bottom = Math.min(scroll.contentHeight, top + scroll.availableHeight / 2)
                const flick = scroll.contentItem
                flick.contentY = Math.max(0, Math.min(top, Math.max(flick.contentY, bottom - scroll.availableHeight)))
            })
        }
        ColumnLayout {
            id: sections
            width: view.measure
            x: (scroll.width - width) / 2
            spacing: 0
            Section {
                objectName: "controlsPanel"
                visible: view.tab === 5
                SettingRow {
                    name: view.host.brainPaused ? "Brain is paused" : "Pause Brain"
                    description: view.host.brainPaused
                        ? "Automatic activity is off for all agents. Resume with your previous settings. Manual search still works."
                        : "Stop automatic recall and learning for all agents. You can still search and edit memories."
                    Layout.topMargin: 4
                    Toggle {
                        objectName: "pauseBrain"
                        Accessible.name: "Pause Brain"
                        value: view.host.brainPaused
                        onRequested: on => brain.setBrainPaused(on)
                    }
                }
                Line {}
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 24
                    Layout.bottomMargin: 4
                    spacing: 12
                    Title { text: view.host.brainPaused ? "Saved settings" : "Agent controls" }
                    Repeater {
                        model: view.host.providers
                        Name {
                            required property var modelData
                            Layout.fillWidth: false
                            Layout.preferredWidth: view.agentWidth
                            horizontalAlignment: Text.AlignHCenter
                            text: modelData.name
                        }
                    }
                }
                ControlRow {
                    feature: "recall"
                    title: "Recall"
                    detail: "Add relevant memories to the start of a session and to new prompts."
                }
                Line {}
                ControlRow {
                    feature: "learn"
                    title: "Learn"
                    detail: "After 10 idle minutes, send short chat excerpts back to the same provider to find new notes. This uses your allowance."
                }
                Line {}
                ControlRow {
                    feature: "autoSave"
                    title: "Auto-save"
                    detail: "Save eligible notes from learning. When off, new suggestions stay in Activity until you save them."
                }
                Line {}
                CopyText {
                    Layout.topMargin: 18
                    text: "Recall requires a connected agent. Auto-save requires learning."
                }
                RowLayout {
                    Layout.topMargin: 6
                    ActionButton {
                        text: "Agent setup"
                        quiet: true
                        onClicked: view.tab = 3
                    }
                    ActionButton {
                        text: "Choose what gets saved"
                        quiet: true
                        onClicked: view.tab = 0
                    }
                }
                Line { Layout.topMargin: 18 }
                Disclosure {
                    id: budgetToggle
                    objectName: "budgetToggle"
                    Layout.topMargin: 10
                    text: "Recall budget"
                    detail: "How much recall may add to an agent's context."
                    onClicked: expanded = !expanded
                }
                ColumnLayout {
                    visible: budgetToggle.expanded
                    Layout.fillWidth: true
                    spacing: 0
                    CopyText {
                        Layout.topMargin: 6
                        font.pixelSize: 13
                        text: "Recalled text is sent to the agent's provider and uses context on every turn. Session start carries only preferences, because there is no prompt yet to judge relevance by. About four bytes make a token."
                    }
                    BudgetRow {
                        keyName: "session_start_bytes"
                        name: "Session start"
                        detail: "Preferences added when a session begins, in every folder."
                        unit: "bytes"
                    }
                    Line {}
                    BudgetRow {
                        keyName: "prompt_bytes"
                        name: "Each prompt"
                        detail: "Memories that matched a new prompt."
                        unit: "bytes"
                    }
                    Line {}
                    BudgetRow {
                        keyName: "prompt_memories"
                        name: "Memories per prompt"
                        detail: "The most memories one prompt can add."
                        unit: "memories"
                    }
                    Line {}
                    BudgetRow {
                        keyName: "session_bytes"
                        name: "Whole session"
                        detail: "Everything recall adds until the conversation is compacted."
                        unit: "bytes"
                    }
                    RowLayout {
                        Layout.topMargin: 4
                        ActionButton {
                            objectName: "resetBudget"
                            text: "Restore defaults"
                            quiet: true
                            onClicked: {
                                brain.resetRecallBudget()
                                view.budget = brain.recallBudget()
                            }
                        }
                    }
                }
                Line { Layout.topMargin: 10 }
                SettingRow {
                    name: "Notify about new suggestions"
                    description: "Show a desktop notification when agents suggest new notes, one per batch, even while Brain is closed. Click it to open Activity."
                    Toggle {
                        objectName: "notifySuggestions"
                        Accessible.name: "Notify about new suggestions"
                        value: !!view.notify.enabled
                        onRequested: on => {
                            brain.setNotifications("enabled", on)
                            view.notify = brain.notifications()
                        }
                    }
                }
                Line {}
                SettingRow {
                    name: "Show suggestion text"
                    description: "Include a suggestion’s title in the notification. Private suggestions never show text."
                    Toggle {
                        objectName: "notifyPreviews"
                        Accessible.name: "Show suggestion text in notifications"
                        enabled: !!view.notify.enabled
                        value: !!view.notify.previews
                        onRequested: on => {
                            brain.setNotifications("previews", on)
                            view.notify = brain.notifications()
                        }
                    }
                }
            }
            Section {
                objectName: "learningPanel"
                visible: view.tab === 0
                CopyText {
                    text: view.host.brainPaused ? "Brain is paused for all agents. Resume in Controls to use these settings."
                          : "When learning is on, Brain finds useful notes in your chats, and project knowledge in threads that other agents start in T3 Code. After 10 idle minutes, it sends short excerpts from any folder back to the same provider. This uses your allowance even when Brain is closed."
                    Layout.bottomMargin: 22
                }
                Repeater {
                    model: view.host.providers
                    Section {
                        id: source
                        required property var modelData
                        required property int index
                        readonly property string key: modelData.id
                        readonly property var stateData: view.host.learning[key] || ({})
                        readonly property bool running: !!stateData.enabled
                        readonly property bool paused: stateData.mode === "paused" || (view.host.brainPaused && stateData.mode === "on")
                        readonly property bool waiting: running && !!stateData.notice
                        readonly property string policy: stateData.save_policy || (stateData.automatic ? "auto" : "review")
                        readonly property bool expanded: view.expandedAgent === key
                        Line {}
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: 18
                            spacing: 10
                            Title {
                                text: source.modelData.name
                                Layout.fillWidth: false
                            }
                            Rectangle {
                                implicitWidth: 8
                                implicitHeight: 8
                                radius: 4
                                color: source.paused || source.waiting ? view.host.warningInk : source.running ? view.host.healthy : "#7990aa"
                            }
                            CopyText {
                                objectName: "status-" + source.key
                                text: (source.paused ? "Paused" : source.waiting ? "Waiting" : source.running ? "On" : "Off") +
                                      (source.stateData.queued ? "   ·   " + source.stateData.queued + " queued" : "")
                            }
                            ActionButton {
                                objectName: "learningAction-" + source.key
                                visible: !view.host.brainPaused
                                enabled: !view.host.changing
                                text: source.running ? "Pause" : source.paused ? "Resume" : "Set up learning"
                                Accessible.name: text + " for " + source.modelData.name
                                onClicked: view.toggleLearning(source.index)
                            }
                        }
                        CopyText {
                            Layout.topMargin: 6
                            visible: source.paused || source.waiting || (source.running && !!source.stateData.due)
                            text: source.paused ? "New chats won’t be collected. Queued sessions wait until you resume."
                                  : source.waiting ? source.stateData.notice : source.stateData.due ? "Ready after " + view.timestamp(source.stateData.due) : ""
                            color: source.waiting ? view.host.warningInk : view.host.muted
                            font.pixelSize: 13
                        }
                        Disclosure {
                            objectName: "saving-" + source.key
                            text: "Auto-save"
                            detail: source.policy === "routine" ? "Most notes" : source.policy === "auto" ? "Preferences only" : "Off"
                            Accessible.name: source.modelData.name + " auto-save"
                            expanded: source.expanded
                            onClicked: {
                                view.providerIndex = source.index
                                view.expandedAgent = expanded ? "" : source.key
                            }
                        }
                        Section {
                            visible: source.expanded
                            Layout.leftMargin: 18
                            Choice {
                                objectName: "reviewAll-" + source.key
                                agentId: source.key
                                policy: "review"
                                text: "Off"
                                explanation: "Keep suggestions in Activity until you save them."
                            }
                            Choice {
                                objectName: "savePreferences-" + source.key
                                agentId: source.key
                                policy: "auto"
                                text: "Preferences only"
                                explanation: "Save preferences you state directly."
                            }
                            Choice {
                                objectName: "saveRoutine-" + source.key
                                agentId: source.key
                                policy: "routine"
                                text: "Most notes"
                                explanation: "Save anything the conversation supports, including changes to what Brain knew."
                            }
                            CopyText {
                                Layout.topMargin: 6
                                Layout.bottomMargin: 10
                                font.pixelSize: 13
                                text: "Sensitive notes, instruction-like notes and overlaps with saved notes stay in Suggestions. Undo automatic saves in Activity → Saved."
                            }
                        }
                        ActionButton {
                            visible: source.paused && !view.host.brainPaused
                            enabled: !view.host.changing
                            quiet: true
                            danger: true
                            text: "Remove login helper"
                            onClicked: view.host.confirm("Remove the " + source.modelData.name + " login helper?",
                                "Queued sessions stay on this device. The recall hooks will stay installed.",
                                "Remove helper", () => view.host.updateLearning("disable", source.key), true)
                        }
                        Layout.bottomMargin: 16
                    }
                }
                Line {}
                SettingRow {
                    name: "Check saved notes"
                    description: "Finds notes that contradict or repeat each other, or went out of date, and asks you in Activity. Sends related Normal notes from any agent in small batches to Claude, or to Codex when Claude learning is off. Each chat’s own agent also rereads the notes that chat was shown. Runs only while learning is on and follows its limits."
                    Toggle {
                        objectName: "noteChecks"
                        Accessible.name: "Check saved notes"
                        value: view.noteChecks
                        onRequested: on => {
                            brain.setNoteChecks(on)
                            view.noteChecks = brain.noteChecks()
                        }
                    }
                }
                Line {}
                SettingRow {
                    name: "Audit the whole library"
                    description: "Has an agent read every note and check it against your repositories, GitHub and this Mac. Paste the prompt into Claude Code or Codex with a strong model. Haiku and Luna are refused. Notes are sent to that agent’s provider, except private and sealed ones and those from excluded projects."
                    ColumnLayout {
                        spacing: 8
                        ActionButton {
                            objectName: "copyAuditPrompt"
                            Layout.alignment: Qt.AlignRight
                            text: "Copy prompt"
                            Accessible.description: "Reports first and waits for your approval"
                            onClicked: brain.copy("audit")
                        }
                        ActionButton {
                            objectName: "copyAutomaticAuditPrompt"
                            Layout.alignment: Qt.AlignRight
                            quiet: true
                            text: "Copy automatic prompt"
                            Accessible.description: "For a scheduled task"
                            onClicked: brain.copy("audit-auto")
                        }
                    }
                }
                CopyText {
                    Layout.bottomMargin: 18
                    font.pixelSize: 13
                    text: "The first prompt reports and waits for your approval. The automatic one is for a scheduled task: it fixes clear problems and leaves changes to your own notes for you to decide. Brain makes a backup before either one changes anything, and you can undo the whole audit."
                }
                Line {}
                CopyText {
                    Layout.topMargin: 20
                    visible: !view.host.brainPaused
                    text: "Pausing learning keeps your Recall setting unchanged."
                }
            }

            Section {
                objectName: "recallStatsPanel"
                visible: view.tab === 7
                readonly property var totals: view.stats.totals || ({})
                readonly property var prompts: totals.prompt || ({})
                readonly property var sessions: totals.session || ({})
                readonly property var lookups: totals.explicit || ({})
                readonly property var library: view.stats.library || ({})
                readonly property var tokens: view.stats.tokens || ({})
                readonly property real learned: Object.values(tokens.learning || {}).reduce((sum, p) => sum + p.tokens, 0)
                readonly property var timeline: view.stats.timeline || []
                readonly property int busiest: Math.max(1, ...timeline.map(d => d.prompts))
                readonly property bool empty: !(prompts.events || sessions.events || lookups.events || learned)
                id: statsPanel
                SettingRow {
                    name: "Keep recall statistics"
                    description: "Count which memories Brain gives each agent and when. Only memory IDs, agent names, sizes and dates are kept, never your prompts. Turning this off deletes the counts."
                    Layout.topMargin: 4
                    Toggle {
                        objectName: "keepRecallStats"
                        Accessible.name: "Keep recall statistics"
                        value: !!view.stats.enabled
                        onRequested: on => {
                            brain.setRecallStats(on)
                            view.refreshStats()
                        }
                    }
                }
                Line {}
                CopyText {
                    objectName: "statsEmpty"
                    visible: !!view.stats.enabled && statsPanel.empty
                    Layout.topMargin: 20
                    text: "No recall in the last " + view.statsDays + " days. Counts appear after agents start sessions or send prompts."
                }
                ColumnLayout {
                    visible: !!view.stats.enabled && !statsPanel.empty
                    Layout.fillWidth: true
                    spacing: 0
                    GridLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 20
                        columns: 2
                        columnSpacing: 42
                        rowSpacing: 12
                        Repeater {
                            model: [["Prompts checked", statsPanel.prompts.events],
                                    ["Prompts with a recall", statsPanel.prompts.with_hits],
                                    ["Memories added to prompts", statsPanel.prompts.hits],
                                    ["Sessions started", statsPanel.sessions.events],
                                    ["Memories added at session start", statsPanel.sessions.hits],
                                    ["Direct lookups", statsPanel.lookups.events],
                                    ["Tokens added to chats (estimate)", statsPanel.tokens.added?.total],
                                    ["Tokens used by learning", statsPanel.learned]]
                            RowLayout {
                                required property var modelData
                                Layout.preferredWidth: 1
                                Layout.fillWidth: true
                                CopyText { text: modelData[0] }
                                Name {
                                    Layout.fillWidth: false
                                    text: (modelData[1] || 0).toLocaleString()
                                }
                            }
                        }
                    }
                    CopyText {
                        objectName: "tokenNote"
                        Layout.topMargin: 14
                        font.pixelSize: 13
                        text: (statsPanel.tokens.since ? "Added tokens are counted since " + Qt.formatDate(new Date(statsPanel.tokens.since + "T12:00:00"), "MMM d") + ". " : "Added tokens are counted from now on. ") +
                              "Agents also reread them from cache on each later request in the same chat, which isn’t counted here."
                    }
                    CopyText {
                        Layout.topMargin: 22
                        font.pixelSize: 13
                        text: "Prompts per day. The filled part found at least one memory."
                    }
                    Row {
                        id: bars
                        objectName: "recallTimeline"
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        height: 56
                        spacing: statsPanel.timeline.length > 40 ? 1 : 2
                        Repeater {
                            model: statsPanel.timeline
                            Item {
                                required property var modelData
                                width: Math.max(2, (bars.width - bars.spacing * (statsPanel.timeline.length - 1)) / Math.max(1, statsPanel.timeline.length))
                                height: bars.height
                                Accessible.role: Accessible.StaticText
                                Accessible.name: modelData.day + ": " + modelData.prompts + " prompts, " + modelData.prompts_with_hits + " with a recall"
                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    width: parent.width
                                    height: Math.max(1, parent.height * modelData.prompts / statsPanel.busiest)
                                    radius: 1
                                    color: view.host.edge
                                }
                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    width: parent.width
                                    height: parent.height * modelData.prompts_with_hits / statsPanel.busiest
                                    radius: 1
                                    color: view.host.accent
                                }
                                MouseArea {
                                    id: barHover
                                    anchors.fill: parent
                                    hoverEnabled: true
                                }
                                ToolTip.visible: barHover.containsMouse
                                ToolTip.text: Qt.formatDate(new Date(modelData.day + "T12:00:00"), "MMM d") + "   ·   " + view.plural(modelData.prompts, "prompt", "prompts") + "   ·   " + modelData.prompts_with_hits + " with a recall"
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        CopyText {
                            font.pixelSize: 12
                            text: statsPanel.timeline.length ? Qt.formatDate(new Date(statsPanel.timeline[0].day + "T12:00:00"), "MMM d") : ""
                        }
                        CopyText {
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignRight
                            text: "Today"
                        }
                    }
                }
                Repeater {
                    model: [["top_prompt", "Recalled for prompts", "Memories that matched what you asked. These show recall finding relevant notes."],
                            ["top_session", "Added at session start", "Rules about how to work load once when a session starts."],
                            ["top_explicit", "Looked up directly", "Memories an agent or you fetched with search or get."]]
                    ColumnLayout {
                        id: ranking
                        required property var modelData
                        readonly property var rows: view.stats[modelData[0]] || []
                        objectName: modelData[0] + "List"
                        visible: !!view.stats.enabled && rows.length > 0
                        Layout.fillWidth: true
                        spacing: 0
                        Line {
                            Layout.topMargin: 22
                            Layout.bottomMargin: 18
                        }
                        Title { text: ranking.modelData[1] }
                        CopyText {
                            Layout.topMargin: 6
                            Layout.bottomMargin: 4
                            font.pixelSize: 13
                            text: ranking.modelData[2] + (view.stats.since ? " Counted since " + Qt.formatDate(new Date(view.stats.since + "T12:00:00"), "MMM d") + "." : "")
                        }
                        Repeater {
                            model: ranking.rows
                            RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                Layout.topMargin: 10
                                spacing: 16
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    spacing: 2
                                    Name {
                                        text: modelData.sensitivity === "sealed" ? "Sealed memory" : modelData.title
                                        elide: Text.ElideRight
                                        wrapMode: Text.NoWrap
                                    }
                                    CopyText {
                                        font.pixelSize: 12
                                        text: modelData.area + (modelData.sensitivity !== "normal" ? "   ·   " + modelData.sensitivity : "")
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: false
                                    spacing: 2
                                    Name {
                                        Layout.alignment: Qt.AlignRight
                                        horizontalAlignment: Text.AlignRight
                                        text: view.plural(modelData.count, "time", "times")
                                    }
                                    CopyText {
                                        Layout.alignment: Qt.AlignRight
                                        horizontalAlignment: Text.AlignRight
                                        font.pixelSize: 12
                                        text: "Last " + Qt.formatDateTime(new Date(modelData.last), "MMM d, h:mm ap")
                                    }
                                }
                            }
                        }
                    }
                }
                ColumnLayout {
                    visible: !!view.stats.enabled
                    Layout.fillWidth: true
                    spacing: 0
                    Line {
                        Layout.topMargin: 22
                        Layout.bottomMargin: 18
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Title { text: "Never recalled" }
                        Name {
                            Layout.fillWidth: false
                            objectName: "neverRecalledCount"
                            text: (view.stats.never?.count || 0) + " of " + (statsPanel.library.automatic || 0)
                            color: view.host.accent
                        }
                    }
                    CopyText {
                        Layout.topMargin: 6
                        font.pixelSize: 13
                        text: "Memories automatic recall can reach that no session or prompt has used yet" + (view.stats.dormant ? ", plus " + view.plural(view.stats.dormant, "memory", "memories") + " not used in the last " + view.statsDays + " days" : "") + ". Consider archiving them, merging them or rewording their titles."
                    }
                    Repeater {
                        model: view.stats.never?.items || []
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.topMargin: 8
                            spacing: 16
                            CopyText {
                                color: view.host.ink
                                text: modelData.title
                                elide: Text.ElideRight
                                wrapMode: Text.NoWrap
                            }
                            CopyText {
                                Layout.fillWidth: false
                                font.pixelSize: 12
                                text: modelData.area
                            }
                        }
                    }
                    CopyText {
                        objectName: "libraryReach"
                        Layout.topMargin: 18
                        font.pixelSize: 13
                        readonly property string excluded: [statsPanel.library.private ? statsPanel.library.private + " Private" : "",
                                                            statsPanel.library.sealed ? statsPanel.library.sealed + " Sealed" : "",
                                                            statsPanel.library.with_files ? statsPanel.library.with_files + " with files" : ""].filter(Boolean).join("   ·   ")
                        text: "Of " + view.plural(statsPanel.library.active || 0, "active memory", "active memories") + ", " + (statsPanel.library.automatic || 0) + " can be recalled automatically." +
                              (excluded ? " Kept out: " + excluded + "." : "")
                    }
                    RowLayout {
                        Layout.topMargin: 22
                        ActionButton {
                            objectName: "resetRecallStats"
                            text: "Reset statistics"
                            quiet: true
                            onClicked: {
                                brain.resetRecallStats()
                                view.refreshStats()
                            }
                        }
                    }
                }
            }
            Section {
                objectName: "usagePanel"
                visible: view.tab === 1
                RowLayout {
                    Layout.fillWidth: true
                    Title {
                        text: view.runBased ? "Last 7 days" : "Weekly allowance used by Brain"
                    }
                    Name {
                        Layout.fillWidth: false
                        text: view.runBased ? (view.stateData.tokens || 0).toLocaleString() + " tokens" : view.estimate.toFixed(2) + "% estimated"
                        color: view.host.accent
                    }
                }
                CopyText {
                    Layout.topMargin: 8
                    text: view.runBased ? "Reported input and output include cached tokens. " + view.provider + "’s account allowance percentage is unavailable." : (view.stateData.partial ? "Some runs lack usage data. " : "") + "Estimates use account-wide changes and may differ from actual usage." + (view.stateData.reset && !view.stateData.partial ? " Resets " + view.timestamp(view.stateData.reset) + "." : "")
                }
                Line {
                    Layout.topMargin: 20
                    Layout.bottomMargin: 18
                }
                Title {
                    text: "Optional limits"
                }
                CopyText {
                    Layout.topMargin: 6
                    Layout.bottomMargin: 4
                    text: view.hasLimits ? "Learning and import previews pause at these limits." : "No limits set in Brain. Your " + view.provider + " plan still applies."
                }
                LimitRow {
                    keyName: "daily"
                    maximum: 1440
                    name: "Daily runs"
                    detail: "Limit provider calls in any 24-hour period."
                }
                Line {}
                LimitRow {
                    visible: view.runBased
                    keyName: "weekly_runs"
                    maximum: 10080
                    name: "Weekly runs"
                    detail: "Limit " + view.provider + " calls in any seven-day period."
                }
                LimitRow {
                    visible: !view.runBased
                    keyName: "weekly"
                    maximum: 100
                    name: "Weekly budget"
                    detail: "Limit Brain’s estimated share of your weekly allowance."
                }
                Line { visible: !view.runBased }
                LimitRow {
                    visible: !view.runBased
                    keyName: "reserve"
                    maximum: 99
                    name: "Keep in reserve"
                    detail: "Pause when your remaining weekly allowance drops to this level."
                }
                CopyText {
                    objectName: "percentageHelp"
                    visible: !view.runBased && (!!view.limits.weekly_enabled || !!view.limits.reserve_enabled)
                    font.pixelSize: 13
                    text: "Percentage limits require weekly usage data. A run can exceed your budget before " + view.provider + " reports it."
                }
                Line {
                    Layout.topMargin: 22
                    Layout.bottomMargin: 20
                }
                RowLayout {
                    Layout.fillWidth: true
                    Title {
                        text: "Learning activity"
                    }
                    CopyText {
                        Layout.fillWidth: false
                        font.pixelSize: 13
                        text: (view.stateData.today || 0) + (view.limits.daily_enabled ? " of " + view.limits.daily : "") + " runs in the last 24 hours"
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 14
                    columns: 2
                    columnSpacing: 42
                    rowSpacing: 12
                    Repeater {
                        model: [["Provider runs", view.stateData.runs], ["Suggestions", view.stateData.pending], ["Saved automatically", view.stateData.saved], ["Duplicates skipped", view.stateData.duplicates]]
                        RowLayout {
                            required property var modelData
                            Layout.preferredWidth: 1
                            Layout.fillWidth: true
                            CopyText {
                                text: modelData[0]
                            }
                            Name {
                                Layout.fillWidth: false
                                text: modelData[1] || 0
                            }
                        }
                    }
                }
                Line {
                    Layout.topMargin: 22
                    Layout.bottomMargin: 20
                }
                Disclosure {
                    id: historyToggle
                    objectName: "historyToggle"
                    text: "Recent runs"
                    onClicked: expanded = !expanded
                    Layout.bottomMargin: 8
                }
                CopyText {
                    readonly property var counts: view.stateData.capture || ({})
                    visible: historyToggle.expanded && !!(counts.prompts || counts.filtered || counts.unmatched || counts.waiting || counts.missing_id || counts.internal)
                    text: "Since tracking began   ·   " + (counts.prompts || 0) + " prompts   ·   " + (counts.paired || 0) + " paired with replies\n" +
                          [counts.waiting ? counts.waiting + " awaiting replies" : "",
                           counts.older_than_hour ? counts.older_than_hour + " waiting over an hour" : "",
                           counts.missing_id ? counts.missing_id + " events missing an ID" : "",
                           counts.internal ? counts.internal + " older automated prompts excluded" : "",
                           counts.expired ? counts.expired + " expired" : "", counts.unmatched ? counts.unmatched + " unmatched replies" : "",
                           counts.filtered ? counts.filtered + " filtered events" : "", counts.brief ? counts.brief + " brief exchanges" : "",
                           counts.repeated ? counts.repeated + " skipped before extraction" : ""].filter(Boolean).join("   ·   ")
                }
                CopyText {
                    visible: historyToggle.expanded && !view.stateData.history?.length
                    text: "Completed runs and any problems will appear here."
                }
                Repeater {
                    model: historyToggle.expanded ? view.stateData.history || [] : []
                    RowLayout {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        Layout.topMargin: 12
                        spacing: 20
                        CopyText {
                            Layout.fillWidth: false
                            Layout.preferredWidth: 152
                            font.pixelSize: 13
                            text: view.timestamp(modelData.time)
                        }
                        CopyText {
                            font.weight: Font.DemiBold
                            color: view.host.ink
                            text: modelData.state
                        }
                        CopyText {
                            font.pixelSize: 13
                            Layout.fillWidth: false
                            objectName: "runUsage" + index
                            horizontalAlignment: Text.AlignRight
                            text: (modelData["import"] ? "Import preview" : modelData.saved + " saved   ·   " + modelData.pending + " suggested" + (modelData.skipped ? "   ·   " + modelData.skipped + " skipped" : "")) + (modelData.input_tokens !== undefined && modelData.output_tokens !== undefined ? "\n" + modelData.input_tokens + " tokens in   ·   " + modelData.output_tokens + " out" : "")
                        }
                    }
                }
            }
            Section {
                objectName: "searchPanel"
                visible: view.tab === 2
                CopyText {
                    text: view.host.activeModel === "keyword" ? "Keyword search is on. Download a model to also find related ideas in English and Spanish."
                          : "Search uses keywords and related ideas. Brain keeps your search up to date on this device."
                    Layout.bottomMargin: 22
                }
                Line {}
                Repeater {
                    model: [["gemma", "EmbeddingGemma 2", "310 MB", "Recommended"], ["granite", "Granite 97M", "115 MB", "Smaller download"]]
                    SettingRow {
                        id: modelRow
                        required property var modelData
                        readonly property bool installed: {
                            view.host.modelRevision;
                            return brain.downloaded(modelData[0]);
                        }
                        readonly property bool active: view.host.activeModel === modelData[0]
                        name: modelData[1]
                        description: modelData[2] + "   ·   " + modelData[3] + (active ? "   ·   In use" : installed ? "   ·   Downloaded" : "")
                        ActionButton {
                            text: "Delete"
                            danger: true
                            quiet: true
                            visible: modelRow.installed
                            enabled: !view.host.busy
                            onClicked: view.host.confirm("Delete " + modelRow.modelData[1] + " from this device?", (modelRow.active ? "Search will switch to keywords. " : "") + "Your memories will stay in the library.", "Delete model", () => brain.model(modelRow.modelData[0], "delete"), true)
                        }
                        ActionButton {
                            enabled: !view.host.busy
                            visible: !modelRow.active || view.host.retrySearch
                            text: modelRow.active ? "Retry search update" : modelRow.installed ? "Use model" : "Download & use"
                            onClicked: brain.model(modelRow.modelData[0], "start")
                        }
                    }
                }
                Line {
                    visible: view.host.busy
                }
                RowLayout {
                    visible: view.host.busy
                    Layout.fillWidth: true
                    Layout.topMargin: 12
                    CopyText {
                        text: view.host.progress
                    }
                    ActionButton {
                        text: "Pause"
                        onClicked: brain.stop()
                    }
                }
                Line {}
                CopyText {
                    Layout.topMargin: 18
                    text: "Models download from Hugging Face only when you choose one. Your searches stay on this device."
                }
            }
            Section {
                objectName: "agentsPanel"
                visible: view.tab === 3
                CopyText {
                    Layout.bottomMargin: 22
                    text: "Paste a prompt into Codex or Claude Code. Review the changes before connecting."
                }
                Line {}
                Repeater {
                    model: [["install", "Connect an agent", "Let the agent recall relevant memories as you work.", "Copy setup prompt"], ["import", "Import memories", "Preview the agent’s existing notes before adding suggestions to Activity.", "Copy import prompt"], ["save", "Save from one chat", "Suggest facts and decisions from the current conversation.", "Copy chat prompt"]]
                    SettingRow {
                        id: promptRow
                        required property var modelData
                        name: modelData[1]
                        description: modelData[2]
                        ActionButton {
                            text: promptRow.modelData[3]
                            primary: promptRow.modelData[0] === "install"
                            objectName: "prompt-" + promptRow.modelData[0]
                            Accessible.name: "Copy prompt for " + promptRow.name
                            onClicked: brain.copy(promptRow.modelData[0])
                        }
                    }
                }
                Line {}
                Disclosure {
                    id: hookHelp
                    objectName: "hookHelp"
                    Layout.topMargin: 14
                    text: "Finish setup in Codex"
                    onClicked: expanded = !expanded
                }
                CopyText {
                    objectName: "hookInstructions"
                    visible: hookHelp.expanded
                    Layout.topMargin: 8
                    text: "After setup, open /hooks in Codex. Trust Brain’s SessionStart and UserPromptSubmit hooks for recall. Background learning also needs the Stop hook. Start a new Codex session after changing trust."
                }
            }
            Section {
                objectName: "privacyPanel"
                visible: view.tab === 4
                CopyText {
                    objectName: "recallAvailability"
                    text: {
                        const agents = view.host.providers.filter(p => view.host.learning[p.id]?.recall).map(p => p.name)
                        if (view.host.brainPaused) return "Brain is paused. Folder access shows what would be eligible after you resume."
                        if (!agents.length) return "Automatic recall is off for all agents. Folder access shows what would be eligible if you enable it in Controls."
                        return "Automatic recall is on for " + agents.join(" and ") + ". Only relevant Normal memories in allowed areas can be included."
                    }
                    Layout.bottomMargin: 20
                }
                Line {}
                SettingRow {
                    name: view.access.folder ? view.access.eligible + " of " + view.access.total + " memories eligible here" : "Project access"
                    description: view.access.folder || "See what agents can recall or turn off project memories for a repository."
                    ActionButton {
                        objectName: "chooseFolder"
                        text: view.access.folder ? "Change folder…" : "Choose folder…"
                        onClicked: folderPicker.open()
                    }
                }
                CopyText {
                    objectName: "accessCounts"
                    visible: !!view.access.folder
                    Layout.bottomMargin: 12
                    text: visible ? [view.access.protectedCount + " private or sealed",
                        view.access.privateImports ? view.access.privateImports + (view.access.privateImports === 1 ? " private import for this project" : " private imports for this project") : "",
                        (view.access.total - view.access.eligible - view.access.protectedCount - view.access.expired) + " outside this folder’s access",
                        view.access.expired ? view.access.expired + " outside their dates" : "",
                        view.access.explicitRule ? "Folder rules apply" : ""].filter(Boolean).join("   ·   ") : ""
                }
                SettingRow {
                    visible: !!view.access.canShare
                    name: (view.access.project || "") + " project memories are " + (view.access.shared ? "on" : "off")
                    description: "Includes linked worktrees. Repositories with the same name share memories."
                    ActionButton {
                        objectName: "toggleProject"
                        text: view.access.shared ? "Turn off" : "Turn on"
                        Accessible.name: text + " project memories for " + (view.access.project || "")
                        onClicked: view.share(view.access.root, !view.access.shared)
                    }
                }
                Repeater {
                    model: view.exclusions.filter(path => path !== view.access.root || !view.access.canShare)
                    SettingRow {
                        id: exclusion
                        required property string modelData
                        name: "Project memories off"
                        description: modelData
                        ActionButton {
                            objectName: "restoreProject"
                            text: "Remove exception"
                            Accessible.name: text + " for " + exclusion.modelData
                            onClicked: view.share(exclusion.modelData, true)
                        }
                    }
                }
                Line {}
                SettingRow {
                    name: "Hide sealed folder names"
                    description: "Use generic labels for sealed collections on the memory map. Open a collection to see its files."
                    Toggle {
                        objectName: "hideSealedFolders"
                        Accessible.name: "Hide sealed folder names"
                        value: view.host.hideSealedFolders
                        onRequested: on => {
                            if (brain.saveHideSealedFolders(on)) view.host.hideSealedFolders = on
                        }
                    }
                }
                Line {}
                Name {
                    Layout.topMargin: 18
                    text: view.host.lastDelivery ? "Last sent to " + view.host.lastDelivery.agent + "   ·   " + Qt.formatTime(view.host.lastDelivery.time, "h:mm ap") : "Last sent to an agent"
                }
                CopyText {
                    objectName: "deliveryPreview"
                    Layout.topMargin: 6
                    Layout.bottomMargin: 20
                    text: {
                        const event = view.host.lastDelivery
                        if (!event) return "When Brain sends a memory to an agent, you’ll see it here while the window is open."
                        return event.ids.map(id => view.host.library.find(m => m.id === id && m.sensitivity === "normal")?.title || id).join("\n")
                    }
                }
                Line {}
                Title {
                    Layout.topMargin: 22
                    text: "What agents can see"
                }
                CopyText {
                    Layout.topMargin: 8
                    Layout.bottomMargin: 18
                    text: "Memories stay on this device. Agents send recalled text to their provider. Learning sends excerpts from all folders to the provider that handled the conversation."
                }
                Repeater {
                    model: [["Normal", "Agents can recall these memories automatically in allowed folders."], ["Private", "Agents must request these explicitly from a folder with private access."], ["Sealed", "Hidden from agent search and automatic recall. You can still view and export them."]]
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.bottomMargin: 13
                        spacing: 18
                        Name {
                            Layout.preferredWidth: 112
                            Layout.fillWidth: false
                            Layout.alignment: Qt.AlignTop
                            text: modelData[0]
                        }
                        CopyText {
                            text: modelData[1]
                        }
                    }
                }
                Line {
                    Layout.topMargin: 10
                }
                Disclosure {
                    id: rulesToggle
                    objectName: "rulesToggle"
                    Layout.topMargin: 22
                    text: "Folder rules"
                    onClicked: expanded = !expanded
                }
                CopyText {
                    visible: rulesToggle.expanded
                    Layout.topMargin: 7
                    Layout.bottomMargin: 15
                    text: "These rules control recall. They don’t restrict direct access to the database from your account."
                }
                Repeater {
                    model: rulesToggle.expanded && view.tab === 4 && view.visible ? brain.folderRules() : []
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.bottomMargin: 12
                        spacing: 16
                        Name {
                            Layout.preferredWidth: 250
                            Layout.fillWidth: false
                            Layout.alignment: Qt.AlignTop
                            text: modelData.folder
                            font.pixelSize: 14
                        }
                        CopyText {
                            text: modelData.access
                        }
                    }
                }
                CopyText {
                    visible: rulesToggle.expanded
                    text: "Use the brain scope command to manage folder rules."
                    font.pixelSize: 13
                }
            }
        }
    }
}
