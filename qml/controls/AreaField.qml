import QtQuick
import QtQuick.Controls
import Orchestrator

// Multi-line text input with its own scrolling (grows up to maxHeight). Ctrl+Enter submits;
// with submitOnEnter, Enter does (Shift+Enter inserts a newline).
Rectangle {
    id: a
    property alias text: area.text
    property alias placeholderText: area.placeholderText
    property alias area: area
    property int minHeight: 96
    property int maxHeight: 220
    property bool mono: false
    property bool submitOnEnter: false
    signal submitted()

    implicitWidth: 300
    implicitHeight: Math.min(maxHeight, Math.max(minHeight, area.implicitHeight + 2))
    radius: Theme.r2
    color: area.activeFocus ? Theme.fieldFocus : Theme.field
    border.color: area.activeFocus ? Theme.alpha(Theme.accent, 0.8) : hov.hovered ? Theme.borderStrong : Theme.border
    Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

    HoverHandler { id: hov }
    Rectangle {
        visible: area.activeFocus
        anchors.fill: parent
        anchors.margins: -3
        radius: Theme.r2 + 3
        color: "transparent"
        border.width: 3
        border.color: Theme.alpha(Theme.accent, 0.16)
    }

    ScrollView {
        id: sv
        anchors.fill: parent
        anchors.margins: 1
        ScrollBar.vertical: AppScrollBar {}
        TextArea {
            id: area
            wrapMode: TextEdit.Wrap
            color: Theme.text
            placeholderTextColor: Theme.textFaint
            selectionColor: Theme.alpha(Theme.accent, 0.45)
            selectedTextColor: Theme.text
            font.pixelSize: 13
            font.family: a.mono ? Theme.fontMono : Theme.fontSans
            leftPadding: 10; rightPadding: 10; topPadding: 9; bottomPadding: 9
            selectByMouse: true
            background: null
            Keys.onPressed: (e) => {
                if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter)
                        && ((e.modifiers & Qt.ControlModifier) || (a.submitOnEnter && !(e.modifiers & Qt.ShiftModifier)))) {
                    a.submitted()
                    e.accepted = true
                }
            }
        }
    }
}
