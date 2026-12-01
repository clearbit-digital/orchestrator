import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// A pushed full-screen page: top bar with back + scrolling content column.
Item {
    id: sp
    property string title
    property string subtitle
    default property alias content: col.data
    property alias flickable: flick

    Rectangle { anchors.fill: parent; color: Theme.bg }
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        TopBar {
            id: bar
            Layout.fillWidth: true
            title: sp.title
            subtitle: sp.subtitle
            back: true
            divider: !flick.atYBeginning
            onBackClicked: Nav.back()
        }
        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentHeight: col.implicitHeight + Theme.s6 + Nav.safeBottom
            boundsBehavior: Theme.flickBounds
            flickDeceleration: Theme.flickDeceleration
            maximumFlickVelocity: Theme.maximumFlickVelocity
            synchronousDrag: true
            clip: true
            ColumnLayout {
                id: col
                x: (flick.width - width) / 2
                width: Math.min(flick.width, Theme.contentMax)
                spacing: 0
            }
        }
    }
}
