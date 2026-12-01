import QtQuick
import QtQuick.Layouts
import Orchestrator

// Stack of transient notifications (bottom-right). Click a toast to focus its agent.
Item {
    id: host
    width: 360
    height: col.implicitHeight
    property int seq: 0

    ListModel { id: toasts }

    function push(title, body, agentId, level) {
        if (!Store.toastsEnabled && level !== "error") return
        // collapse duplicates
        for (let i = 0; i < toasts.count; ++i)
            if (toasts.get(i).title === title && toasts.get(i).body === body) return
        toasts.append({ tid: ++seq, title: title, body: body || "", agentId: agentId || "", level: level || "info" })
        while (toasts.count > 4) toasts.remove(0)
    }
    function dismiss(tid) {
        for (let i = 0; i < toasts.count; ++i)
            if (toasts.get(i).tid === tid) { toasts.remove(i); return }
    }

    Column {
        id: col
        width: parent.width
        anchors.bottom: parent.bottom
        spacing: 8
        move: Transition { NumberAnimation { properties: "y"; duration: Theme.dur; easing.type: Easing.OutCubic } }
        add: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 160 }
                NumberAnimation { property: "x"; from: 24; to: 0; duration: 200; easing.type: Easing.OutCubic }
            }
        }

        Repeater {
            model: toasts
            delegate: Rectangle {
                id: t
                required property int tid
                required property string title
                required property string body
                required property string agentId
                required property string level
                readonly property color tint: level === "success" ? Theme.success
                                            : level === "warning" || level === "attention" ? Theme.warning
                                            : level === "error" ? Theme.danger : Theme.info
                width: col.width
                height: row.implicitHeight + 24
                radius: Theme.r4
                color: Theme.surfaceRaised
                border.color: Theme.borderStrong
                Shadow { radius: Theme.r4; layers: 5; strength: 0.08; offsetY: 4 }

                Rectangle {
                    x: 1; y: 10
                    width: 3; height: parent.height - 20
                    radius: Theme.rad(1.5)
                    color: t.tint
                }

                MouseArea {
                    id: tma
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: t.agentId !== "" ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: {
                        if (t.agentId !== "") Store.openAgentId(t.agentId)
                        host.dismiss(t.tid)
                    }
                }

                Timer {
                    interval: t.level === "error" || t.level === "attention" ? 9000 : 5000
                    running: !tma.containsMouse
                    onTriggered: host.dismiss(t.tid)
                }

                RowLayout {
                    id: row
                    x: 14
                    y: 12
                    width: parent.width - 22
                    spacing: 10
                    Icon { Layout.alignment: Qt.AlignTop; name: Icons.level(t.level); size: 16; color: t.tint }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            Layout.fillWidth: true
                            text: t.title
                            color: Theme.text
                            font.pixelSize: 13
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            visible: t.body !== ""
                            Layout.fillWidth: true
                            text: t.body
                            color: Theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            elide: Text.ElideRight
                        }
                        Text {
                            visible: t.agentId !== ""
                            text: "Open agent →"
                            color: t.tint
                            font.pixelSize: 11
                            font.weight: Font.Medium
                            topPadding: 2
                        }
                    }
                    IconBtn {
                        Layout.alignment: Qt.AlignTop
                        boxSize: 22
                        iconSize: 13
                        iconName: "x"
                        onClicked: host.dismiss(t.tid)
                    }
                }
            }
        }
    }
}
