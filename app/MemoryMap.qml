import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Brain.Atlas 1.0

Rectangle {
    id: map
    required property var host
    property var collection: null
    readonly property var items: collection ? collection.entries : host.library
    color: host.mapGround
    clip: true
    property real yaw: 0
    property real pitch: 0
    property real zoom: 1
    property bool flat: brain.flatMap()
    property bool byMeaning: brain.mapByMeaning()
    property point pan: Qt.point(0,0)
    property real flatZoom: 1
    function switchView(planar) {
        if (flat === planar || (!collection && !brain.saveFlatMap(planar))) return
        turn.stop()
        settle.stop()
        hoverId = ""
        flat = planar
        redraw()
        populate()
        if (firstMatch) settle.restart()
    }
    // Notes glide between their places by topic and by meaning.
    function arrange(meaning) {
        if (byMeaning === meaning || (!collection && !brain.saveMapByMeaning(meaning))) return
        byMeaning = meaning
        populate()
    }
    property string hoverId: ""
    property var hoverEdge: ({})
    onHoverEdgeChanged: if (surface) surface.highlightEdge(hoverEdge.a || "", hoverEdge.b || "")
    function inspect(x, y) {
        hoverId = turn.running ? "" : surface.hit(x,y)
        hoverEdge = hoverId || turn.running ? ({}) : surface.edgeAt(x,y)
    }
    function pinName(note, neighbor) {
        if (!note) return ""
        if (collection) return neighbor ? note.title : note.path
        if (neighbor && note.sensitivity !== "normal")
            return note.fileCount ? "Protected collection" : "Protected memory"
        const title = note.fileCount && note.sensitivity === "sealed" && host.hideSealedFolders
            ? "Sealed collection" : note.title
        return title + (note.fileCount ? " · " + note.fileCount + (note.fileCount === 1 ? " file" : " files") : "")
    }
    function reason(link, a, b) {
        if (link.reason) return link.reason
        return a.folder && a.folder === b.folder ? "Same folder" : "Shared filename or document terms"
    }
    // Document maps never show agent access.
    readonly property var liveIds: collection ? [] : host.live.ids
    function onAccess() {
        pulse.restart()
        if (!mouse.pressed && !host.narrowed && visible) {
            manualView = false
            Qt.callLater(() => map.reveal(map.liveIds[0]))
        }
    }
    property bool manualView: false
    // Not surface.frame: the frame follows the heading, whose legend follows the
    // layout these labels feed, which would make a binding loop. 88 is the
    // heading band.
    readonly property int labelLimit: Math.min(host.mapColors.length, 2 * Math.max(3, Math.floor((height - surface.bottomInset - 88) / 120)))
    readonly property var overflow: (collection ? collection.groups : host.clusters).find(g => g.hidden)
    readonly property var clusters: collection ? collection.groups : host.mapClusters(liveIds.concat(host.picked), host.narrowed)
    readonly property var lights: collection ? [[], false, [], [], hoverId || collection.hoveredId] :
        [host.filtered.map(m => m.id), host.narrowed, liveIds, host.picked, hoverId || host.listHover, host.live.color]
    function highlight() {
        if (surface) surface.illuminate(...lights)
    }
    function takeControl() {
        manualView = true
        turn.stop()
        settle.stop()
    }
    function centerMap() {
        takeControl()
        if (flat) {
            pan = Qt.point(0,0)
            flatZoom = 1
            return
        }
        yaw = 0
        pitch = 0
        zoom = 1
    }
    function panTo(x,y) {
        const limit = (value,size) => Math.max(-size,Math.min(size,value))
        pan = Qt.point(limit(x,(surface.width/2 - 28)*flatZoom),
                       limit(y,(surface.frame/2 - 28)*flatZoom))
    }
    function adjust(amount, x, y) {
        takeControl()
        if (flat) {
            // Keep the point under the pointer stationary while scrolling.
            const dx = x === undefined ? 0 : x - surface.width/2
            const dy = y === undefined ? 0 : y - surface.middle
            const previous = flatZoom
            flatZoom = Math.max(.65, Math.min(4, flatZoom + amount))
            panTo(dx+(pan.x-dx)*flatZoom/previous, dy+(pan.y-dy)*flatZoom/previous)
        } else zoom = Math.max(0.65, Math.min(2.7, zoom + amount))
    }
    function redraw() {
        if (!surface) return
        if (flat) surface.translateMap(pan,flatZoom)
        else surface.orient(yaw,pitch,zoom)
    }
    function populate() {
        hoverEdge = ({})
        const names = {}
        // The clusters binding can update before the items binding on a library refresh.
        const rows = collection ? collection.entries : host.library
        if (!collection) surface.markCollections(rows.filter(m => m.fileCount).map(m => m.id))
        if (flat) {
            const shown = new Set()
            for (const group of clusters)
                for (const id of group.ids) shown.add(id)
            for (const m of rows) {
                if (shown.has(m.id) && m.sensitivity !== "sealed")
                    names[m.id] = m.title
            }
        }
        const pins = clusters.map(g => ({name:g.name, ids:g.ids, color:g.color, files:g.files || 0,
                                        hiddenCount:g.hidden?.length || 0}))
        surface.populate(pins, collection ? "documents" : host.activeModel, flat, names, collection ? collection.links : {})
    }
    function reveal(id) {
        if (!visible || !id || manualView || mouse.pressed) return
        const point = surface.position(id)
        if (point.x === -1 && point.y === -1) return
        turn.stop()
        if (!surface.behind(id) && point.x>=16 && point.y>=surface.topInset+16
                && point.x<surface.width-16 && point.y<surface.middle+surface.frame/2-16) return
        if (flat) {
            pan = Qt.point(pan.x + surface.width/2 - point.x, pan.y + surface.middle - point.y)
            return
        }
        const aim = surface.facing(id)
        horizontal.to = aim.x
        vertical.to = aim.y
        hoverId = ""
        hoverEdge = ({})
        turn.start()
    }
    ParallelAnimation {
        id: turn
        NumberAnimation { id: horizontal; target: map; property: "yaw"; duration: 520; easing.type: Easing.InOutCubic }
        NumberAnimation { id: vertical; target: map; property: "pitch"; duration: 520; easing.type: Easing.InOutCubic }
    }
    readonly property string firstMatch: !collection && host.narrowed && host.filtered.length ? host.filtered[0].id : ""
    onFirstMatchChanged: {
        if (!firstMatch) { settle.stop(); if (!liveIds.length) turn.stop() }
        else { manualView = false; settle.restart() }
    }
    Timer {
        id: settle
        interval: 350
        onTriggered: if (!map.liveIds.length) map.reveal(map.firstMatch)
    }
    onVisibleChanged: if (!visible) { hoverId = ""; hoverEdge = ({}); turn.stop(); settle.stop(); topicPicker.close() }
    onOverflowChanged: if (!overflow && topicPicker) topicPicker.close()
    onClustersChanged: if (surface) populate()
    onLightsChanged: highlight()
    onYawChanged: redraw()
    onPitchChanged: redraw()
    onZoomChanged: redraw()
    onPanChanged: redraw()
    onFlatZoomChanged: redraw()
    Connections {
        target: map.collection ? null : brain
        function onModelChanged() { Qt.callLater(map.populate) }
    }
    Connections {
        target: map.collection ? null : host.live
        function onAccessed() { map.onAccess() }
    }
    component Tool: Button {
        id: control
        required property string symbol
        implicitWidth: 36
        implicitHeight: 36
        Accessible.name: text
        ToolTip.visible: hovered
        ToolTip.text: text
        ToolTip.delay: 400
        background: Rectangle {
            color: control.hovered || control.down ? host.hoverFill : "transparent"
            border.color: control.visualFocus ? host.accent : "transparent"
            radius: 7
        }
        contentItem: Item {
            Glyph { anchors.centerIn: parent; symbol: control.symbol; ink: host.ink; width: 18; height: 18 }
        }
    }
    Column {
        id: heading
        x: 28; y: 24; spacing: 5
        z: 2
        Row {
            spacing: 10
            Label {
                id: mapTitle
                text: map.collection ? "Document map" : "Memory map"
                color: host.ink
                font.pixelSize: 21
                font.weight: Font.DemiBold
                font.letterSpacing: -0.45
            }
            Label {
                visible: !!map.collection || (!host.libraryList && host.library.length > 0)
                anchors.baseline: mapTitle.baseline
                color: host.muted
                font.pixelSize: 15
                text: map.items.length
            }
        }
        Label {
            color: host.muted
            font.pixelSize: 13
            objectName: "mapLegend"
            text: {
                if (map.collection) return "Color shows folder · Lines connect related files"
                if (host.narrowed) {
                    const n = host.filtered.length
                    const count = new Set(host.filtered.map(row => row.id)).size
                    const summary = count !== n ? n + " matches in " + count + (count === 1 ? " memory" : " memories")
                        : n + (n === 1 ? " search match" : " search matches")
                    // Matches from one project can sit far apart. Keep the reason in view.
                    return surface.semanticCount ? summary + " · Placed by meaning" : summary
                }
                if (!host.library.length) return "Your memories will appear here"
                const placement = !surface.semanticCount ? "Grouped by topic" :
                    surface.semanticCount < surface.pinCount ? "By meaning and topic" : "By meaning · Color shows topic"
                return placement + (surface.connectionCount && map.width > 610 ? " · Hover a line to see why" : "")
            }
        }
    }
    Button {
        id: state
        z: 1
        visible: !map.collection
        objectName: "mapLearningStatus"
        readonly property bool paused: host.providers.some(p => host.learning[p.id]?.mode === "paused")
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 22
        implicitHeight: 34
        leftPadding: 12; rightPadding: 12
        text: host.brainPaused ? "Brain paused" : map.liveIds.length ? host.live.summary :
              host.learningOn ? (host.activeProviders.some(p => host.learning[p.id]?.notice) ? "Learning waiting" : "Learning on") :
              paused ? "Learning paused" : "Connect an agent"
        onClicked: {
            if (!host.brainPaused && map.liveIds.length && (host.live.kind === "learned" || host.live.kind === "updated")) {
                if (host.narrowed) host.clearSearch()
                host.openMemory(map.liveIds[0])
                return
            }
            host.settingsTab = host.brainPaused ? 5 : map.liveIds.length ? 4 : (host.learningOn || paused) ? 0 : 3
            host.navigate(3)
        }
        background: Rectangle {
            color: state.hovered ? host.hoverFill : host.paper
            radius: 17
            border.color: state.visualFocus ? host.accent : host.edge
        }
        contentItem: RowLayout {
            spacing: 7
            Rectangle {
                width: 7; height: 7; radius: 4
                color: host.brainPaused ? host.warningInk : map.liveIds.length ? host.live.color : host.learningOn ? host.healthy : host.accent
                Rectangle {
                    anchors.centerIn: parent
                    id: beacon
                    width: 20; height: 20; radius: 10
                    color: parent.color
                    opacity: 0
                    ParallelAnimation {
                        id: pulse
                        NumberAnimation { target: beacon; property: "scale"; from: .45; to: 1.3; duration: 720; easing.type: Easing.OutCubic }
                        NumberAnimation { target: beacon; property: "opacity"; from: .42; to: 0; duration: 720 }
                    }
                }
            }
            Label { text: state.text; font.pixelSize: 12; font.weight: Font.Medium; color: host.ink }
        }
    }
    Cortex {
        id: surface
        dark: host.dark
        meaning: map.byMeaning
        objectName: map.collection ? "documentCortex" : "cortex"
        anchors.fill: parent
        // The heading and controls float over the map instead of cutting it off.
        topInset: heading.y + heading.height + 12
        bottomInset: map.height - tools.y + 8
        readonly property real frame: height - topInset - bottomInset
        readonly property real middle: topInset + frame/2
        Accessible.role: Accessible.Graphic
        Accessible.name: map.collection ? "Map of files in this collection" :
                         (map.flat ? "2D" : "3D") + " map of saved memories. Choose Browse or search to open the list."
        Component.onCompleted: { map.populate(); map.highlight() }
        onWidthChanged: { map.hoverEdge = ({}); if (map.flat) map.hoverId = "" }
        onHeightChanged: { map.hoverEdge = ({}); if (map.flat) map.hoverId = "" }
        onLayoutChanged: {
            map.hoverEdge = ({})
            if (map.flat && semanticCount) map.hoverId = ""
            tip.refresh()
            if (!semanticCount) return
            if (map.liveIds.length) map.reveal(map.liveIds[0])
            else if (map.firstMatch) settle.restart()
        }
        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: pressed ? Qt.ClosedHandCursor : map.hoverId ? Qt.PointingHandCursor : Qt.OpenHandCursor
            property point origin
            property real azimuth
            property real elevation
            property bool moved: false
            onPressed: event => {
                map.takeControl()
                map.hoverEdge = ({})
                origin = Qt.point(event.x,event.y)
                azimuth = map.flat ? map.pan.x : map.yaw
                elevation = map.flat ? map.pan.y : map.pitch
                moved = false
                map.hoverId = ""
            }
            onPositionChanged: event => {
                if (!pressed) {
                    map.inspect(event.x,event.y)
                    return
                }
                const dx = event.x-origin.x, dy = event.y-origin.y
                if (Math.abs(dx)+Math.abs(dy)>4) moved=true
                if (moved && map.flat) {
                    map.panTo(azimuth+dx, elevation+dy)
                } else if (moved) {
                    map.yaw = azimuth-dx*.009
                    map.pitch = Math.max(-2.05,Math.min(1.09,elevation+dy*.009))
                }
            }
            onExited: { map.hoverId = ""; map.hoverEdge = ({}) }
            onReleased: event => {
                if (moved) return
                let key = surface.hit(event.x,event.y)
                if (map.overflow && key === "group:" + map.overflow.name) {
                    map.hoverId = ""
                    topicPicker.open()
                } else if (map.collection) map.collection.activate(key)
                else if (key.startsWith("group:")) host.filterTopic(key.slice(6))
                else if (key) host.openMemory(key)
            }
            onWheel: event => {
                map.adjust(event.angleDelta.y/900, event.x, event.y)
                map.inspect(event.x,event.y)
            }
        }
        Rectangle {
            id: tip
            readonly property var note: map.items.find(n => n.id===map.hoverId)
            readonly property var first: map.hoverEdge.a && map.items.find(n => n.id===map.hoverEdge.a)
            readonly property var second: map.hoverEdge.b && map.items.find(n => n.id===map.hoverEdge.b)
            property var links: []
            function refresh() { links = note && !map.collection ? surface.connections(note.id) : [] }
            onNoteChanged: refresh()
            readonly property string explanation: {
                if (first && second) return map.reason(map.hoverEdge,first,second)
                if (!note) return ""
                return links.map(link => {
                    const other = map.items.find(n => n.id===link.id)
                    if (!other) return ""
                    const name = map.pinName(other,true)
                    return (name.length > 35 ? name.slice(0,34) + "…" : name) + "  —  " + link.reason
                }).join("\n")
            }
            readonly property string topicTitle: map.hoverId.startsWith("group:") ? map.hoverId.slice(6) : ""
            objectName: "mapTooltip"
            visible: (!!note || !!topicTitle || !!(first && second)) && map.visible
            color: host.ink
            radius: 7
            readonly property point flatTip: map.flat && note ? surface.tooltipPosition(map.hoverId,width,height) : Qt.point(0,0)
            x: map.flat && note ? flatTip.x : Math.max(6,Math.min(surface.width-width-6,mouse.mouseX-width/2))
            readonly property real clearance: topicTitle ? 64 : 15
            y: map.flat && note ? flatTip.y : Math.max(6, Math.min(surface.height-height-6,
                mouse.mouseY < surface.topInset+height+clearance ? mouse.mouseY+clearance : mouse.mouseY-height-clearance))
            width: Math.min(390, surface.width-12, Math.max(hoverTitle.implicitWidth,details.implicitWidth)+24)
            height: Math.max(34, hoverTitle.contentHeight+16+(explanation ? details.contentHeight+6 : 0))
            Label {
                id: hoverTitle
                objectName: "mapTooltipText"
                x: 12; y: 8
                width: parent.width-24
                text: tip.topicTitle || (tip.first && tip.second
                      ? map.pinName(tip.first,true) + "  ↔  " + map.pinName(tip.second,true)
                      : map.pinName(tip.note,false))
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                color: host.paper; font.pixelSize: 13
                font.weight: tip.explanation ? Font.DemiBold : Font.Normal
            }
            Label {
                id: details
                objectName: "mapConnectionReason"
                x: 12; y: hoverTitle.y + hoverTitle.contentHeight + 6
                width: parent.width-24
                text: tip.explanation
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: host.paper; opacity: .88; font.pixelSize: 12
                lineHeight: 1.18
            }
        }
    }
    Popup {
        id: topicPicker
        objectName: "topicPicker"
        focus: true
        padding: 6
        width: Math.min(310, map.width - 40)
        height: Math.min(map.height - 120, topicList.contentHeight + 12)
        x: map.width - width - 16
        y: map.height - height - 72
        onOpened: topicList.positionViewAtBeginning()
        onClosed: map.hoverId = ""
        background: Rectangle { radius: 12; color: host.paper; border.color: host.edge }
        contentItem: ListView {
            id: topicList
            clip: true
            model: map.overflow?.hidden || []
            ScrollBar.vertical: ScrollBar {}
            delegate: ItemDelegate {
                required property var modelData
                objectName: "pickTopic-" + modelData.name
                width: topicList.width
                height: 40
                Accessible.name: modelData.name
                onClicked: {
                    const name = modelData.name
                    topicPicker.close()
                    if (map.collection) map.collection.activate("group:" + name)
                    else host.filterTopic(name)
                }
                background: Rectangle { radius: 7; color: parent.hovered || parent.visualFocus ? host.hoverFill : "transparent" }
                contentItem: RowLayout {
                    spacing: 10
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: modelData.name
                        textFormat: Text.PlainText
                        color: host.ink
                        font.pixelSize: 14
                        elide: Text.ElideRight
                        ToolTip.visible: truncated && nameHover.hovered
                        ToolTip.text: text
                        HoverHandler { id: nameHover }
                    }
                    Label {
                        text: modelData.files ? modelData.files + (modelData.files === 1 ? " file" : " files") : modelData.ids.length
                        color: host.muted
                        font.pixelSize: 12
                    }
                }
            }
        }
    }
    // Backings keep edges that run under floating text from striking through it.
    component Backing: Rectangle {
        anchors.margins: -8
        anchors.leftMargin: -10; anchors.rightMargin: -10
        radius: 8
        color: map.color
        opacity: .82
    }
    Backing { anchors.fill: heading; z: 1 }
    Backing { anchors.fill: hint }
    Label {
        id: hint
        anchors.left: parent.left; anchors.leftMargin: 28
        anchors.verticalCenter: tools.verticalCenter
        // Its backing hugs the text, so the width only shrinks to stay clear of the switches.
        width: Math.min(implicitWidth, (layoutChoice.visible ? layoutChoice : viewChoice).x - x - 18)
        elide: Text.ElideRight
        text: map.collection && map.flat && host.current.sensitivity === "sealed" ? "Hover to see filenames" :
              !map.collection && host.library.length>700 ? "700 shown · Search to narrow" :
              !map.flat ? "Drag to rotate   ·   Scroll to zoom" :
              map.flatZoom < 1.25 ? "Drag to pan   ·   Zoom in for titles" : "Drag to pan   ·   Click a title to open"
        font.pixelSize: 12; color: host.muted
    }
    // A row of mutually exclusive choices, such as 3D or 2D.
    component Choice: Rectangle {
        id: choice
        property var options: []
        property int current: 0
        signal chosen(int index)
        anchors.verticalCenter: tools.verticalCenter
        width: choices.implicitWidth + 8; height: 40
        color: host.paper; radius: 10; border.color: host.edge
        Row {
            id: choices
            anchors.centerIn: parent
            Repeater {
                model: choice.options
                delegate: Button {
                    id: option
                    required property var modelData
                    required property int index
                    objectName: modelData.name
                    width: Math.max(46, label.implicitWidth + 22); height: 32
                    text: modelData.text
                    Accessible.name: modelData.accessible
                    Accessible.checked: checked
                    checked: choice.current === index
                    onClicked: choice.chosen(index)
                    background: Rectangle {
                        radius: 7
                        color: option.checked ? host.accent : option.hovered ? host.hoverFill : "transparent"
                        border.color: option.visualFocus ? host.ink : "transparent"
                    }
                    contentItem: Label {
                        id: label
                        text: option.text
                        color: option.checked ? host.accentInk : host.ink
                        font.pixelSize: 13; font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }
    Choice {
        id: viewChoice
        anchors.right: tools.left
        anchors.rightMargin: 10
        options: [{text: "3D", name: "map3D", accessible: "3D brain"},
                  {text: "2D", name: "map2D", accessible: "2D memory graph"}]
        current: map.flat ? 1 : 0
        onChosen: index => map.switchView(index === 1)
    }
    Choice {
        id: layoutChoice
        objectName: "mapLayout"
        // Without a model there is no meaning to place notes by.
        visible: !map.collection && host.activeModel !== "keyword"
        anchors.right: viewChoice.left
        anchors.rightMargin: 10
        options: [{text: "Topic", name: "mapByTopic", accessible: "Group notes by topic"},
                  {text: "Meaning", name: "mapByMeaning", accessible: "Place notes by meaning"}]
        current: map.byMeaning ? 1 : 0
        onChosen: index => map.arrange(index === 1)
    }
    Rectangle {
        id: tools
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: 20
        color: host.paper; radius: 10; border.color: host.edge
        width: toolRow.implicitWidth + 8; height: 40
        Row {
            id: toolRow
            anchors.centerIn: parent
            Tool { text: "Zoom out"; symbol: "minus"; onClicked: map.adjust(-.15) }
            Tool { text: "Zoom in"; symbol: "plus"; onClicked: map.adjust(.15) }
            Tool { text: "Reset view"; symbol: "fit"; objectName: "resetMap"; onClicked: map.centerMap() }
            Tool {
                visible: !map.collection
                objectName: "floatMap"
                text: host.floating ? "Close floating map" : "Float map over other apps"
                symbol: "float"
                onClicked: host.setFloating(!host.floating)
            }
        }
    }
}
