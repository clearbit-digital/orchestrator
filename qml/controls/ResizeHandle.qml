pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// The draggable inner edge of a side panel: a thin strip on the panel's border that resizes the
// panel next to it (vertical layout only). Emits resizeRequested with the wanted width.
//   ResizeHandle { targetWidth: Store.sidebarWidth; direction: 1; onResizeRequested: Store.setSidebarWidth }
Item {
    id: handle
    property real targetWidth: 0          // the panel width being changed
    property real direction: 1            // 1: the panel is left of the handle, -1: right of it
    signal resizeRequested(real width)

    Layout.fillHeight: true
    Layout.preferredWidth: 5
    Layout.minimumWidth: 5
    Layout.maximumWidth: 5

    Rectangle {
        anchors.centerIn: parent
        width: 1
        height: parent.height
        color: ma.pressed ? Theme.accent : (ma.containsMouse ? Theme.borderStrong : Theme.border)
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.SizeHorCursor
        property real pressX: 0
        property real pressWidth: 0
        onPressed: (m) => { pressX = m.x; pressWidth = handle.targetWidth }
        onPositionChanged: (m) => {
            if (pressed) handle.resizeRequested(pressWidth + (m.x - pressX) * handle.direction)
        }
    }
}