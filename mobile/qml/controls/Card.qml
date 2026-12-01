import QtQuick
import OrchestratorMobile

Rectangle {
    property color accentColor: "transparent"
    radius: Theme.r4
    color: Theme.surface
    border.width: 1
    border.color: accentColor.a > 0 ? Theme.alpha(accentColor, 0.45) : Theme.border
}
