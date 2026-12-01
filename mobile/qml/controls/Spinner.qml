import QtQuick
import OrchestratorMobile

Icon {
    name: "loader"
    size: 16
    color: Theme.busy
    RotationAnimator on rotation {
        from: 0; to: 360; duration: 1000
        loops: Animation.Infinite
        running: parent.visible
    }
}
