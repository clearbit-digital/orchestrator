pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Small confirmation dialog for destructive feature actions (delete workflow,
// remove worktree, delete branch). The caller runs the action in onConfirmed and
// either close()s or sets `error` to keep the dialog open (optionally offering
// a second, stronger action via altText / onAltConfirmed, e.g. "Force remove").
ModalDialog {
    id: d
    property string message: ""
    property string detail: ""          // monospace detail line (path, branch…)
    property string error: ""           // shown under the message; keeps the dialog open
    property string confirmText: "Confirm"
    property string confirmIcon: ""
    property string altText: ""         // optional second action, e.g. "Force remove"
    property bool danger: true
    signal confirmed()
    signal altConfirmed()

    width: 480
    iconName: danger ? "alert-triangle" : "help-circle"
    iconTint: danger ? Theme.danger : Theme.accent
    bodySpacing: 12

    onAboutToShow: error = ""
    onOpened: confirmBtn.forceActiveFocus()

    Text {
        Layout.fillWidth: true
        visible: d.message !== ""
        text: d.message
        color: Theme.textSecondary
        font.pixelSize: 13
        wrapMode: Text.Wrap
        lineHeight: 1.2
        textFormat: Text.StyledText
    }

    Rectangle {
        Layout.fillWidth: true
        visible: d.detail !== ""
        implicitHeight: detailText.implicitHeight + 16
        radius: Theme.r2
        color: Theme.bgInset
        border.color: Theme.border
        Text {
            id: detailText
            x: 10
            y: 8
            width: parent.width - 20
            text: d.detail
            color: Theme.textSecondary
            font.family: Theme.fontMono
            font.pixelSize: 12
            wrapMode: Text.WrapAnywhere
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: d.error !== ""
        implicitHeight: errRow.implicitHeight + 18
        radius: Theme.r2
        color: Theme.alpha(Theme.danger, 0.08)
        border.color: Theme.alpha(Theme.danger, 0.3)
        RowLayout {
            id: errRow
            x: 10
            y: 9
            width: parent.width - 20
            spacing: 8
            Icon { Layout.alignment: Qt.AlignTop; name: "alert-circle"; size: 14; color: Theme.danger }
            Text {
                Layout.fillWidth: true
                text: d.error
                color: Theme.text
                font.family: Theme.fontMono
                font.pixelSize: 12
                wrapMode: Text.Wrap
                maximumLineCount: 8
                elide: Text.ElideRight
            }
        }
    }

    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: d.close() },
        Btn {
            visible: d.altText !== "" && d.error !== ""
            text: d.altText
            variant: "danger"
            onClicked: d.altConfirmed()
        },
        Btn {
            id: confirmBtn
            text: d.confirmText
            iconName: d.confirmIcon
            variant: d.danger ? "danger" : "primary"
            focusPolicy: Qt.StrongFocus
            onClicked: d.confirmed()
            Keys.onReturnPressed: d.confirmed()
            Keys.onEnterPressed: d.confirmed()
        }
    ]
}
