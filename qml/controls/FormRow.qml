import QtQuick
import QtQuick.Layouts
import Orchestrator

// Label + hint above a control.
ColumnLayout {
    id: r
    property string label
    property string hint: ""
    property string error: ""
    default property alias content: holder.data
    spacing: 6
    Layout.fillWidth: true

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        Text {
            id: labelText
            Layout.alignment: Qt.AlignTop
            text: r.label
            color: Theme.textSecondary
            font.pixelSize: 12
            font.weight: Font.Medium
        }
        Item { Layout.fillWidth: true }
        // hint / error: right-aligned, wrapping in whatever room the label leaves
        Text {
            visible: r.hint !== "" && r.error === ""
            Layout.maximumWidth: Math.max(40, r.width - labelText.implicitWidth - 12)
            text: r.hint
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignRight
        }
        Icon { visible: r.error !== ""; Layout.alignment: Qt.AlignTop; Layout.topMargin: 2; name: "alert-circle"; size: 12; color: Theme.danger }
        Text {
            visible: r.error !== ""
            Layout.maximumWidth: Math.max(40, r.width - labelText.implicitWidth - 30)
            text: r.error
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignRight
        }
    }
    ColumnLayout {
        id: holder
        Layout.fillWidth: true
        spacing: 6
    }
}
