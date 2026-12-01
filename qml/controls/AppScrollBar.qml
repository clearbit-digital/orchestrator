import QtQuick
import QtQuick.Controls
import Orchestrator

ScrollBar {
    id: sb
    implicitWidth: 10
    implicitHeight: 10
    padding: 2
    minimumSize: 0.06
    contentItem: Rectangle {
        implicitWidth: 6
        implicitHeight: 6
        radius: Theme.rad(3)
        color: Theme.flat ? Theme.alpha(Theme.text, sb.pressed ? 0.28 : sb.hovered ? 0.2 : 0.12) : sb.pressed ? Theme.alpha("#ffffff", 0.3) : sb.hovered ? Theme.alpha("#ffffff", 0.22) : Theme.alpha("#ffffff", 0.13)
        opacity: sb.policy === ScrollBar.AlwaysOn || (sb.active && sb.size < 1.0) ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 250 } }
    }
    background: null
}
