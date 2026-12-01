import QtQuick
import QtQuick.Layouts
import Orchestrator

// Tabbed embedded terminals. Panes stay alive while hidden.
Rectangle {
    id: area
    color: Theme.bgInset

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // tab strip
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            color: Theme.bgSidebar
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
            Row {
                anchors.left: parent.left
                anchors.leftMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4
                Repeater {
                    model: Store.terminals
                    delegate: Rectangle {
                        id: tab
                        required property string tid
                        required property string title
                        required property bool running
                        required property string kind
                        readonly property bool current: Store.currentTerminal === tid
                        width: tabRow.implicitWidth + 20
                        height: 28
                        radius: Theme.r2
                        color: current ? Theme.surfaceActive : tabMa.containsMouse ? Theme.hover : "transparent"
                        border.color: current ? Theme.borderStrong : "transparent"
                        MouseArea {
                            id: tabMa
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                            onClicked: (m) => m.button === Qt.MiddleButton ? Store.closeTerminal(tab.tid) : Store.showTerminal(tab.tid)
                        }
                        Row {
                            id: tabRow
                            anchors.centerIn: parent
                            spacing: 7
                            Rectangle {
                                width: 6; height: 6; radius: Theme.rad(3)
                                color: tab.running ? Theme.success : Theme.textFaint
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                width: Math.min(implicitWidth, 200)
                                elide: Text.ElideRight
                                text: tab.title
                                color: tab.current ? Theme.text : Theme.textMuted
                                font.pixelSize: 12
                                font.weight: tab.current ? Font.DemiBold : Font.Medium
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Icon {
                                name: "x"
                                size: 12
                                color: closeMa.containsMouse ? Theme.text : Theme.textFaint
                                visible: tabMa.containsMouse || tab.current
                                anchors.verticalCenter: parent.verticalCenter
                                MouseArea {
                                    id: closeMa
                                    anchors.fill: parent
                                    anchors.margins: -4
                                    hoverEnabled: true
                                    onClicked: Store.closeTerminal(tab.tid)
                                }
                            }
                        }
                    }
                }
                IconBtn {
                    boxSize: 28
                    iconName: "plus"
                    tip: "New shell"
                    shortcut: "Ctrl+T"
                    onClicked: Store.openShell()
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Repeater {
                model: Store.terminals
                delegate: TerminalPane {
                    anchors.fill: parent
                    visible: Store.currentTerminal === tid
                }
            }
            EmptyState {
                visible: Store.terminals.count === 0
                anchors.centerIn: parent
                iconName: "square-terminal"
                title: "No terminals open"
                body: "Open a shell with Ctrl+T, or open an agent's session interactively from its header."
            }
        }
    }
}
