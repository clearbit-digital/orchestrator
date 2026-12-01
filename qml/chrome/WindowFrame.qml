import QtQuick
import QtQuick.Layouts
import Orchestrator

// Wraps the app content. With a framed theme (Mocha) the window body is translucent (blurring what is
// behind it is the compositor's job) and gets a hairline edge, a toolbar above and a status strip below.
// Otherwise the content just fills the whole area. (The window body itself is painted by Main.qml.)
Item {
    id: f
    default property alias content: body.data
    readonly property bool framed: Theme.framed

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        WindowToolbar { visible: f.framed; Layout.fillWidth: true; Layout.preferredHeight: 52 }
        Item { id: body; Layout.fillWidth: true; Layout.fillHeight: true }
        StatusFooter { visible: f.framed; Layout.fillWidth: true; Layout.preferredHeight: 30 }
    }

    Rectangle {
        anchors.fill: parent
        visible: f.framed
        color: "transparent"
        border.width: 1
        border.color: Theme.edge
    }
}
