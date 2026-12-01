import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Settings → Boxes: basebox project boxes (App.boxes). With basebox installed every agent runs in its project's box,
// sealed: no network but its gateway here, which adds your Claude token (never in a box) and lets through only the
// hosts you allow for that box.
Flickable {
    id: tab
    clip: true
    contentHeight: col.implicitHeight + 8
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    readonly property var boxes: App.boxes

    component Row2: RowLayout {
        id: r
        property string label
        property string hint: ""
        default property alias control: holder.data
        Layout.fillWidth: true
        spacing: 16
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text { text: r.label; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
            Text {
                visible: r.hint !== ""
                Layout.fillWidth: true
                text: r.hint
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
        RowLayout { id: holder; spacing: 8 }
    }

    ColumnLayout {
        id: col
        width: tab.width - 12
        spacing: 16

        Text {
            Layout.fillWidth: true
            visible: !tab.boxes.enabled
            text: "basebox isn't installed, so agents run directly on this computer, with everything you can reach."
            color: Theme.textSecondary
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: tab.boxes.enabled
            text: "Every agent runs in its project's basebox box: its own home, its project folder, nothing else of yours. "
                  + "Agents are sealed: they reach the network only through Orchestrator, which adds your Claude account "
                  + "(it never enters a box) and lets through only the hosts you allow for the box."
            color: Theme.textSecondary
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }

        // ---- refused destinations ------------------------------------------------------
        SectionHeader {
            visible: tab.boxes.enabled && tab.boxes.deniedHosts.length > 0
            Layout.fillWidth: true
            text: "Refused"
            detail: "hosts agents tried to reach"
        }
        Repeater {
            model: tab.boxes.enabled ? tab.boxes.deniedHosts : []
            delegate: RowLayout {
                id: denied
                required property var modelData
                Layout.fillWidth: true
                spacing: 8
                Badge { text: denied.modelData.box; iconName: "package"; mono: true }
                Text {
                    Layout.fillWidth: true
                    text: denied.modelData.host + ":" + denied.modelData.port + "  ·  " + denied.modelData.reason + (denied.modelData.count > 1 ? "  ·  " + denied.modelData.count + "×" : "")
                    color: Theme.textSecondary
                    font.family: Theme.fontMono
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
        }
        Btn {
            visible: tab.boxes.enabled && tab.boxes.deniedHosts.length > 0
            small: true
            variant: "ghost"
            text: "Clear the list"
            onClicked: tab.boxes.clearDenied()
        }

        // ---- the boxes ----------------------------------------------------------------
        SectionHeader { visible: tab.boxes.enabled; Layout.fillWidth: true; text: "Boxes" }
        Text {
            visible: tab.boxes.enabled && tab.boxes.boxes.length === 0
            Layout.fillWidth: true
            text: "No project boxes yet. Starting an agent in a project offers to create one."
            color: Theme.textFaint
            font.pixelSize: 12
        }
        Repeater {
            model: tab.boxes.enabled ? tab.boxes.boxes : []
            delegate: Rectangle {
                id: card
                required property var modelData
                Layout.fillWidth: true
                implicitHeight: cardCol.implicitHeight + 24
                radius: Theme.r3
                color: Theme.bgInset
                border.color: Theme.border
                property bool editing: false
                ColumnLayout {
                    id: cardCol
                    x: 12
                    y: 12
                    width: parent.width - 24
                    spacing: 10
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Icon { name: "package"; size: 16; color: card.modelData.color || Theme.textSecondary }
                        Text { text: card.modelData.id; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.files === "private" ? App.shortenPath(card.modelData.inBox) + "  (private, in the box)" : card.modelData.path ? App.shortenPath(card.modelData.path) : "no project folder"
                            color: Theme.textFaint
                            font.family: Theme.fontMono
                            font.pixelSize: 12
                            elide: Text.ElideMiddle
                        }
                        StatusDot { status: card.modelData.running ? "idle" : "stopped" }
                    }
                    Row2 {
                        label: "Work without asking"
                        hint: "Its agents start in bypass mode (no permission prompts). The box is what contains them; changes beyond it still ask you."
                        Toggle {
                            checked: (tab.boxes.boxes, tab.boxes.bypassInBox(card.modelData.id))
                            onToggled: tab.boxes.setBypassInBox(card.modelData.id, checked)
                        }
                    }
                }
            }
        }
    }
}
