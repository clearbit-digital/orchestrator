import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Screenshots the agents saved on the computer (the desktop's gallery), newest first. The files stay
// there: the server sends scaled copies. Tap one to see it larger.
SubPage {
    id: page
    property var shots: []
    property int shown: 24
    readonly property int columns: Nav.wide ? 3 : 2
    readonly property real cell: (Math.min(page.width, Theme.contentMax) - 2 * Theme.s4 - (columns - 1) * Theme.s2) / columns

    function reload() { shots = Store.screenshots(Store.project) }
    Component.onCompleted: reload()
    Connections {
        target: Store.app ? Store.app.workspace : null
        function onScreenshotsChanged() { page.reload() }
    }

    title: "Screenshots"
    subtitle: Fmt.plural(shots.length, "screenshot") + (Store.project !== "" ? " · " + Store.currentProjectName() : "")

    EmptyState {
        visible: page.shots.length === 0
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6 * 2
        Layout.rightMargin: Theme.s6 * 2
        Layout.topMargin: 100
        icon: "images"
        iconColor: Theme.info
        title: "No screenshots yet"
        body: "Agents save screenshots here when they take them (or when you ask one to on the computer)."
    }

    GridLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s4
        Layout.rightMargin: Theme.s4
        Layout.topMargin: Theme.s3
        columns: page.columns
        columnSpacing: Theme.s2
        rowSpacing: Theme.s2

        Repeater {
            model: page.shots.slice(0, page.shown)
            Rectangle {
                id: tile
                required property var modelData
                property string url: ""
                Layout.preferredWidth: page.cell
                Layout.preferredHeight: page.cell * 0.75
                radius: Theme.r3
                color: Theme.surface
                border.width: 1
                border.color: Theme.border
                clip: true

                Component.onCompleted: Store.screenshotPreview(modelData.path, 480, (u) => { if (tile) tile.url = u })

                Icon { anchors.centerIn: parent; visible: img.status !== Image.Ready; name: "image"; size: 28; color: Theme.textDisabled }
                Image {
                    id: img
                    anchors.fill: parent
                    source: tile.url
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    cache: false
                }
                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: cap.implicitHeight + 12
                    color: "#b3000000"
                    Text {
                        id: cap
                        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 8 }
                        text: tile.modelData.caption || tile.modelData.agentName || tile.modelData.fileName
                        color: "#ffffff"
                        font.pixelSize: Theme.fsCaption
                        elide: Text.ElideRight
                    }
                }
                Pressable { anchors.fill: parent; radius: tile.radius; onClicked: Nav.openSheet("screenshot", { shot: tile.modelData }) }
            }
        }
    }

    Btn {
        visible: page.shots.length > page.shown
        Layout.alignment: Qt.AlignHCenter
        Layout.topMargin: Theme.s4
        text: "Show older"
        onClicked: page.shown += 24
    }
}
