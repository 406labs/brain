import QtQuick

// The memories an agent is using right now. Shared by every view of the
// memory map so they light the same nodes and fade together.
QtObject {
    id: live
    required property var host
    property var ids: []
    property string agent: ""
    property bool automatic: false
    property string kind: ""
    property var pendingWrites: []
    property alias holdTime: expire.interval
    readonly property color color: kind === "learned" ? host.healthy :
                                    kind === "updated" ? (host.dark ? "#d19aff" : "#8242cc") : (host.dark ? "#ffab69" : "#e55512")
    readonly property string summary: ids.length ? agent + " " + kind + " " + ids.length + (ids.length === 1 ? " memory" : " memories") : ""
    // Views reveal and pulse on this rather than on ids, which a repeat access can leave unchanged.
    signal accessed()

    function show(source, list, delivery, change = "") {
        kind = change || (delivery ? "recalled" : "looked up")
        automatic = delivery
        agent = source === "cli" ? "CLI" : host.caption(source)
        ids = list
        expire.restart()
        accessed()
    }
    function nextWrite() {
        if (ids.length) return
        while (pendingWrites.length) {
            const event = pendingWrites.shift()
            const shown = event.ids.filter(id => host.library.some(m => m.id === id && m.sensitivity === "normal"))
            if (shown.length && !host.brainPaused && Date.now() - event.at < 15000) {
                show(event.agent, shown, false, event.kind)
                return
            }
        }
    }

    property Timer expire: Timer {
        id: expire
        interval: 4200
        onTriggered: { live.ids = []; live.nextWrite() }
    }
    property Connections events: Connections {
        target: brain
        function onRecalled(agent, ids) { live.show(agent, ids, true) }
        function onLookedUp(agent, ids) { live.show(agent, ids, false) }
        function onAgentWrite(agent, ids, updated) {
            live.pendingWrites.push({agent, ids, kind: updated ? "updated" : "learned", at: Date.now()})
            if (live.pendingWrites.length > 4) live.pendingWrites.shift()
            Qt.callLater(live.nextWrite)
        }
    }
}
