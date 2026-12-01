pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Workflow selector for the New Agent dialog: "None" + every workflow, with a
// description preview of the selected one.  Read `workflowId` when creating.
ColumnLayout {
    id: wp
    property string workflowId: ""
    property bool showPreview: true
    property bool showManageLink: true
    readonly property var workflows: App.workspace.workflows
    readonly property var selected: {
        for (let i = 0; i < workflows.length; ++i)
            if (workflows[i].id === workflowId) return workflows[i]
        return null
    }
    signal manageRequested()                 // "Edit workflows…" → open the Workflows page
    signal picked(string workflowId)

    spacing: 8
    Layout.fillWidth: true

    function nameOf(id) {
        if (id === "") return "None"
        for (let i = 0; i < workflows.length; ++i)
            if (workflows[i].id === id) return workflows[i].name
        return id
    }
    function descOf(id) {
        if (id === "") return "No team instructions"
        for (let i = 0; i < workflows.length; ++i)
            if (workflows[i].id === id) return (workflows[i].builtin ? "Built-in · " : "") + (workflows[i].description || "")
        return ""
    }

    Combo {
        id: combo
        Layout.fillWidth: true
        iconName: "workflow"
        popupWidth: Math.max(width, 380)
        model: [""].concat(wp.workflows.map(w => w.id))
        labelFn: (v) => wp.nameOf(v)
        hintFn: (v) => wp.descOf(v)
        currentIndex: Math.max(0, model.indexOf(wp.workflowId))
        onActivated: (i) => {
            wp.workflowId = model[i]
            wp.picked(wp.workflowId)
        }
    }

    Rectangle {
        visible: wp.showPreview && wp.selected !== null
        Layout.fillWidth: true
        implicitHeight: pvCol.implicitHeight + 20
        radius: Theme.r3
        color: Theme.alpha(Theme.orch, 0.06)
        border.color: Theme.alpha(Theme.orch, 0.2)
        ColumnLayout {
            id: pvCol
            x: 12
            y: 10
            width: parent.width - 24
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: wp.selected ? wp.selected.name : ""
                    color: Theme.text
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Badge { visible: wp.selected && wp.selected.builtin === true; text: "Built-in"; tint: Theme.textMuted }
                Text {
                    visible: wp.showManageLink
                    Layout.leftMargin: 4
                    text: "Edit workflows →"
                    color: linkMa.containsMouse ? Theme.text : Theme.textMuted
                    font.pixelSize: 11
                    font.weight: Font.Medium
                    MouseArea {
                        id: linkMa
                        anchors.fill: parent
                        anchors.margins: -4
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: wp.manageRequested()
                    }
                }
            }
            Text {
                Layout.fillWidth: true
                visible: text !== ""
                text: wp.selected ? (wp.selected.description || "") : ""
                color: Theme.textSecondary
                font.pixelSize: 12
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: "Injected into the orchestrator's instructions and passed on to its workers."
                color: Theme.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }
    }
}
