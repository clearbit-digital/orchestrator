import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Base for modal dialogs: header (icon, title, subtitle, close), body, footer.
Popup {
    id: d
    property string title
    property string subtitle
    property string iconName: ""
    property color iconTint: Theme.accent
    default property alias body: bodyCol.data
    property alias footerItems: footerRow.data
    property alias footerLeft: footerLeftRow.data
    property bool showFooter: true
    property int bodySpacing: 16
    property int bodyMargins: 20

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    focus: true
    padding: 0
    width: 560
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    scale: Store.uiScale
    // usable height inside the window at the current zoom
    readonly property real fitHeight: (parent ? parent.height : 800) / Store.uiScale - 48

    Overlay.modal: Rectangle {
        color: Qt.rgba(0.02, 0.02, 0.03, 0.62)
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.97; to: Store.uiScale; duration: 170; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 }
            NumberAnimation { property: "scale"; from: Store.uiScale; to: Store.uiScale * 0.98; duration: 100 }
        }
    }

    background: Rectangle {
        color: Theme.popup
        radius: Theme.rad(14)
        border.color: Theme.borderStrong
        Shadow { radius: Theme.rad(14); layers: 8; strength: 0.06; offsetY: 10 }
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: d.bodyMargins
            Layout.rightMargin: 14
            Layout.topMargin: 18
            spacing: 12
            Rectangle {
                visible: d.iconName !== ""
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                Layout.alignment: Qt.AlignTop
                radius: Theme.rad(9)
                color: Theme.alpha(d.iconTint, 0.14)
                border.color: Theme.alpha(d.iconTint, 0.28)
                Icon { anchors.centerIn: parent; name: d.iconName; size: 17; color: d.iconTint }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    Layout.fillWidth: true
                    text: d.title
                    color: Theme.text
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    visible: d.subtitle !== ""
                    text: d.subtitle
                    color: Theme.textMuted
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }
            }
            IconBtn {
                Layout.alignment: Qt.AlignTop
                iconName: "x"
                tip: "Close"
                shortcut: "Esc"
                onClicked: d.close()
            }
        }

        ColumnLayout {
            id: bodyCol
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: d.bodyMargins
            Layout.topMargin: 18
            spacing: d.bodySpacing
        }

        Rectangle {
            visible: d.showFooter
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.border
        }
        RowLayout {
            visible: d.showFooter
            Layout.fillWidth: true
            Layout.leftMargin: d.bodyMargins
            Layout.rightMargin: d.bodyMargins
            Layout.topMargin: 12
            Layout.bottomMargin: 12
            spacing: 8
            Row {
                id: footerLeftRow
                spacing: 8
                Layout.alignment: Qt.AlignVCenter
            }
            Item { Layout.fillWidth: true }
            Row {
                id: footerRow
                spacing: 8
                Layout.alignment: Qt.AlignVCenter
            }
        }
    }
}
