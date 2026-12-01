import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Reply field with a send button: one line, growing (wrapped) with a longer answer.
Rectangle {
    id: f
    property string placeholder
    property int maxHeight: 160
    signal submitted(string text)

    implicitHeight: Math.max(48, Math.min(maxHeight, input.implicitHeight + 2))
    radius: 24
    color: Theme.surfaceRaised
    border.width: 1
    border.color: input.activeFocus ? Theme.alpha(Theme.accent, 0.7) : Theme.border

    function send() {
        const t = input.text.trim()
        if (t === "") return
        f.submitted(t)
        input.text = ""
        input.focus = false
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4
        anchors.rightMargin: 4
        spacing: 4
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextArea {
                id: input
                placeholderText: f.placeholder
                placeholderTextColor: Theme.textFaint
                color: Theme.text
                font.pixelSize: Theme.fsLabel
                wrapMode: TextEdit.Wrap
                background: null
                leftPadding: 0
                rightPadding: 0
                topPadding: 13
                bottomPadding: 13
                inputMethodHints: Qt.ImhNone
            }
        }
        IconButton {
            Layout.alignment: Qt.AlignBottom
            Layout.bottomMargin: 2
            icon: "send-horizontal"
            iconSize: 20
            color: input.text.trim() !== "" ? Theme.accent : Theme.textDisabled
            label: "Send"
            onClicked: f.send()
        }
    }
}
