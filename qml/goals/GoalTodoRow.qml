pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// One goal todo: status icon (pending · in_progress animated · done · failed · dropped), text, note on hover /
// click to expand. Todos the user added (todo.byUser) get a "you" tag. Parallel goals: the worker agent
// doing it (open it), its report (click to expand) and, for open todos, starting its worker by hand.
//   GoalTodoRow { todo: modelData; startEnabled: true; onOpenAgentRequested: (id) => …; onStartRequested: (id) => … }
MouseArea {
    id: r
    property var todo: ({})
    property bool expanded: false
    property bool startEnabled: false        // parallel goal, not finished: offer "start now"
    readonly property string status: todo.status || "pending"
    readonly property bool byUser: todo.byUser === true
    readonly property string text: todo.text || ""
    readonly property bool hasNote: (todo.note || "") !== "" || (todo.report || "") !== ""
    readonly property string agentId: todo.agentId || ""
    readonly property bool canStart: r.startEnabled && (r.status === "pending" || r.status === "failed")
    signal openAgentRequested(string agentId)
    signal startRequested(string todoId)

    implicitHeight: col.implicitHeight + 10
    hoverEnabled: true
    cursorShape: hasNote ? Qt.PointingHandCursor : Qt.ArrowCursor
    onClicked: if (hasNote) expanded = !expanded

    Rectangle {
        anchors.fill: parent
        radius: Theme.r2
        color: r.status === "in_progress" ? Theme.alpha(Theme.busy, 0.07) : r.containsMouse && r.hasNote ? Theme.hover : "transparent"
        border.color: r.status === "in_progress" ? Theme.alpha(Theme.busy, 0.22) : "transparent"
    }

    ColumnLayout {
        id: col
        x: 8
        y: 5
        width: parent.width - 16
        spacing: 3
        RowLayout {
            Layout.fillWidth: true
            spacing: 9
            Item {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 1
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                // pending: dashed ring
                Icon {
                    anchors.centerIn: parent
                    visible: r.status === "pending"
                    name: "circle-dashed"
                    size: 15
                    color: Theme.textFaint
                }
                // in progress: spinning ring with a solid core
                Item {
                    anchors.fill: parent
                    visible: r.status === "in_progress"
                    Spinner { anchors.centerIn: parent; size: 15; color: Theme.busy }
                    Rectangle { anchors.centerIn: parent; width: 5; height: 5; radius: Theme.rad(2.5); color: Theme.busy }
                }
                // done
                Rectangle {
                    anchors.centerIn: parent
                    visible: r.status === "done"
                    width: 15
                    height: 15
                    radius: Theme.rad(7.5)
                    color: Theme.success
                    Icon { anchors.centerIn: parent; name: "check"; size: 11; color: "#0d0e11" }
                }
                // failed
                Rectangle {
                    anchors.centerIn: parent
                    visible: r.status === "failed"
                    width: 15
                    height: 15
                    radius: Theme.rad(7.5)
                    color: Theme.danger
                    Icon { anchors.centerIn: parent; name: "x"; size: 10; color: "#0d0e11" }
                }
                // dropped
                Rectangle {
                    anchors.centerIn: parent
                    visible: r.status === "dropped"
                    width: 15
                    height: 15
                    radius: Theme.rad(7.5)
                    color: "transparent"
                    border.color: Theme.textDisabled
                    Icon { anchors.centerIn: parent; name: "minus"; size: 10; color: Theme.textFaint }
                }
            }
            Text {
                Layout.fillWidth: true
                text: r.text
                color: r.status === "done" ? Theme.textMuted : r.status === "dropped" ? Theme.textFaint
                     : r.status === "in_progress" ? Theme.text : Theme.textSecondary
                font.pixelSize: 12
                font.weight: r.status === "in_progress" ? Font.DemiBold : Font.Normal
                font.strikeout: r.status === "dropped"
                wrapMode: Text.Wrap
                lineHeight: 1.15
            }
            Badge {
                Layout.alignment: Qt.AlignTop
                visible: r.byUser
                text: "you"
                tint: Theme.accent
            }
            IconBtn {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: -4
                visible: r.canStart
                boxSize: 20
                iconSize: 12
                iconName: "play"
                tip: "Start this todo now — its own worker, ignoring the block order and the parallel limit"
                onClicked: r.startRequested(r.todo.id || "")
            }
            IconBtn {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: -4
                visible: r.agentId !== "" && App.agentById(r.agentId) !== null
                boxSize: 20
                iconSize: 12
                iconName: "bot"
                tip: "Open the worker doing this todo"
                onClicked: r.openAgentRequested(r.agentId)
            }
            Icon {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 1
                visible: r.hasNote
                name: r.expanded ? "chevron-up" : "message-square"
                size: 12
                color: r.containsMouse || r.expanded ? Theme.textMuted : Theme.textDisabled
            }
        }
        Text {
            visible: r.expanded && (r.todo.note || "") !== ""
            Layout.fillWidth: true
            Layout.leftMargin: 25
            text: r.todo.note || ""
            color: Theme.textMuted
            font.pixelSize: 11
            font.italic: true
            wrapMode: Text.Wrap
        }
        Text {
            visible: r.expanded && (r.todo.report || "") !== ""
            Layout.fillWidth: true
            Layout.leftMargin: 25
            text: "Report: " + (r.todo.report || "")
            color: r.status === "failed" ? Theme.danger : Theme.textMuted
            font.pixelSize: 11
            wrapMode: Text.Wrap
            maximumLineCount: 12
            elide: Text.ElideRight
        }
    }
    Tip {
        visible: r.hasNote && !r.expanded && r.containsMouse
        text: (r.todo.note || "") !== "" ? r.todo.note : "Click for the worker's report"
    }
}
