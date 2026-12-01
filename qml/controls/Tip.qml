import QtQuick
import QtQuick.Controls
import Orchestrator

ToolTip {
    id: tip
    property string shortcut: ""
    delay: 450
    timeout: 6000
    padding: 0
    margins: 6
    scale: Store.uiScale
    transformOrigin: Popup.TopLeft
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 90 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 70 } }
    contentItem: Row {
        spacing: 8
        leftPadding: 8; rightPadding: 8; topPadding: 5; bottomPadding: 5
        Text {
            width: Math.min(implicitWidth, 380)
            text: tip.text
            color: Theme.text
            font.pixelSize: 12
            wrapMode: Text.Wrap
            anchors.verticalCenter: parent.verticalCenter
        }
        Kbd { visible: tip.shortcut !== ""; keys: tip.shortcut; anchors.verticalCenter: parent.verticalCenter }
    }
    background: Rectangle {
        color: Theme.flat ? Theme.popup : "#25272f"
        radius: Theme.rad(6)
        border.color: Theme.borderStrong
    }
}
