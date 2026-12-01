pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// "Ask an agent for screenshots…": pick an agent, describe what to capture →
// App.workspace.requestScreenshots(agentId, what). They land in the gallery with captions.
//   RequestScreenshotsDialog { id: ask }   …   ask.openFor(projectPath, agentId)
ModalDialog {
    id: dlg
    property string projectPath: ""          // prefer agents in this project ("" = any)
    property string agentId: ""
    property int rev: 0
    signal requested(string agentId)

    readonly property var agents: {
        rev
        const list = []
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            list.push(a)
        }
        const rank = (a) => (projectPath !== "" && a.projectPath === projectPath ? 0 : 2) + (a.alive ? 0 : 1)
        return list.sort((a, b) => rank(a) - rank(b))
    }
    readonly property var selected: { rev; return agentId ? App.agentById(agentId) : null }
    readonly property bool canSend: selected !== null && whatArea.text.trim() !== ""

    function openFor(project, preselect) {
        projectPath = project || ""
        rev++
        agentId = preselect || ""
        if (agentId === "" && agents.length > 0) {
            const alive = agents.filter(a => a.alive && (projectPath === "" || a.projectPath === projectPath))
            agentId = (alive.length > 0 ? alive[0] : agents[0]).id
        }
        whatArea.text = ""
        open()
    }
    function send() {
        if (!canSend) return
        App.workspace.requestScreenshots(agentId, whatArea.text.trim())
        Store.toast("Asked " + selected.name + " for screenshots", "They'll appear here as the agent saves them.", agentId, "success")
        close()
        requested(agentId)
    }

    title: "Ask an agent for screenshots"
    subtitle: "The agent captures what you describe and saves each shot to the project's gallery with a caption."
    iconName: "camera"
    iconTint: Theme.info
    width: 600
    onOpened: whatArea.area.forceActiveFocus()

    Shortcut {
        enabled: dlg.opened
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.send()
    }

    FormRow {
        label: "Agent"
        hint: dlg.projectPath !== "" ? "agents in " + Ui.fileName(dlg.projectPath) + " first" : ""
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.min(agentList.contentHeight, 214) + 8
            radius: Theme.r3
            color: Theme.bgInset
            border.color: Theme.border
            ListView {
                id: agentList
                anchors.fill: parent
                anchors.margins: 4
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                model: dlg.agents
                spacing: 1
                delegate: MouseArea {
                    id: ar
                    required property var modelData
                    readonly property bool isSel: dlg.agentId === modelData.id
                    width: agentList.width
                    height: 38
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: dlg.agentId = modelData.id
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.r2
                        color: ar.isSel ? Theme.alpha(Theme.accent, 0.14) : ar.containsMouse ? Theme.hover : "transparent"
                        border.color: ar.isSel ? Theme.alpha(Theme.accent, 0.45) : "transparent"
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 10
                        spacing: 10
                        EngineMark { engine: ar.modelData.engine; role: ar.modelData.role; size: 22 }
                        Text {
                            Layout.maximumWidth: 240
                            elide: Text.ElideRight
                            text: ar.modelData.name
                            color: Theme.text
                            font.pixelSize: 13
                            font.weight: ar.isSel ? Font.DemiBold : Font.Medium
                        }
                        Text {
                            Layout.fillWidth: true
                            text: ar.modelData.title || Ui.fileName(ar.modelData.projectPath)
                            color: Theme.textFaint
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        StatusDot { status: ar.modelData.status; size: 7 }
                        Text {
                            text: Theme.statusLabel(ar.modelData.status)
                            color: Theme.textMuted
                            font.pixelSize: 11
                        }
                        Icon { visible: ar.isSel; name: "check"; size: 14; color: Theme.accent }
                    }
                }
            }
            Text {
                visible: dlg.agents.length === 0
                anchors.centerIn: parent
                text: "No agents yet — start one first."
                color: Theme.textFaint
                font.pixelSize: 12
            }
        }
    }

    FormRow {
        label: "What to capture"
        AreaField {
            id: whatArea
            Layout.fillWidth: true
            minHeight: 90
            maxHeight: 180
            placeholderText: "e.g. the checkout flow at 375px and 1440px, every step including the error state"
            onSubmitted: dlg.send()
        }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: [
                    "Every screen you changed, before and after",
                    "The new page at 375px, 768px and 1440px",
                    "All states of the dialog: empty, loading, error",
                    "A render of each model from the front and at 45°"
                ]
                delegate: AbstractButton {
                    id: sug
                    required property string modelData
                    implicitHeight: 24
                    implicitWidth: sugText.implicitWidth + 18
                    hoverEnabled: true
                    onClicked: {
                        whatArea.text = whatArea.text.trim() === "" ? sug.modelData : whatArea.text.trim() + "\n" + sug.modelData
                        whatArea.area.forceActiveFocus()
                        whatArea.area.cursorPosition = whatArea.text.length
                    }
                    background: Rectangle {
                        radius: Theme.rad(12)
                        color: sug.hovered ? Theme.surfaceHover : "transparent"
                        border.color: sug.hovered ? Theme.borderStrong : Theme.border
                    }
                    contentItem: Text {
                        id: sugText
                        text: sug.modelData
                        color: sug.hovered ? Theme.text : Theme.textMuted
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }

    Rectangle {
        visible: dlg.selected !== null && !dlg.selected.alive
        Layout.fillWidth: true
        implicitHeight: 34
        radius: Theme.r2
        color: Theme.alpha(Theme.warning, 0.07)
        border.color: Theme.alpha(Theme.warning, 0.25)
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            spacing: 8
            Icon { name: "info"; size: 14; color: Theme.warning }
            Text {
                Layout.fillWidth: true
                text: (dlg.selected ? dlg.selected.name : "") + " is stopped — sending the request resumes its session."
                color: Theme.textSecondary
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }
    }

    footerLeft: [
        Row {
            spacing: 6
            Kbd { keys: "Ctrl+Enter"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to send"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "send"
            text: "Send request"
            enabled: dlg.canSend
            onClicked: dlg.send()
        }
    ]
}
