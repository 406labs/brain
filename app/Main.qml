import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Window

ApplicationWindow {
    id: win
    width: 1150
    height: 742
    minimumWidth: 990
    minimumHeight: 650
    visible: true
    title: "Brain"
    color: paper
    readonly property color paper: "#fdfdfb"
    readonly property color ink: "#1d302c"
    readonly property color muted: "#657671"
    readonly property color accent: "#176555"
    readonly property color edge: "#dce4de"
    property int page: 0
    property bool inbox: page === 1
    property var dataRows: []
    property var current: ({})
    property int pending: 0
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
    property var action: null
    property string question: ""
    readonly property var kinds: ["fact", "preference", "decision", "procedure", "person", "event", "reference"]
    readonly property var levels: ["normal", "private", "sealed"]
    readonly property var filtered: dataRows.filter(function (m) {
        if (areaFilter.text && !(m.area || "").toLowerCase().startsWith(areaFilter.text.toLowerCase()))
            return false;
        if (kindFilter.currentIndex > 0 && m.kind !== kindFilter.currentText)
            return false;
        if (levelFilter.currentIndex > 0 && m.sensitivity !== levelFilter.currentText)
            return false;
        if (inbox && source.text && ![m.source_agent, m.import_batch_id].includes(source.text))
            return false;
        return (!inbox && page === 0) || !query.text || (m.title + " " + m.body).toLowerCase().includes(query.text.toLowerCase());
    })
    function select(m) {
        current = m || {};
        fresh = false;
        editing = false;
        headline.text = current.title || "";
        body.text = current.body || "";
        area.text = current.area || "general";
        kind.currentIndex = Math.max(0, kinds.indexOf(current.kind));
        level.currentIndex = Math.max(0, levels.indexOf(current.sensitivity));
        if (current.import_batch_id)
            lastBatch = current.import_batch_id;
    }
    function refresh(prefer) {
        pending = brain.pending();
        dataRows = brain.browse(inbox, page === 2 ? status.currentText : "active", query.text.trim());
        select(filtered.find(m => m.id === prefer) || filtered[0]);
    }
    function guard(fn) {
        if (editing)
            confirm("Discard your unsaved edits?", fn);
        else
            fn();
    }
    function confirm(message, fn) {
        question = message;
        action = fn;
        dialog.open();
    }
    function navigate(index) {
        guard(function () {
            page = index;
            query.clear();
            areaFilter.clear();
            source.clear();
            kindFilter.currentIndex = 0;
            levelFilter.currentIndex = 0;
            refresh("");
        });
    }
    function perform(op) {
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
                areaFilter.clear();
                kindFilter.currentIndex = 0;
                levelFilter.currentIndex = 0;
            }
            refresh(id);
        }
    }
    function note() {
        guard(function () {
            page = 0;
            select({});
            fresh = true;
            editing = true;
            headline.forceActiveFocus();
        });
    }
    Component.onCompleted: refresh("")
    Shortcut {
        sequences: [StandardKey.New]
        onActivated: note()
    }
    Shortcut {
        sequences: [StandardKey.Find]
        onActivated: if (!editing && page !== 3)
            query.forceActiveFocus()
    }
    Shortcut {
        sequences: [StandardKey.Save]
        onActivated: if (editing)
            perform(inbox ? "accept" : "save")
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
        function onNotice(message) {
            toastText.text = message;
            toast.open();
        }
        function onActivity(text, running) {
            busy = running;
            progress = text;
        }
        function onModelChanged() {
            modelRevision++;
        }
        function onRanked(rows) {
            if (!editing && page === 0) {
                dataRows = rows;
                select(filtered.find(m => m.id === current.id) || filtered[0]);
            }
        }
    }
    Timer {
        interval: 2500
        running: true
        repeat: true
        onTriggered: {
            let value = brain.pending();
            if (value !== pending && inbox && !editing)
                refresh(current.id);
            pending = value;
        }
    }
    Timer {
        id: delay
        interval: 170
        onTriggered: if (!editing)
            refresh("")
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
        property bool primary: false
        property bool danger: false
        implicitHeight: 34
        leftPadding: 14
        rightPadding: 14
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            radius: 7
            color: b.primary ? (b.hovered ? "#104f41" : accent) : (b.hovered ? "#e8efeb" : "#ffffff")
            border.color: b.activeFocus ? accent : b.primary ? accent : edge
        }
        contentItem: Txt {
            font.pixelSize: 13
            text: b.text
            font.weight: Font.DemiBold
            color: b.primary ? "white" : b.danger ? "#a23c2d" : ink
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
    component Field: TextField {
        id: f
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
            color: "white"
        }
    }
    component Pick: ComboBox {
        id: p
        implicitHeight: 34
        font.pixelSize: 13
        palette.text: ink
        palette.buttonText: ink
        palette.base: "white"
        palette.window: "white"
        palette.highlight: accent
        background: Rectangle {
            radius: 7
            border.color: p.activeFocus ? accent : edge
            color: "white"
        }
    }
    Dialog {
        id: dialog
        modal: true
        anchors.centerIn: parent
        width: 400
        title: "Brain"
        standardButtons: Dialog.Ok | Dialog.Cancel
        contentItem: Txt {
            text: question
            wrapMode: Text.WordWrap
            elide: Text.ElideNone
        }
        onAccepted: if (action)
            action()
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
            color: "white"
            width: Math.min(implicitWidth, 680)
            wrapMode: Text.Wrap
        }
        Timer {
            interval: 4200
            running: toast.visible
            onTriggered: toast.close()
        }
    }
    RowLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            color: "#edf2ee"
            Layout.preferredWidth: 188
            Layout.fillHeight: true
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 5
                RowLayout {
                    Layout.topMargin: 10
                    Layout.bottomMargin: 24
                    spacing: 10
                    Rectangle {
                        width: 32
                        height: 32
                        color: accent
                        radius: 10
                        Repeater {
                            model: 3
                            Rectangle {
                                required property int index
                                width: 10
                                height: 19
                                radius: 5
                                color: "transparent"
                                border.color: "#d1f0de"
                                border.width: 1.6
                                x: 6 + index * 5
                                y: 6
                                rotation: 23
                            }
                        }
                    }
                    Txt {
                        text: "Brain"
                        font.pixelSize: 23
                        font.weight: Font.DemiBold
                        font.letterSpacing: -0.7
                    }
                }
                Btn {
                    text: "+   New memory"
                    primary: true
                    Layout.fillWidth: true
                    onClicked: note()
                }
                Item {
                    implicitHeight: 18
                }
                Repeater {
                    model: ["Library", "Inbox", "Archive", "Settings"]
                    Button {
                        id: nav
                        required property int index
                        required property string modelData
                        Layout.fillWidth: true
                        implicitHeight: 39
                        background: Rectangle {
                            radius: 7
                            color: page === nav.index ? "#d4e5db" : nav.hovered ? "#e0eae3" : "transparent"
                        }
                        contentItem: RowLayout {
                            Txt {
                                Layout.leftMargin: 7
                                text: ["▤", "▱", "◷", "⚙"][nav.index]
                                font.pixelSize: 19
                                color: accent
                                Layout.preferredWidth: 22
                            }
                            Txt {
                                text: nav.modelData
                                Layout.fillWidth: true
                                font.weight: nav.index === page ? Font.DemiBold : Font.Normal
                            }
                            Hint {
                                visible: nav.index === 1
                                text: pending
                                Layout.rightMargin: 8
                            }
                        }
                        onClicked: navigate(index)
                    }
                }
                Item {
                    Layout.fillHeight: true
                }
                Hint {
                    visible: busy
                    text: progress
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
                Rule {}
                RowLayout {
                    Layout.topMargin: 9
                    spacing: 7
                    Rectangle {
                        width: 7
                        height: 7
                        radius: 4
                        color: accent
                    }
                    Hint {
                        text: activeModel === "keyword" ? "Keyword search" : activeModel === "gemma" ? "EmbeddingGemma" : "Granite"
                        color: accent
                    }
                }
                Hint {
                    text: "Stored on this device"
                }
            }
        }
        ColumnLayout {
            visible: page !== 3
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            RowLayout {
                Layout.margins: 20
                spacing: 10
                Txt {
                    text: ["Library", "Inbox", "Archive", "Settings"][page]
                    font.pixelSize: 23
                    font.weight: Font.DemiBold
                }
                Item {
                    Layout.fillWidth: true
                }
                Pick {
                    id: status
                    visible: page === 2
                    model: ["archived", "superseded"]
                    onActivated: refresh("")
                }
                Field {
                    id: query
                    Layout.preferredWidth: 295
                    placeholderText: "Search memories"
                    enabled: !editing
                    onTextEdited: delay.restart()
                }
                Btn {
                    text: "Refresh"
                    enabled: !editing
                    onClicked: refresh(current.id)
                }
            }
            Rule {}
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0
                Rectangle {
                    Layout.preferredWidth: 315
                    Layout.fillHeight: true
                    color: "#f7f9f6"
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0
                        ColumnLayout {
                            Layout.margins: 14
                            spacing: 8
                            enabled: !editing
                            RowLayout {
                                Field {
                                    id: areaFilter
                                    placeholderText: "Area"
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    onTextEdited: select(filtered[0])
                                }
                                Field {
                                    id: source
                                    visible: inbox
                                    placeholderText: "Agent or batch"
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    onTextEdited: select(filtered[0])
                                }
                            }
                            RowLayout {
                                Pick {
                                    id: kindFilter
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    model: ["All kinds"].concat(kinds)
                                    onActivated: select(filtered[0])
                                }
                                Pick {
                                    id: levelFilter
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    model: ["All privacy"].concat(levels)
                                    onActivated: select(filtered[0])
                                }
                            }
                            RowLayout {
                                Hint {
                                    text: filtered.length + (filtered.length === 1 ? " result" : " results")
                                    Layout.fillWidth: true
                                }
                                Btn {
                                    visible: inbox
                                    text: "Accept visible"
                                    enabled: filtered.length > 0
                                    onClicked: {
                                        let ids = filtered.map(m => m.id);
                                        confirm("Approve all " + ids.length + " visible proposals, including any flagged items?", function () {
                                            if (brain.acceptMany(ids))
                                                refresh("");
                                        });
                                    }
                                }
                            }
                        }
                        Rule {}
                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: filtered
                            spacing: 2
                            topMargin: 6
                            ScrollBar.vertical: ScrollBar {}
                            delegate: ItemDelegate {
                                id: card
                                required property var modelData
                                width: ListView.view.width
                                height: 96
                                background: Rectangle {
                                    anchors.fill: parent
                                    anchors.leftMargin: 8
                                    anchors.rightMargin: 8
                                    radius: 8
                                    color: card.modelData.id === current.id ? "#deece4" : card.hovered ? "#ebf0ec" : "transparent"
                                }
                                contentItem: ColumnLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 21
                                    anchors.rightMargin: 21
                                    anchors.topMargin: 12
                                    anchors.bottomMargin: 12
                                    spacing: 4
                                    Hint {
                                        Layout.fillWidth: true
                                        color: accent
                                        text: inbox ? (card.modelData.action + "  /  " + (card.modelData.source_agent || "import")) : card.modelData.area
                                    }
                                    Txt {
                                        Layout.fillWidth: true
                                        font.weight: Font.DemiBold
                                        text: card.modelData.title || "Untitled"
                                        maximumLineCount: 1
                                    }
                                    Hint {
                                        Layout.fillWidth: true
                                        text: (card.modelData.body || "").replace(/\s+/g, " ")
                                    }
                                }
                                onClicked: guard(function () {
                                    select(card.modelData);
                                })
                            }
                        }
                    }
                }
                Rectangle {
                    implicitWidth: 1
                    Layout.fillHeight: true
                    color: edge
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    ColumnLayout {
                        anchors.centerIn: parent
                        visible: !current.id && !fresh
                        spacing: 12
                        Txt {
                            Layout.alignment: Qt.AlignHCenter
                            font.pixelSize: 22
                            font.weight: Font.DemiBold
                            text: inbox ? "Inbox clear" : page === 2 ? "Nothing archived" : query.text || areaFilter.text ? "No matches" : "Your memory library"
                        }
                        Hint {
                            Layout.alignment: Qt.AlignHCenter
                            text: inbox ? "Proposals from agents appear here." : page === 2 ? "Archived memories stay here." : "Save a decision, a preference or a useful detail."
                        }
                        Btn {
                            visible: page === 0
                            Layout.alignment: Qt.AlignHCenter
                            Layout.topMargin: 8
                            text: "New memory"
                            primary: true
                            onClicked: note()
                        }
                    }
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 26
                        visible: !!current.id || fresh
                        spacing: 14
                        RowLayout {
                            Hint {
                                Layout.fillWidth: true
                                text: fresh ? "NEW MEMORY" : inbox ? (current.action || "") + "  /  " + (current.source_agent || "import") + "  /  " + (current.import_batch_id || current.id || "") : (current.provenance || "") + "   ·   " + (current.id || "") + "   ·   rev " + (current.rev || "")
                            }
                            Btn {
                                visible: !editing && !!current.import_batch_id && page !== 2
                                text: "Undo batch"
                                onClicked: confirm("Reject remaining proposals and archive unchanged notes from this batch?", () => perform("rollback"))
                            }
                        }
                        Txt {
                            visible: inbox && text.length > 0
                            Layout.fillWidth: true
                            text: (current.flags || []).join("   ·   ")
                            color: "#985413"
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
                            placeholderText: "Title"
                            font.pixelSize: 19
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
                            enabled: editing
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
                        Rule {}
                        ScrollView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            TextArea {
                                id: body
                                objectName: "body"
                                readOnly: !editing
                                selectByMouse: true
                                color: ink
                                wrapMode: Text.Wrap
                                textFormat: TextEdit.PlainText
                                placeholderText: "What would you like to remember?"
                                font.pixelSize: 16
                                padding: 5
                                background: null
                            }
                        }
                        Hint {
                            Layout.fillWidth: true
                            visible: editing
                            text: ["Available for automatic recall in allowed folders.", "Only explicit lookups in personal folders.", "Hidden from agent search and hooks."][level.currentIndex] || ""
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
                                text: "Cancel"
                                onClicked: if (fresh)
                                    refresh("")
                                else
                                    select(current)
                            }
                            Btn {
                                visible: page !== 2 && !editing && current.action !== "forget"
                                text: "Edit"
                                onClicked: editing = true
                            }
                            Btn {
                                visible: editing && !fresh && !inbox
                                text: "Supersede"
                                onClicked: confirm("Replace this memory and keep the old version in Archive?", () => perform("replace"))
                            }
                            Btn {
                                visible: inbox || editing
                                primary: true
                                text: inbox ? "Accept" : "Save"
                                onClicked: perform(inbox ? "accept" : "save")
                            }
                            Btn {
                                visible: page === 2 && current.status === "archived"
                                primary: true
                                text: "Restore"
                                onClicked: perform("restore")
                            }
                        }
                    }
                }
            }
        }

        ScrollView {
            visible: page === 3
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                width: parent.width - 68
                x: 34
                spacing: 15
                Item {
                    implicitHeight: 18
                }
                Txt {
                    text: "Settings"
                    font.pixelSize: 26
                    font.weight: Font.DemiBold
                }
                Txt {
                    text: "Search model"
                    font.pixelSize: 19
                    font.weight: Font.DemiBold
                    Layout.topMargin: 12
                }
                Txt {
                    text: "Search works offline with keywords. Choose a model for English and Spanish semantic search. Downloads come from Hugging Face only when requested."
                    color: muted
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }
                Repeater {
                    model: [["gemma", "EmbeddingGemma 2", "310 MB   ·   Multilingual"], ["granite", "Granite 97M", "115 MB   ·   Faster on this Mac"]]
                    RowLayout {
                        required property var modelData
                        property bool installed: {
                            modelRevision;
                            return brain.downloaded(modelData[0]);
                        }
                        Layout.fillWidth: true
                        ColumnLayout {
                            Txt {
                                text: modelData[1] + (activeModel === modelData[0] ? "    ·    Active" : "")
                                font.weight: Font.DemiBold
                            }
                            Hint {
                                text: modelData[2]
                            }
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Btn {
                            text: "Delete"
                            danger: true
                            visible: parent.installed
                            enabled: !busy
                            onClicked: confirm("Remove the local model file?", () => brain.model(modelData[0], "delete"))
                        }
                        Btn {
                            enabled: !busy
                            text: parent.installed ? (activeModel === modelData[0] ? "Reindex" : "Enable") : "Download & enable"
                            onClicked: brain.model(modelData[0], "start")
                        }
                    }
                }
                RowLayout {
                    visible: busy
                    Txt {
                        text: progress
                        Layout.fillWidth: true
                    }
                    Btn {
                        text: "Pause"
                        onClicked: brain.stop()
                    }
                }
                Rule {}
                Txt {
                    text: "Agent setup"
                    font.pixelSize: 19
                    font.weight: Font.DemiBold
                }
                Txt {
                    text: "Storage and embeddings stay on this device. Recalled memories go to your agent provider with the conversation. Copy a prompt into Claude Code or Codex to get started."
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: muted
                }
                RowLayout {
                    Btn {
                        text: "Copy install prompt"
                        onClicked: brain.copy("install")
                    }
                    Btn {
                        text: "Copy import prompt"
                        onClicked: brain.copy("import")
                    }
                    Btn {
                        text: "Copy session prompt"
                        onClicked: brain.copy("save")
                    }
                }
                Rule {}
                Txt {
                    text: "Folder access"
                    font.pixelSize: 19
                    font.weight: Font.DemiBold
                }
                Txt {
                    text: brain.rules()
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: muted
                }
                Hint {
                    text: "Manage folder rules with brain scope. An account with shell access can also read the database."
                }
                Item {
                    implicitHeight: 22
                }
            }
        }
    }
}
