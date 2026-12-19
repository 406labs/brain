import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic

Item {
    id: view
    objectName: "collectionView"
    required property var host
    signal saveCopy(int index)
    readonly property var files: host.documents.rows.map((row, index) => ({
        id: row.fileId, title: row.basename, path: row.name, index, size: row.size,
        folder: row.name.slice(0, row.name.length - row.basename.length),
        searchable: row.searchable, partial: row.partial, sensitivity: host.current.sensitivity
    }))
    readonly property string rootPath: {
        const top = files[0]?.folder.split("/")[0]
        return top && files.every(f => f.folder.startsWith(top + "/")) ? top + "/" : ""
    }
    property string folder: rootPath
    property string previousFolder: rootPath
    property string openedId: host.current.fileId || ""
    property string hoveredId: ""
    readonly property var opened: files.find(f => f.id === openedId) || null
    readonly property var links: files.length ? host.documents.links() : ({})
    readonly property var related: (links[openedId] || []).map(id => files.find(f => f.id === id)).filter(Boolean)
    readonly property var entries: files.filter(f => f.folder.startsWith(folder)).map(f => {
        const branch = f.folder.slice(folder.length).split("/")[0]
        return Object.assign({}, f, {topic: branch || (folder ? folder.split("/").slice(-2)[0] : "Files")})
    })
    readonly property var folders: host.rankTopics(entries)
    readonly property var groups: host.groupsForMap(folders, atlas.labelLimit, "Other folders", "")
    readonly property var contents: {
        const dirs = new Map(), leaves = []
        for (const f of entries) {
            if (f.folder === folder) leaves.push(f)
            else dirs.set(f.topic, (dirs.get(f.topic) || 0) + 1)
        }
        const folders = Array.from(dirs, ([title,count]) => ({title, count, path: folder + title + "/"}))
        const byName = (a,b) => a.title.localeCompare(b.title)
        return folders.sort(byName).concat(leaves.sort(byName))
    }
    function showFolder(path) {
        openedId = ""
        folder = path
        hoveredId = ""
        atlas.centerMap()
        tree.positionViewAtBeginning()
    }
    function activate(key) {
        if (key.startsWith("group:")) {
            const name = key.slice(6)
            const dir = contents.find(r => r.count && r.title === name)
            if (dir) showFolder(dir.path)
            else {
                const group = folders.find(g => g.name === name)
                if (group) tree.positionViewAtIndex(Math.max(0, contents.findIndex(r =>
                    group.ids.includes(r.id) || (r.count && entries.some(f => f.topic === r.title && group.ids.includes(f.id))))), ListView.Beginning)
            }
            return
        }
        const file = files.find(f => f.id === key)
        if (!file) return
        if (!opened) previousFolder = folder
        folder = file.folder
        openedId = key
        hoveredId = ""
        Qt.callLater(revealRow)
    }
    function revealRow() {
        const index = contents.findIndex(f => f.id === openedId)
        if (index >= 0) tree.positionViewAtIndex(index, ListView.Contain)
    }
    function back() {
        if (opened) showFolder(previousFolder)
        else if (folder !== rootPath) showFolder(folder.slice(0, folder.lastIndexOf("/", folder.length - 2) + 1))
        else return false
        return true
    }
    Component.onCompleted: if (opened) {
        previousFolder = opened.folder
        activate(opened.id)
    }

    component Caption: Label {
        color: view.host.ink
        font.pixelSize: 14
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    component Action: Button {
        id: action
        implicitHeight: 34
        leftPadding: 12
        rightPadding: 12
        background: Rectangle {
            radius: 8
            color: action.hovered ? view.host.hoverFill : view.host.paper
            border.color: action.visualFocus ? view.host.accent : view.host.edge
        }
        contentItem: Caption {
            text: action.text
            font.weight: Font.Medium
            font.pixelSize: 13
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            spacing: 14
            Action {
                objectName: "closeCollection"
                text: "‹  " + (view.host.narrowed ? "Results" : view.host.libraryList ? "Memories" : "Memory map")
                onClicked: view.host.detailOpen = false
            }
            Caption {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: view.host.current.title || "Collection"
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            Glyph { symbol: "privacy"; ink: view.host.muted; Layout.preferredWidth: 16; Layout.preferredHeight: 16 }
            Caption {
                text: view.host.caption(view.host.current.sensitivity || "") + " · " + view.files.length +
                      (view.files.length === 1 ? " file" : " files")
                color: view.host.muted
                font.pixelSize: 13
            }
            Action { text: "View note"; objectName: "collectionNote"; onClicked: view.host.readingNote = true }
            Action { text: "Edit"; objectName: "editCollection"; onClicked: view.host.editing = true }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: view.host.edge }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            ColumnLayout {
                Layout.preferredWidth: Math.min(390, view.width * .32)
                Layout.maximumWidth: Layout.preferredWidth
                Layout.fillHeight: true
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.margins: 16
                    spacing: 8
                    Action {
                        visible: view.folder !== view.rootPath
                        text: "↑"
                        Accessible.name: "Parent folder"
                        onClicked: { view.openedId = ""; view.back() }
                    }
                    Caption {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        font.weight: Font.DemiBold
                        font.pixelSize: 15
                        elide: Text.ElideLeft
                        text: view.folder ? view.folder.slice(0,-1).split("/").join("  /  ") : "All files"
                    }
                }
                ListView {
                    id: tree
                    objectName: "collectionFiles"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: view.contents
                    ScrollBar.vertical: ScrollBar {}
                    Keys.onReturnPressed: if (currentItem) currentItem.clicked()
                    delegate: ItemDelegate {
                        id: row
                        required property var modelData
                        readonly property bool directory: !!modelData.count
                        readonly property bool selected: !directory && (modelData.id === view.openedId || modelData.id === atlas.hoverId)
                        width: tree.width - 16
                        x: 8
                        height: 46
                        Accessible.name: modelData.title
                        objectName: directory ? "folder-" + modelData.title : "document-" + modelData.id
                        onHoveredChanged: if (!directory) view.hoveredId = hovered ? modelData.id : ""
                        onClicked: directory ? view.showFolder(modelData.path) : view.activate(modelData.id)
                        background: Rectangle {
                            radius: 8
                            color: row.selected ? view.host.selectedFill : row.hovered ? view.host.subtle : "transparent"
                            border.color: tree.activeFocus && row.ListView.isCurrentItem ? view.host.accent : "transparent"
                        }
                        contentItem: RowLayout {
                            spacing: 10
                            Glyph {
                                symbol: row.directory ? "folder" : "document"
                                ink: view.groups.find(g => row.directory ? g.name === row.modelData.title : g.ids.includes(row.modelData.id))?.color || view.host.muted
                                Layout.preferredWidth: 18; Layout.preferredHeight: 18
                            }
                            Caption {
                                Layout.fillWidth: true; Layout.minimumWidth: 0
                                text: row.modelData.title
                                elide: Text.ElideMiddle
                                font.weight: row.directory || row.selected ? Font.DemiBold : Font.Normal
                                ToolTip.visible: truncated && row.hovered
                                ToolTip.text: text.replace(/&/g,"&amp;").replace(/</g,"&lt;")
                            }
                            Caption {
                                text: row.directory ? row.modelData.count + "   ›" : row.modelData.size
                                font.pixelSize: 12
                                color: view.host.muted
                            }
                        }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; width: 1; color: view.host.edge }
            Item {
                Layout.fillWidth: true; Layout.fillHeight: true
                MemoryMap {
                    id: atlas
                    objectName: "collectionMap"
                    anchors.fill: parent
                    host: view.host
                    collection: view
                    visible: !view.opened
                }
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 24
                    visible: !!view.opened
                    spacing: 13
                    RowLayout {
                        Layout.fillWidth: true
                        Action { text: "‹  Document map"; objectName: "backToDocuments"; onClicked: view.back() }
                        Item { Layout.fillWidth: true }
                        Action { text: "Save a copy"; onClicked: view.saveCopy(view.opened.index) }
                    }
                    Caption {
                        Layout.fillWidth: true
                        objectName: "documentTitle"
                        text: view.opened?.title || ""
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        font.weight: Font.DemiBold
                        font.pixelSize: 20
                    }
                    Caption {
                        Layout.fillWidth: true
                        text: !view.opened ? "" : !view.opened.searchable ? "Only the filename is searchable. Save a copy to view the original." :
                              (view.opened.partial ? "Partial text" : "Searchable text") + " · Check the original for scan accuracy."
                        font.pixelSize: 13; color: view.host.muted
                        wrapMode: Text.Wrap
                    }
                    Rectangle { Layout.fillWidth: true; height: 1; color: view.host.edge }
                    ScrollView {
                        id: reader
                        objectName: "documentReader"
                        Layout.fillWidth: true; Layout.fillHeight: true
                        clip: true
                        contentWidth: availableWidth
                        TextArea {
                            objectName: "documentContent"
                            id: documentBody
                            readOnly: true
                            selectByMouse: true
                            textFormat: TextEdit.PlainText
                            text: view.opened ? view.host.documents.preview(view.opened.index) : ""
                            color: view.host.ink
                            font.pixelSize: 15
                            implicitWidth: 0
                            wrapMode: Text.Wrap
                            background: null
                            persistentSelection: true
                            function showMatch() {
                                const sample = view.host.current.fileId === view.openedId ? (view.host.current.snippet || "").replace(/^…|…$/g,"").trim() : ""
                                const start = sample ? text.indexOf(sample) : -1
                                cursorPosition = Math.max(0, start)
                                if (start >= 0) select(start, start + sample.length)
                                reader.contentItem.contentY = Math.min(Math.max(0, height - reader.availableHeight),
                                    Math.max(0, positionToRectangle(Math.max(0, start)).y - 32))
                            }
                            onTextChanged: Qt.callLater(showMatch)
                        }
                    }
                    Rectangle { visible: view.related.length > 0; Layout.fillWidth: true; height: 1; color: view.host.edge }
                    Caption {
                        visible: view.related.length > 0
                        text: "Related files"
                        font.weight: Font.DemiBold
                    }
                    Repeater {
                        model: view.related
                        Action {
                            required property var modelData
                            Layout.fillWidth: true
                            text: modelData.path
                            onClicked: view.activate(modelData.id)
                        }
                    }
                }
            }
        }
    }
}
