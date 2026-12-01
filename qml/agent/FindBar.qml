import QtQuick
import QtQuick.Controls
import Orchestrator

// Find in this conversation. Sits over the transcript; the view owns the matches and the jumps.
Rectangle {
    id: bar
    // The transcript it searches and jumps in (null: nothing to find in).
    property var view: null
    // 0 until the first debounced search comes back, so a fresh query doesn't read "0 / 3".
    property bool searched: false
    readonly property int total: view ? view.matches.length : 0
    readonly property int pos: view ? view.matchIndex + 1 : 0

    // The view clears its matches so the delegate highlight goes away with the bar.
    signal closed()

    implicitHeight: 38
    radius: Theme.r4
    color: Theme.surfaceRaised
    border.color: Theme.borderStrong
    Shadow { radius: Theme.r4; layers: 4; strength: 0.12; offsetY: 4; step: 2 }

    function open() {
        visible = true
        Qt.callLater(() => field.forceActiveFocus())
    }
    function close() { visible = false; closed() }

    function run() {
        if (!view) {
            searched = false
            return
        }
        view.runSearch(field.text)
        searched = field.text !== ""
    }
    function step(forward) {
        if (!view || bar.total === 0)
            return
        view.stepMatch(forward ? 1 : -1)
    }

    // Typing re-searches the whole transcript, so it waits for a pause.
    Timer { id: debounce; interval: 150; onTriggered: bar.run() }

    // A new turn may match rows it didn't before — the list refreshes, the view stays where it is.
    Connections {
        target: view && view.agent ? view.agent.transcript : null
        function onCountChanged() { if (bar.visible) debounce.restart() }
    }

    Row {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 6
        spacing: 4

        Field {
            id: field
            width: parent.width - 176
            anchors.verticalCenter: parent.verticalCenter
            iconName: "search"
            placeholderText: "Find in conversation"
            selectByMouse: true
            onTextEdited: debounce.restart()
            Keys.onEscapePressed: bar.close()
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (field.text !== "" && !bar.searched) {
                        debounce.stop()
                        bar.run()   // an explicit search jumps straight to its first match
                    } else {
                        bar.step(!(event.modifiers & Qt.ShiftModifier))
                    }
                    event.accepted = true
                } else if (event.key === Qt.Key_F3) {
                    bar.step(!(event.modifiers & Qt.ShiftModifier))
                    event.accepted = true
                }
            }
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            width: 72
            horizontalAlignment: Text.AlignHCenter
            text: !bar.searched ? "" : bar.total === 0 ? "No results" : bar.pos + " / " + bar.total
            color: bar.searched && bar.total === 0 ? Theme.textMuted : Theme.textSecondary
            font.pixelSize: 12
            font.family: Theme.fontMono
            elide: Text.ElideRight
        }

        IconBtn {
            anchors.verticalCenter: parent.verticalCenter
            boxSize: 26
            iconSize: 14
            iconName: "chevron-up"
            enabled: bar.total > 0
            tip: "Previous match (Shift+Enter)"
            onClicked: bar.step(false)
        }
        IconBtn {
            anchors.verticalCenter: parent.verticalCenter
            boxSize: 26
            iconSize: 14
            iconName: "chevron-down"
            enabled: bar.total > 0
            tip: "Next match (Enter)"
            onClicked: bar.step(true)
        }
        IconBtn {
            anchors.verticalCenter: parent.verticalCenter
            boxSize: 26
            iconSize: 14
            iconName: "x"
            tip: "Close (Esc)"
            onClicked: { field.text = ""; bar.close() }
        }
    }
}