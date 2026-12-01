import QtQuick
import OrchestratorMobile

Row {
    spacing: 5
    Repeater {
        model: 3
        Rectangle {
            required property int index
            width: 7; height: 7; radius: 3.5
            color: Theme.textMuted
            opacity: 0.3
            SequentialAnimation on opacity {
                loops: Animation.Infinite
                running: visible
                PauseAnimation { duration: index * 160 }
                NumberAnimation { to: 1; duration: 320 }
                NumberAnimation { to: 0.3; duration: 320 }
                PauseAnimation { duration: (2 - index) * 160 }
            }
        }
    }
}
