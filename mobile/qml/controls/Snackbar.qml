import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Short confirmation with an optional action (e.g. Undo). Newer messages replace older ones.
Rectangle {
    id: snack
    property var action: null
    property string actionText: ""
    property alias text: label.text

    function show(t, aText, fn) {
        label.text = t
        actionText = aText
        action = fn
        shown = true
        hideTimer.restart()
    }
    property bool shown: false

    implicitHeight: Math.max(48, label.implicitHeight + 24)
    radius: 12
    color: "#e9eaf0"
    opacity: shown ? 1 : 0
    visible: opacity > 0
    scale: shown ? 1 : 0.96
    Behavior on opacity { NumberAnimation { duration: Theme.dur } }
    Behavior on scale { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }

    Timer { id: hideTimer; interval: 4000; onTriggered: snack.shown = false }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4
        anchors.rightMargin: 4
        spacing: Theme.s2
        Text {
            id: label
            Layout.fillWidth: true
            color: "#1a1b20"
            font.pixelSize: Theme.fsLabel
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }
        Item {
            visible: snack.actionText !== ""
            implicitWidth: act.implicitWidth + 24
            implicitHeight: 40
            Text {
                id: act
                anchors.centerIn: parent
                text: snack.actionText
                color: Theme.accentPressed
                font.pixelSize: Theme.fsLabel
                font.weight: Font.Bold
            }
            Pressable {
                anchors.fill: parent
                radius: 8
                stateColor: "#14000000"
                onClicked: { if (snack.action) snack.action(); snack.shown = false }
            }
        }
    }
}
