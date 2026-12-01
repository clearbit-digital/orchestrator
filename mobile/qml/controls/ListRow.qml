import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Settings-style row: tinted leading icon, title, subtitle, trailing text / badge / chevron.
Item {
    id: r
    property string icon
    property color iconColor: Theme.textMuted
    property string title
    property string subtitle
    property string trailing
    property int badge: 0
    property bool chevron: true
    signal clicked()

    Layout.fillWidth: true
    implicitHeight: subtitle !== "" ? 68 : 56
    Accessible.role: Accessible.Button
    Accessible.name: title

    Pressable { anchors.fill: parent; onClicked: r.clicked() }
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4
        anchors.rightMargin: Theme.s4
        spacing: Theme.s4
        Rectangle {
            visible: r.icon !== ""
            implicitWidth: 40; implicitHeight: 40; radius: 12
            color: Theme.alpha(r.iconColor, 0.14)
            Icon { anchors.centerIn: parent; name: r.icon; size: 20; color: r.iconColor }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text {
                Layout.fillWidth: true
                text: r.title
                color: Theme.text
                font.pixelSize: Theme.fsBody
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                visible: r.subtitle !== ""
                text: r.subtitle
                color: Theme.textMuted
                font.pixelSize: Theme.fsSmall
                elide: Text.ElideRight
            }
        }
        Text { visible: r.trailing !== ""; text: r.trailing; color: Theme.textFaint; font.pixelSize: Theme.fsSmall }
        CountBadge { visible: r.badge > 0; count: r.badge }
        Icon { visible: r.chevron; name: "chevron-right"; size: 18; color: Theme.textFaint }
    }
}
