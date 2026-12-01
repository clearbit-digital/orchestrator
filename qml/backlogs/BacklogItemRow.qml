pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// One backlog item: drag handle, number, status pill, title (+ details preview), agent, time and
// hover actions. Expands to show details, the agent's result and every action; inline editing.
//   BacklogItemRow { item: modelData; number: index + 1; onAction: (name) => … }
// actions: approve | reject | run | retry | skip | unskip | remove | openAgent | top | up | down | bottom
Rectangle {
    id: row
    property var item: ({})
    property int number: 1
    property int count: 1
    property bool expanded: false
    property bool draggable: true
    property bool editing: false
    readonly property bool dragging: grip.drag.active
    readonly property string status: item.status || "todo"
    readonly property var agent: item.agentId ? (App.agents.count, App.agentById(item.agentId)) : null
    readonly property bool hovered: hov.hovered || menu.opened
    readonly property bool proposed: status === "proposed"
    signal toggleRequested()
    signal action(string name)
    signal saveRequested(string title, string details)
    signal dragFinished()

    function tintFor(s) {
        switch (s) {
        case "running": return Theme.busy
        case "done": return Theme.success
        case "failed": return Theme.danger
        default: return Theme.textMuted
        }
    }
    function startEdit() {
        editTitle.text = item.title || ""
        editDetails.text = item.details || ""
        editing = true
        if (!expanded) toggleRequested()
        Qt.callLater(() => editTitle.forceActiveFocus())
    }
    function commitEdit() {
        if (editTitle.text.trim() === "") return
        saveRequested(editTitle.text.trim(), editDetails.text.trim())
        editing = false
    }

    implicitHeight: col.implicitHeight
    radius: Theme.r3
    color: dragging ? Theme.surfaceRaised : expanded ? Theme.surface : hovered ? Theme.alpha("#ffffff", 0.025) : "transparent"
    border.color: dragging ? Theme.borderStrong : expanded ? Theme.border : "transparent"
    Behavior on color { ColorAnimation { duration: Theme.durFast } }
    Shadow { visible: row.dragging; radius: Theme.r3; layers: 5; strength: 0.08; offsetY: 4 }

    HoverHandler { id: hov }

    AppMenu {
        id: menu
        AppMenuItem { visible: row.proposed; height: visible ? implicitHeight : 0; text: "Approve"; iconName: "check"; onTriggered: row.action("approve") }
        AppMenuItem { visible: row.proposed; height: visible ? implicitHeight : 0; text: "Reject"; iconName: "x"; onTriggered: row.action("reject") }
        AppMenuItem {
            text: "Run now"
            iconName: "play"
            enabled: row.status === "todo"
            onTriggered: row.action("run")
        }
        AppMenuItem {
            text: row.status === "done" ? "Run again" : "Retry"
            iconName: "rotate-ccw"
            enabled: row.status === "failed" || row.status === "done"
            onTriggered: row.action("retry")
        }
        AppMenuItem {
            text: row.status === "skipped" ? "Back to to-do" : "Skip"
            iconName: "skip-forward"
            enabled: row.status === "todo" || row.status === "failed" || row.status === "skipped"
            onTriggered: row.action(row.status === "skipped" ? "unskip" : "skip")
        }
        AppMenuItem {
            text: "Open agent"
            iconName: "bot"
            enabled: row.agent !== null
            onTriggered: row.action("openAgent")
        }
        AppMenuSeparator {}
        AppMenuItem { text: "Move to top"; iconName: "chevron-up"; enabled: row.number > 1; onTriggered: row.action("top") }
        AppMenuItem { text: "Move up"; iconName: "arrow-up"; enabled: row.number > 1; onTriggered: row.action("up") }
        AppMenuItem { text: "Move down"; iconName: "arrow-down"; enabled: row.number < row.count; onTriggered: row.action("down") }
        AppMenuItem { text: "Move to bottom"; iconName: "chevron-down"; enabled: row.number < row.count; onTriggered: row.action("bottom") }
        AppMenuSeparator {}
        AppMenuItem { text: "Edit"; iconName: "pencil"; enabled: row.status !== "running"; onTriggered: row.startEdit() }
        AppMenuItem {
            text: "Remove"
            iconName: "trash"
            danger: true
            enabled: row.status !== "running"
            onTriggered: row.action("remove")
        }
    }

    ColumnLayout {
        id: col
        width: parent.width
        spacing: 0

        // ---- summary line ---------------------------------------------------------------------
        MouseArea {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.PointingHandCursor
            onClicked: (m) => m.button === Qt.RightButton ? menu.popup() : row.toggleRequested()

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 4
                anchors.rightMargin: 8
                spacing: 8

                // drag handle
                MouseArea {
                    id: grip
                    Layout.preferredWidth: 16
                    Layout.fillHeight: true
                    enabled: row.draggable
                    cursorShape: row.draggable ? (drag.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor) : Qt.ArrowCursor
                    drag.target: row.draggable ? row : null
                    drag.axis: Drag.YAxis
                    onReleased: if (row.draggable) row.dragFinished()   // the view ignores a drop at the same index
                    Icon {
                        anchors.centerIn: parent
                        name: "grip-vertical"
                        size: 14
                        color: grip.containsMouse || row.dragging ? Theme.textMuted : Theme.textFaint
                        opacity: row.draggable && (row.hovered || row.dragging) ? 1 : 0
                        Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
                    }
                    hoverEnabled: true
                }
                Text {
                    Layout.preferredWidth: 20
                    horizontalAlignment: Text.AlignRight
                    text: row.number
                    color: Theme.textFaint
                    font.pixelSize: 11
                    font.family: Theme.fontMono
                }
                BacklogStatusPill {
                    Layout.preferredWidth: 78
                    status: row.status
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        id: titleText
                        Layout.preferredWidth: implicitWidth
                        Layout.minimumWidth: Math.min(implicitWidth, 80)
                        text: row.item.title || ""
                        color: row.status === "skipped" ? Theme.textFaint : row.status === "done" ? Theme.textSecondary : Theme.text
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        font.strikeout: row.status === "skipped"
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: !row.expanded && (row.item.details || "") !== ""
                        text: Fmt.oneLine(row.item.details)
                        color: Theme.textFaint
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Item { Layout.fillWidth: true; visible: row.expanded || (row.item.details || "") === "" }
                }

                Badge {
                    visible: (row.item.attempts || 0) > 1
                    text: "×" + row.item.attempts
                    tint: row.status === "failed" ? Theme.danger : Theme.textMuted
                    Tip { visible: parent.visible && attemptsHov.hovered; text: row.item.attempts + " attempts" }
                    HoverHandler { id: attemptsHov }
                }
                ChipButton {
                    visible: row.agent !== null && !row.hovered
                    Layout.maximumWidth: 150
                    iconName: "bot"
                    tint: row.status === "running" ? Theme.busy : Theme.textFaint
                    textColor: hovered ? Theme.text : Theme.textMuted
                    text: row.agent ? row.agent.name : ""
                    tip: "Open agent"
                    onClicked: row.action("openAgent")
                }
                ChipButton {
                    visible: row.proposed && (row.item.proposedBy || "") !== "" && !row.hovered
                    Layout.maximumWidth: 150
                    iconName: "bot"
                    tint: Theme.orch
                    textColor: Theme.textMuted
                    text: row.item.proposedBy || ""
                    tip: "Proposed by " + (row.item.proposedBy || "an agent") + " — approve it to queue it"
                    onClicked: row.toggleRequested()
                }
                Text {
                    visible: !row.hovered && Fmt.valid(row.item.updatedAt)
                    text: Fmt.ago(row.item.updatedAt)
                    color: Theme.textFaint
                    font.pixelSize: 11
                }

                // hover actions
                Row {
                    visible: row.hovered
                    spacing: 0
                    IconBtn {
                        visible: row.proposed
                        boxSize: 26
                        iconSize: 14
                        iconName: "check"
                        iconColor: Theme.success
                        tip: "Approve — queue it"
                        onClicked: row.action("approve")
                    }
                    IconBtn {
                        visible: row.proposed
                        boxSize: 26
                        iconSize: 14
                        iconName: "x"
                        tip: "Reject — remove it"
                        onClicked: row.action("reject")
                    }
                    IconBtn {
                        visible: row.status === "todo"
                        boxSize: 26
                        iconSize: 14
                        iconName: "play"
                        tip: "Run now"
                        onClicked: row.action("run")
                    }
                    IconBtn {
                        visible: row.status === "failed" || row.status === "done"
                        boxSize: 26
                        iconSize: 14
                        iconName: "rotate-ccw"
                        tip: row.status === "done" ? "Run again" : "Retry"
                        onClicked: row.action("retry")
                    }
                    IconBtn {
                        visible: row.status === "todo" || row.status === "failed"
                        boxSize: 26
                        iconSize: 14
                        iconName: "skip-forward"
                        tip: "Skip"
                        onClicked: row.action("skip")
                    }
                    IconBtn {
                        visible: row.agent !== null
                        boxSize: 26
                        iconSize: 14
                        iconName: "bot"
                        tip: "Open agent" + (row.agent ? " · " + row.agent.name : "")
                        onClicked: row.action("openAgent")
                    }
                    IconBtn {
                        boxSize: 26
                        iconSize: 14
                        iconName: "more"
                        tip: "More"
                        onClicked: menu.popup(this, width - menu.implicitWidth, height + 4)
                    }
                }
                Icon {
                    name: "chevron-down"
                    size: 14
                    color: Theme.textFaint
                    rotation: row.expanded ? 180 : 0
                    Behavior on rotation { NumberAnimation { duration: Theme.dur } }
                }
            }
        }

        // ---- expanded body ---------------------------------------------------------------------
        ColumnLayout {
            visible: row.expanded
            Layout.fillWidth: true
            Layout.leftMargin: 56
            Layout.rightMargin: 16
            Layout.bottomMargin: 14
            spacing: 10

            // details (read)
            Loader {
                Layout.fillWidth: true
                active: row.expanded && !row.editing
                visible: active
                sourceComponent: (row.item.details || "") !== "" ? detailsC : noDetailsC
                Component {
                    id: detailsC
                    MarkdownView {
                        markdown: row.item.details
                        textColor: Theme.textSecondary
                    }
                }
                Component {
                    id: noDetailsC
                    Text {
                        text: "No details — the expert gets just the title."
                        color: Theme.textFaint
                        font.pixelSize: 12
                        font.italic: true
                    }
                }
            }

            // details (edit)
            ColumnLayout {
                visible: row.editing
                Layout.fillWidth: true
                spacing: 8
                Field {
                    id: editTitle
                    Layout.fillWidth: true
                    placeholderText: "Title"
                    Keys.onReturnPressed: row.commitEdit()
                    Keys.onEscapePressed: row.editing = false
                }
                AreaField {
                    id: editDetails
                    Layout.fillWidth: true
                    minHeight: 80
                    maxHeight: 220
                    placeholderText: "Details, acceptance criteria, file paths… (markdown)"
                    onSubmitted: row.commitEdit()
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Item { Layout.fillWidth: true }
                    Btn { small: true; variant: "ghost"; text: "Cancel"; onClicked: row.editing = false }
                    Btn {
                        small: true
                        variant: "primary"
                        text: "Save"
                        shortcutHint: "Ctrl+Enter"
                        enabled: editTitle.text.trim() !== ""
                        onClicked: row.commitEdit()
                    }
                }
            }

            // result
            Rectangle {
                visible: (row.item.result || "") !== "" || row.status === "running"
                Layout.fillWidth: true
                implicitHeight: resCol.implicitHeight + 20
                radius: Theme.r3
                color: Theme.bgInset
                border.color: row.status === "failed" ? Theme.alpha(Theme.danger, 0.3) : Theme.border
                ColumnLayout {
                    id: resCol
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 6
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Icon {
                            name: row.status === "failed" ? "alert-circle" : row.status === "running" ? "activity" : "check-circle"
                            size: 13
                            color: row.tintFor(row.status)
                        }
                        Text {
                            text: row.status === "failed" ? "Error" : row.status === "running" ? "In progress" : "Result"
                            color: Theme.textSecondary
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                        Text {
                            Layout.fillWidth: true
                            text: row.agent ? "from " + row.agent.name : ""
                            color: Theme.textFaint
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        IconBtn {
                            visible: (row.item.result || "") !== ""
                            boxSize: 22
                            iconSize: 13
                            iconName: "copy"
                            tip: "Copy result"
                            onClicked: { App.copyToClipboard(row.item.result); Store.toast("Result copied", "", "", "success") }
                        }
                    }
                    Text {
                        visible: row.status === "running" && (row.item.result || "") === ""
                        Layout.fillWidth: true
                        text: row.agent && row.agent.statusText ? row.agent.statusText : "The agent is working on this item…"
                        color: Theme.textMuted
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Flickable {
                        visible: (row.item.result || "") !== ""
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(260, resMd.implicitHeight)
                        contentHeight: resMd.implicitHeight
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        interactive: contentHeight > height
                        ScrollBar.vertical: AppScrollBar {}
                        MarkdownView {
                            id: resMd
                            width: parent.width - 10
                            markdown: row.item.result || ""
                            textColor: row.status === "failed" ? Theme.text : Theme.textSecondary
                        }
                    }
                }
            }

            // actions
            RowLayout {
                visible: !row.editing
                Layout.fillWidth: true
                spacing: 6
                Btn {
                    visible: row.proposed
                    small: true
                    variant: "primary"
                    iconName: "check"
                    text: "Approve"
                    onClicked: row.action("approve")
                }
                Btn {
                    visible: row.proposed
                    small: true
                    variant: "ghost"
                    iconName: "x"
                    text: "Reject"
                    onClicked: row.action("reject")
                }
                Btn {
                    visible: row.status === "todo"
                    small: true
                    iconName: "play"
                    text: "Run now"
                    onClicked: row.action("run")
                }
                Btn {
                    visible: row.status === "failed" || row.status === "done"
                    small: true
                    iconName: "rotate-ccw"
                    text: row.status === "done" ? "Run again" : "Retry"
                    onClicked: row.action("retry")
                }
                Btn {
                    visible: row.agent !== null
                    small: true
                    iconName: "bot"
                    text: "Open agent"
                    onClicked: row.action("openAgent")
                }
                Btn {
                    visible: row.status === "todo" || row.status === "failed" || row.status === "skipped"
                    small: true
                    variant: "ghost"
                    iconName: "skip-forward"
                    text: row.status === "skipped" ? "Unskip" : "Skip"
                    onClicked: row.action(row.status === "skipped" ? "unskip" : "skip")
                }
                Btn {
                    visible: row.status !== "running"
                    small: true
                    variant: "ghost"
                    iconName: "pencil"
                    text: "Edit"
                    onClicked: row.startEdit()
                }
                Item { Layout.fillWidth: true }
                Text {
                    text: (row.item.attempts || 0) > 0 ? Fmt.plural(row.item.attempts, "attempt") + " · updated " + Fmt.ago(row.item.updatedAt)
                        : row.proposed ? "Proposed by " + (row.item.proposedBy || "an agent") + " " + Fmt.ago(row.item.updatedAt)
                        : "Added " + Fmt.ago(row.item.updatedAt)
                    color: Theme.textFaint
                    font.pixelSize: 11
                }
                IconBtn {
                    visible: row.status !== "running" && !row.proposed
                    boxSize: 26
                    iconSize: 14
                    iconName: "trash"
                    tip: "Remove item"
                    hoverColor: Theme.alpha(Theme.danger, 0.14)
                    iconColor: hovered ? Theme.danger : Theme.textMuted
                    onClicked: row.action("remove")
                }
            }
        }
    }
}
