import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window
import Brain.Atlas 1.0

// A small memory map that floats over other apps, like picture in picture.
// It shows dots, the agent and a count. Never titles, topics or memory text.
Window {
    id: pip
    required property var host
    readonly property var live: host.live
    property string corner: "top-right"
    property int side: 240
    objectName: "floatingMap"
    title: "Brain map"
    // No frame, background or shadow: just the map over the desktop.
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: "transparent"
    width: side
    height: side
    // Faint until pointed at or an agent uses a memory, so it stays out of the way.
    opacity: hover.hovered || mouse.pressed || grip.pressed || live.ids.length ? 1 : .62
    Behavior on opacity { NumberAnimation { duration: 180 } }

    readonly property string status: host.brainPaused ? "Brain paused" : live.summary || "Waiting for agents"
    readonly property var clusters: host.mapClusters(live.ids, false).map(g => ({name: "", ids: g.ids, color: g.color}))
    // Follows the main map's 3D or 2D choice. 2D always fits every dot, so it never turns.
    readonly property bool flat: host.mapFlat
    property real yaw: 0
    property real pitch: 0

    function place() {
        const point = brain.cornerPosition(pip, corner)
        x = point.x
        y = point.y
    }
    function save() { brain.saveFloatingMap(true, corner, side) }
    function populate() {
        surface.markCollections(host.library.filter(m => m.fileCount).map(m => m.id))
        surface.populate(clusters, host.activeModel, flat)
    }
    function light() { surface.illuminate([], false, live.ids, [], "", live.color) }
    function reveal() {
        const id = live.ids[0]
        if (!id || flat || mouse.pressed || !surface.behind(id)) return
        const aim = surface.facing(id)
        horizontal.to = aim.x
        vertical.to = aim.y
        turn.restart()
    }

    Component.onCompleted: {
        const saved = brain.floatingMap()
        corner = saved.corner
        side = saved.size
        place()
        visible = true
        brain.floatEverywhere(pip)
    }
    onClustersChanged: populate()
    onFlatChanged: {
        turn.stop()
        populate()
        if (!flat) surface.orient(yaw, pitch, 1)
    }
    onYawChanged: surface.orient(yaw, pitch, 1)
    onPitchChanged: surface.orient(yaw, pitch, 1)
    Connections {
        target: pip.live
        function onIdsChanged() { pip.light() }
        function onColorChanged() { pip.light() }
        function onAccessed() {
            beacon.restart()
            Qt.callLater(pip.reveal)
        }
    }
    Connections {
        target: brain
        function onModelChanged() { Qt.callLater(pip.populate) }
    }
    ParallelAnimation {
        id: turn
        NumberAnimation { id: horizontal; target: pip; property: "yaw"; duration: 520; easing.type: Easing.InOutCubic }
        NumberAnimation { id: vertical; target: pip; property: "pitch"; duration: 520; easing.type: Easing.InOutCubic }
    }
    ParallelAnimation {
        id: snap
        NumberAnimation { id: snapX; target: pip; property: "x"; duration: 160; easing.type: Easing.OutCubic }
        NumberAnimation { id: snapY; target: pip; property: "y"; duration: 160; easing.type: Easing.OutCubic }
    }

    Item {
        id: frame
        anchors.fill: parent
        HoverHandler { id: hover }

        Cortex {
            id: surface
            objectName: "floatingCortex"
            anchors.fill: parent
            // Keeps a lit dot clear of the status pill.
            bottomInset: 24
            dark: host.dark
            topicLabels: false
            Accessible.role: Accessible.Graphic
            Accessible.name: (pip.flat ? "Floating 2D memory graph. " : "Floating 3D memory map. ") + pip.status + ". Click to open the full map."
            Component.onCompleted: { pip.populate(); pip.light() }
            onLayoutChanged: Qt.callLater(pip.reveal)
        }
        MouseArea {
            id: mouse
            anchors.fill: parent
            cursorShape: moved ? Qt.ClosedHandCursor : Qt.PointingHandCursor
            property point origin
            property point start
            property bool moved: false
            onPressed: event => {
                const point = mapToGlobal(event.x, event.y)
                origin = Qt.point(point.x, point.y)
                start = Qt.point(pip.x, pip.y)
                moved = false
                snap.stop()
            }
            onPositionChanged: event => {
                const point = mapToGlobal(event.x, event.y)
                const dx = point.x - origin.x, dy = point.y - origin.y
                if (Math.abs(dx) + Math.abs(dy) > 4) moved = true
                if (!moved) return
                pip.x = start.x + dx
                pip.y = start.y + dy
            }
            onReleased: {
                if (!moved) {
                    pip.host.showMap()
                    return
                }
                moved = false
                pip.corner = brain.nearestCorner(pip)
                const target = brain.cornerPosition(pip, pip.corner)
                snapX.to = target.x
                snapY.to = target.y
                snap.restart()
                pip.save()
            }
        }
        // Only when there is something to say, on a pill that reads on any wallpaper.
        Rectangle {
            objectName: "floatingStatusPill"
            readonly property bool shown: hover.hovered || pip.live.ids.length > 0 || host.brainPaused
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.margins: 4
            width: statusRow.implicitWidth + 20
            height: 22
            radius: 11
            color: host.paper
            border.color: host.edge
            opacity: shown ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 160 } }
            Row {
                id: statusRow
                anchors.left: parent.left
                anchors.leftMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                spacing: 7
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7; height: 7; radius: 4
                    color: host.brainPaused ? host.warningInk : live.ids.length ? live.color : host.learningOn ? host.healthy : host.accent
                    Rectangle {
                        id: ring
                        anchors.centerIn: parent
                        width: 20; height: 20; radius: 10
                        color: parent.color
                        opacity: 0
                        ParallelAnimation {
                            id: beacon
                            NumberAnimation { target: ring; property: "scale"; from: .45; to: 1.3; duration: 720; easing.type: Easing.OutCubic }
                            NumberAnimation { target: ring; property: "opacity"; from: .42; to: 0; duration: 720 }
                        }
                    }
                }
                Label {
                    objectName: "floatingStatus"
                    text: pip.status
                    width: Math.min(implicitWidth, frame.width - 48)
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    color: host.ink
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }
            }
        }
        Button {
            id: closeButton
            objectName: "closeFloatingMap"
            visible: hover.hovered
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 6
            width: 26; height: 26
            text: "Close floating map"
            Accessible.name: text
            onClicked: pip.host.setFloating(false)
            background: Rectangle {
                radius: 13
                color: closeButton.hovered ? host.hoverFill : host.paper
                border.color: host.edge
            }
            contentItem: Item {
                Glyph { anchors.centerIn: parent; symbol: "close"; ink: host.ink; width: 14; height: 14 }
            }
        }
        // Resizes from the corner that faces the middle of the screen, so the
        // snapped corner stays put.
        MouseArea {
            id: grip
            objectName: "floatingResize"
            visible: hover.hovered || pressed
            width: 18; height: 18
            x: pip.corner.endsWith("right") ? 0 : parent.width - width
            y: pip.corner.startsWith("top") ? parent.height - height : 0
            cursorShape: (pip.corner === "top-right" || pip.corner === "bottom-left") ? Qt.SizeBDiagCursor : Qt.SizeFDiagCursor
            property point origin
            property point last
            property int start
            onPressed: event => {
                const point = mapToGlobal(event.x, event.y)
                origin = Qt.point(point.x, point.y)
                last = mapToItem(null, event.x, event.y)
                start = pip.side
            }
            onPositionChanged: event => {
                if (!pressed) return
                // Resizing moves this grip, and Qt Quick then repeats the last pointer
                // position, which now maps to a different point on screen. Skip it.
                const scene = mapToItem(null, event.x, event.y)
                if (scene === last) return
                last = scene
                const point = mapToGlobal(event.x, event.y)
                const outward = Math.max((point.x - origin.x) * (pip.corner.endsWith("right") ? -1 : 1),
                                         (point.y - origin.y) * (pip.corner.startsWith("top") ? 1 : -1))
                pip.side = Math.max(180, Math.min(420, start + outward))
                pip.place()
            }
            onReleased: pip.save()
            Canvas {
                anchors.fill: parent
                opacity: .6
                property color ink: host.muted
                onInkChanged: requestPaint()
                rotation: pip.corner === "top-right" ? 90 : pip.corner === "bottom-left" ? -90 : pip.corner === "bottom-right" ? 180 : 0
                onPaint: {
                    const c = getContext("2d")
                    c.reset()
                    c.strokeStyle = ink
                    c.lineWidth = 1.4
                    c.beginPath()
                    c.moveTo(width - 5, 5); c.lineTo(5, height - 5)
                    c.moveTo(width - 5, 10); c.lineTo(10, height - 5)
                    c.stroke()
                }
            }
        }
    }
}
