import QtQuick
import QtQuick.Layouts
import Orchestrator

// Toolbar of the Mocha window: back / forward, a path bar, search, inspector toggle, window controls.
Rectangle {
    id: tb
    color: "transparent"
    implicitHeight: 52

    function viewLabel() {
        switch (Store.view) {
        case "mission": return "Mission Control"
        case "agent": return App.currentAgent ? App.currentAgent.name : "Mission Control"
        case "terminal": return "Terminals"
        case "workflows": return "Workflows"
        case "experts": return "Experts"
        case "backlogs": return "Backlogs"
        case "screenshots": return "Screenshots"
        case "products": return "Products"
        case "goals": return "Goals"
        case "searchchats": return "Search chats"
        case "cost": return "Cost"
        case "codemap": return "Code map"
        case "project": return "Overview"
        default: return Store.view
        }
    }

    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 10
        spacing: 10

        Row {
            spacing: 2
            BarButton { iconName: "chevron-left"; iconSize: 18; enabled: Store.canGoBack; onClicked: Store.navGo(-1) }
            BarButton { iconName: "chevron-right"; iconSize: 18; enabled: Store.canGoForward; onClicked: Store.navGo(1) }
        }

        // path bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: Theme.field
            border.width: 1
            border.color: Theme.border
            clip: true
            Row {
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: 6
                spacing: 2
                MouseArea {
                    width: root.width + 12
                    height: 24
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: if (Store.currentProject !== "") Store.openProject(Store.currentProject)
                    Rectangle { anchors.fill: parent; color: parent.containsMouse ? Theme.hover : "transparent" }
                    Row {
                        id: root
                        x: 6
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 6
                        Icon { name: "panel-left"; size: 14; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                        Text {
                            text: Store.currentProjectName
                            color: Theme.textMuted
                            font.pixelSize: 13
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
                Text { text: "/"; color: Theme.textFaint; font.pixelSize: 13; anchors.verticalCenter: parent.verticalCenter; leftPadding: 1; rightPadding: 1 }
                Text {
                    text: tb.viewLabel()
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    anchors.verticalCenter: parent.verticalCenter
                    leftPadding: 6
                }
            }
        }

        // search (opens the command palette)
        Rectangle {
            Layout.preferredWidth: 220
            Layout.preferredHeight: 32
            color: Theme.field
            border.width: 1
            border.color: Theme.border
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: Store.paletteRequested() }
            Icon { x: 10; anchors.verticalCenter: parent.verticalCenter; name: "search"; size: 15; color: Theme.textMuted }
            Text {
                x: 33
                anchors.verticalCenter: parent.verticalCenter
                text: "Search"
                color: Theme.textMuted
                font.pixelSize: 13
            }
            Rectangle {
                anchors.right: parent.right
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                width: kt.implicitWidth + 10
                height: kt.implicitHeight + 2
                color: "transparent"
                border.width: 1
                border.color: Theme.border
                Text { id: kt; anchors.centerIn: parent; text: "Ctrl+K"; color: Theme.textMuted; font.family: Theme.fontMono; font.pixelSize: 11 }
            }
        }

        Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 32; color: Theme.border }
        BarButton {
            iconName: "panel-right"
            iconSize: 17
            active: Store.inspectorVisible
            tip: Store.inspectorVisible ? "Hide inspector" : "Show inspector"
            onClicked: { Store.inspectorVisible = !Store.inspectorVisible; App.setSetting("ui/inspector", Store.inspectorVisible) }
        }
        Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 32; color: Theme.border }

        Row {
            spacing: 2
            BarButton { boxWidth: 28; boxHeight: 28; iconName: "minus"; iconSize: 14; onClicked: Window.window.showMinimized() }
            BarButton {
                boxWidth: 28; boxHeight: 28; iconName: "square"; iconSize: 14
                onClicked: Window.window.visibility === Window.Maximized ? Window.window.showNormal() : Window.window.showMaximized()
            }
            BarButton { boxWidth: 28; boxHeight: 28; iconName: "x"; iconSize: 14; hoverBg: "#e64553"; hoverFg: "#ffffff"; onClicked: Window.window.close() }
        }
    }
}
