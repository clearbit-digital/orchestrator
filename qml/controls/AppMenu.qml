import QtQuick
import QtQuick.Controls
import Orchestrator

Menu {
    id: m
    topPadding: 5
    bottomPadding: 5
    leftPadding: 0
    rightPadding: 0
    implicitWidth: 230
    scale: Store.uiScale
    transformOrigin: Popup.TopLeft
    // True from just before the menu shows until it closes. Generated items can use it
    // (Instantiator { active: menu.showing }) so closed menus don't rebuild them on every change.
    property bool showing: false
    onAboutToShow: showing = true
    onClosed: showing = false
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.97; to: Store.uiScale; duration: 130; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }
    delegate: AppMenuItem {}
    background: Rectangle {
        implicitWidth: 230
        color: Theme.surfaceRaised
        radius: Theme.r3
        border.color: Theme.borderStrong
        Shadow { radius: Theme.r3; layers: 5 }
    }
}
