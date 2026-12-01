import QtQuick
import QtQuick.Layouts
import Orchestrator

// One clickable line in the Code map's side panel: a definition or a file, where it is, and a count.
//   CodeMapRow { title: "applyDiscount"; kind: "function"; detail: "src/billing/discount.cpp:4"; count: 3; onClicked: … }
Rectangle {
    id: row
    property string title
    property string kind: ""
    property string detail: ""
    property int count: 0
    property string countPrefix: "←"
    signal clicked()

    implicitHeight: col.implicitHeight + 10
    radius: Theme.rad(6)
    color: ma.containsMouse ? Theme.hover : "transparent"

    ColumnLayout {
        id: col
        x: 8
        y: 5
        width: parent.width - 16
        spacing: 1
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Text {
                visible: row.kind !== ""
                text: row.kind
                color: Theme.textFaint
                font.pixelSize: 11
                font.family: Theme.fontMono
            }
            Text {
                Layout.fillWidth: true
                text: row.title
                color: Theme.text
                font.pixelSize: 12
                font.family: Theme.fontMono
                elide: Text.ElideRight
            }
            Text {
                visible: row.count > 0
                text: row.countPrefix + row.count
                color: Theme.info
                font.pixelSize: 11
            }
        }
        Text {
            visible: row.detail !== ""
            Layout.fillWidth: true
            text: row.detail
            color: Theme.textFaint
            font.pixelSize: 11
            font.family: Theme.fontMono
            elide: Text.ElideMiddle
        }
    }
    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: row.clicked()
    }
}
