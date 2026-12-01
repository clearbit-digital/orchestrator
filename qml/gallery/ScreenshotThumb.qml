pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Gallery card: lazily loaded thumbnail, caption, agent and time; hover actions.
//   ScreenshotThumb { shot: modelData; onOpenRequested: lightbox.openAt(i) }
MouseArea {
    id: card
    property var shot: ({})               // {path, fileName, caption, agentId, agentName, projectPath, createdAt, sizeBytes}
    property bool showProject: false
    readonly property real imageHeight: Math.round((width - 12) * 0.625)
    signal openRequested()
    signal deleteRequested()

    implicitHeight: imageHeight + 12 + info.implicitHeight + 12
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    onClicked: openRequested()

    Rectangle {
        anchors.fill: parent
        radius: Theme.r4
        color: card.containsMouse ? Theme.surfaceHover : Theme.surface
        border.color: card.containsMouse ? Theme.borderStrong : Theme.border
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }

    // image frame
    Rectangle {
        id: frame
        x: 6
        y: 6
        width: parent.width - 12
        height: card.imageHeight
        radius: Theme.r2
        color: Theme.bgInset
        clip: true

        // placeholder while loading
        Rectangle {
            anchors.fill: parent
            visible: img.status !== Image.Ready
            color: Theme.surfaceRaised
            Icon {
                anchors.centerIn: parent
                name: img.status === Image.Error ? "alert-triangle" : "image"
                size: 20
                color: Theme.textDisabled
            }
            SequentialAnimation on opacity {
                running: img.status === Image.Loading
                loops: Animation.Infinite
                NumberAnimation { from: 1; to: 0.55; duration: 650 }
                NumberAnimation { from: 0.55; to: 1; duration: 650 }
            }
        }
        Image {
            id: img
            anchors.fill: parent
            source: card.shot.path ? Ui.fileUrl(card.shot.path) : ""
            asynchronous: true
            cache: true
            fillMode: Image.PreserveAspectCrop
            sourceSize.width: Math.min(720, Math.ceil(frame.width * 2))
            smooth: true
            mipmap: true
            opacity: status === Image.Ready ? 1 : 0
            scale: card.containsMouse ? 1.03 : 1
            Behavior on opacity { NumberAnimation { duration: Theme.durSlow } }
            Behavior on scale { NumberAnimation { duration: Theme.durSlow; easing.type: Easing.OutCubic } }
        }
        // hover overlay
        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, card.containsMouse ? 0.22 : 0)
            Behavior on color { ColorAnimation { duration: Theme.durFast } }
        }
        Rectangle {
            anchors.centerIn: parent
            width: 34
            height: 34
            radius: Theme.rad(17)
            color: Qt.rgba(0, 0, 0, 0.55)
            border.color: Theme.alpha("#ffffff", 0.2)
            opacity: card.containsMouse ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
            Icon { anchors.centerIn: parent; name: "maximize"; size: 15; color: "#ffffff" }
        }
        Row {
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 6
            spacing: 4
            opacity: card.containsMouse ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
            Repeater {
                model: [
                    { icon: "copy", tip: "Copy path", act: "copy" },
                    { icon: "trash", tip: "Delete", act: "delete" }
                ]
                delegate: IconBtn {
                    id: overlayBtn
                    required property var modelData
                    boxSize: 26
                    iconSize: 13
                    iconName: modelData.icon
                    tip: modelData.tip
                    iconColor: hovered && modelData.act === "delete" ? Theme.danger : "#ffffff"
                    background: Rectangle { radius: Theme.rad(6); color: Qt.rgba(0, 0, 0, overlayBtn.hovered ? 0.75 : 0.55); border.color: Theme.alpha("#ffffff", 0.14) }
                    onClicked: {
                        if (modelData.act === "copy") {
                            App.copyToClipboard(card.shot.path)
                            Store.toast("Path copied", card.shot.fileName, "", "success")
                        } else {
                            card.deleteRequested()
                        }
                    }
                }
            }
        }
    }

    ColumnLayout {
        id: info
        x: 12
        y: frame.y + frame.height + 9
        width: parent.width - 24
        spacing: 4
        Text {
            Layout.fillWidth: true
            text: card.shot.caption || card.shot.fileName || ""
            color: card.shot.caption ? Theme.text : Theme.textMuted
            font.pixelSize: 12
            font.weight: Font.Medium
            font.family: card.shot.caption ? Theme.fontSans : Theme.fontMono
            elide: Text.ElideRight
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 5
            Icon {
                name: "bot"
                size: 11
                color: Theme.textFaint
                visible: (card.shot.agentName || "") !== ""
            }
            Text {
                Layout.fillWidth: true
                text: [card.shot.agentName || "", card.showProject ? Ui.fileName(card.shot.projectPath || "") : ""].filter(x => x).join("  ·  ")
                color: Theme.textFaint
                font.pixelSize: 11
                elide: Text.ElideRight
            }
            Text {
                text: Fmt.time(card.shot.createdAt)
                color: Theme.textFaint
                font.pixelSize: 11
                font.family: Theme.fontMono
            }
        }
    }
}
