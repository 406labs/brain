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
    // The screen corner it sits nearest. Its resize grip faces away from it.
    property string corner: "top-right"
    property int side: 240
    property QtObject placement: pip
    objectName: "floatingMap"
    title: "Brain map"
    // Top level, so it shows even when Brain starts with the main window hidden.
    transientParent: null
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
    // And its choice of topic or meaning.
    readonly property bool byMeaning: host.mapByMeaning
    property real yaw: 0
    property real pitch: 0

    function moveTo(point) {
        const reachable = brain.keepReachable(pip, point.x, point.y)
        placement.x = reachable.x
        placement.y = reachable.y
    }
    function save() { brain.saveFloatingMap(true, side, Qt.point(placement.x, placement.y)) }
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
        side = saved.size
        // A screen it was left on may be gone, so it comes back within reach.
        moveTo(saved.position || brain.cornerPosition(pip, saved.corner))
        corner = brain.nearestCorner(placement)
        placement = brain.floatEverywhere(pip)
        visible = true
    }
    onClustersChanged: populate()
    onFlatChanged: {
        turn.stop()
        populate()
        if (!flat) surface.orient(yaw, pitch, 1)
    }
    onByMeaningChanged: Qt.callLater(populate)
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
            meaning: pip.byMeaning
            Accessible.role: Accessible.Graphic
            Accessible.name: (pip.flat ? "Floating 2D memory graph. " : "Floating 3D memory map. ") + pip.status + ". Click to open the full map."
            Component.onCompleted: { pip.populate(); pip.light() }
            onLayoutChanged: Qt.callLater(pip.reveal)
        }
        // A quick click opens the full map. Holding picks it up instead, so a
        // press that becomes a drag never opens anything, however slowly it starts.
        MouseArea {
            id: mouse
            objectName: "floatingDrag"
            anchors.fill: parent
            pressAndHoldInterval: 350
            cursorShape: moved || held ? Qt.ClosedHandCursor : Qt.PointingHandCursor
            property point origin
            property point start
            property bool moved: false
            property bool held: false
            // The cursor, not the event: once the window moves, Qt Quick repeats the
            // last local position, which no longer matches where the pointer is.
            onPressed: {
                origin = brain.cursorPosition()
                start = Qt.point(placement.x, placement.y)
                moved = false
                held = false
            }
            onPressAndHold: held = true
            onPositionChanged: {
                if (!pressed) return
                const point = brain.cursorPosition()
                const dx = point.x - origin.x, dy = point.y - origin.y
                if (!moved && Math.hypot(dx, dy) < Qt.styleHints.startDragDistance) return
                moved = true
                pip.moveTo(Qt.point(start.x + dx, start.y + dy))
            }
            onReleased: {
                if (!moved && !held) pip.host.showMap()
                if (moved) {
                    pip.corner = brain.nearestCorner(placement)
                    pip.save()
                }
                moved = false
                held = false
            }
            onCanceled: { moved = false; held = false }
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
        // corner nearest the screen's edge stays put.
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
            property point anchor
            property int start
            onPressed: event => {
                const point = mapToGlobal(event.x, event.y)
                origin = Qt.point(point.x, point.y)
                last = mapToItem(null, event.x, event.y)
                start = pip.side
                anchor = Qt.point(pip.corner.endsWith("right") ? placement.x + pip.width : placement.x,
                                  pip.corner.startsWith("bottom") ? placement.y + pip.height : placement.y)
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
                placement.x = pip.corner.endsWith("right") ? anchor.x - pip.side : anchor.x
                placement.y = pip.corner.startsWith("bottom") ? anchor.y - pip.side : anchor.y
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
