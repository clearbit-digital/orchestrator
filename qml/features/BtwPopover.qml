pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import Orchestrator

// BtwPanel in a popover, e.g. under a "btw" button in the agent header:
//   BtwPopover { id: btw; agent: App.currentAgent }
//   IconBtn { iconName: "message-circle-question"; onClicked: btw.openBelow(this) }
Popup {
    id: pop
    property var agent: null
    width: 380
    height: 520
    padding: 0
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
    scale: Store.uiScale
    transformOrigin: Popup.TopRight

    // Opens right-aligned under `item`.
    function openBelow(item) {
        parent = item
        x = item.width - width
        y = item.height + 6
        open()
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.97; to: Store.uiScale; duration: 150; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }
    onOpened: panel.focusInput()

    background: Rectangle {
        color: Theme.bgSidebar
        radius: Theme.r5
        border.color: Theme.borderStrong
        Shadow { radius: Theme.r5; layers: 6; strength: 0.07; offsetY: 6 }
    }
    contentItem: Item {
        clip: true
        BtwPanel {
            id: panel
            anchors.fill: parent
            anchors.margins: 1
            radius: Theme.r5
            agent: pop.agent
            showClose: true
            onCloseRequested: pop.close()
        }
    }
}
