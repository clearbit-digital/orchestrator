import QtQuick
import QtQuick.Controls
import QtQml.Models
import Orchestrator

// The conversation. Sticks to the bottom while streaming unless the user scrolls up.
ListView {
    id: lv
    property var agent: null
    property bool stick: true
    property bool _auto: false
    readonly property real columnWidth: Math.max(320, Math.min(Theme.contentMax, width - 64))
    readonly property real columnX: Math.round((width - columnWidth) / 2)
    readonly property bool nearEnd: contentHeight <= height || (contentY - originY + height >= contentHeight - 40)

    // Find (Ctrl+F). The bar drives these; `matchRow` is what the delegates highlight.
    property var matches: []
    property int matchIndex: -1
    readonly property int matchRow: matchIndex >= 0 && matchIndex < matches.length ? matches[matchIndex] : -1

    function runSearch(query) {
        matches = agent && query !== "" ? agent.transcript.search(query) : []
        matchIndex = matches.length ? 0 : -1
        goToMatch()
    }
    // A hit of Search all chats: the row is highlighted like the current find match.
    function showRow(row) {
        matches = [row]
        matchIndex = 0
        goToMatch()
    }
    function clearMatches() { matches = []; matchIndex = -1 }
    function stepMatch(delta) {
        if (matches.length === 0)
            return
        matchIndex = (matchIndex + delta + matches.length) % matches.length
        goToMatch()
    }
    function goToMatch() {
        if (matchRow < 0)
            return
        stick = false   // the find bar is where the user wants to be, not the live tail
        positionViewAtIndex(matchRow, ListView.Center)
    }
    // The closest prompt above the top of the view — "Alt+Up", to scroll back to what you asked.
    function jumpToPreviousUser() {
        if (!agent)
            return
        let top = indexAt(width / 2, contentY + 4)
        if (top < 0) top = indexAt(width / 2, contentY + 24)
        const row = agent.transcript.previousUserRow(top < 0 ? agent.transcript.count : top)
        if (row < 0)
            return
        stick = false
        positionViewAtIndex(row, ListView.Center)
    }

    function toEnd() {
        if (!stick)     // a queued call (Qt.callLater) must not undo a scroll-up made since it was queued
            return
        _auto = true
        positionViewAtEnd()
        _auto = false
    }
    function jumpToLatest() {
        stick = true
        toEnd()
        settle.restart()
    }

    model: agent ? agent.transcript : null
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    cacheBuffer: 2400
    reuseItems: false
    ScrollBar.vertical: AppScrollBar { id: vbar }

    // AgentView keeps hidden views of recent agents around; they catch up when shown again.
    onAgentChanged: { stick = true; clearMatches(); Qt.callLater(toEnd); settle.restart() }
    onVisibleChanged: if (visible && stick) { Qt.callLater(toEnd); settle.restart() }
    onCountChanged: if (stick && visible) Qt.callLater(toEnd)
    onContentHeightChanged: if (stick && visible) Qt.callLater(toEnd)
    onHeightChanged: if (stick && visible) Qt.callLater(toEnd)
    onContentYChanged: if (!_auto && (moving || vbar.pressed)) stick = nearEnd
    onMovementEnded: stick = nearEnd

    // Mouse wheel / touchpad. Flickable's own wheel handling only reports `moving` after the next
    // frame, by which time a streaming update has already snapped the view back to the bottom, so
    // scrolling up stopped working while an agent was busy. Handle it here: scrolling up lets go of
    // the bottom immediately, and the distance per notch is fixed instead of flick-velocity based.
    readonly property real wheelStep: 64 // px per mouse-wheel notch
    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        orientation: Qt.Vertical
        onWheel: event => {
            const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y / 120 * lv.wheelStep
            if (dy === 0)
                return
            lv.cancelFlick()
            if (dy > 0)
                lv.stick = false
            const top = lv.originY
            const bottom = Math.max(top, lv.originY + lv.contentHeight - lv.height)
            lv.contentY = Math.max(top, Math.min(bottom, lv.contentY - dy))
            if (dy < 0)
                lv.stick = lv.nearEnd
        }
    }

    Timer {
        id: settle
        interval: 120
        repeat: true
        property int n: 0
        onRunningChanged: if (running) n = 0
        onTriggered: {
            if (lv.stick && lv.visible) lv.toEnd()
            if (++n >= 5) stop()
        }
    }

    header: Item { width: lv.width; height: 20 }

    footer: Item {
        width: lv.width
        height: working.visible ? 56 : 28
        Row {
            id: working
            visible: lv.agent !== null && lv.agent.busy
            x: lv.columnX + 36
            y: 10
            spacing: 10
            Spinner {
                visible: lv.agent && lv.agent.status !== "waiting"
                size: 14
                color: Theme.busy
                anchors.verticalCenter: parent.verticalCenter
            }
            Icon {
                visible: lv.agent && lv.agent.status === "waiting"
                name: "shield-alert"
                size: 14
                color: Theme.warning
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                width: Math.min(implicitWidth, lv.columnWidth - 160)
                text: lv.agent ? (lv.agent.statusText || Theme.statusLabel(lv.agent.status)) : ""
                color: lv.agent && lv.agent.status === "waiting" ? Theme.warning : Theme.textMuted
                font.pixelSize: 13
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
                property AmbientUse _clock: AmbientUse { active: working.visible }
                opacity: _clock.active ? 1 - 0.45 * Ambient.wave(1.8) : 1
            }
            Text {
                visible: lv.agent && lv.agent.queuedCount > 0
                text: lv.agent ? "· " + lv.agent.queuedCount + " queued" : ""
                color: Theme.textFaint
                font.pixelSize: 13
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    delegate: DelegateChooser {
        role: "kind"
        DelegateChoice { roleValue: "user"; UserItem {} }
        DelegateChoice { roleValue: "assistant"; AssistantItem {} }
        DelegateChoice { roleValue: "thinking"; ThinkingItem {} }
        DelegateChoice { roleValue: "tool"; ToolItem {} }
        DelegateChoice { roleValue: "permission"; PermissionItem {} }
        DelegateChoice { roleValue: "bus"; BusItem {} }
        DelegateChoice { roleValue: "error"; ErrorItem {} }
        DelegateChoice { roleValue: "result"; ResultItem {} }
        DelegateChoice { SystemItem {} }
    }
}
