import QtQuick
import Orchestrator

// Square monogram for a project, tinted by a stable hue derived from its name.
Rectangle {
    id: t
    property string name: ""
    property string iconName: ""          // overrides the monogram (e.g. "layers" for All projects)
    property int size: 26
    readonly property var hues: ["#7c7ff7", "#3ccfbf", "#ee8b62", "#a48bfa", "#5aa9ff", "#f2b544", "#e879c6", "#3fcf8e"]
    readonly property color tint: {
        let h = 0
        for (let i = 0; i < name.length; ++i) h = (h * 31 + name.charCodeAt(i)) >>> 0
        return iconName !== "" ? Theme.textMuted : hues[h % hues.length]
    }
    implicitWidth: size
    implicitHeight: size
    width: size
    height: size
    radius: Theme.rad(Math.round(size * 0.28))
    color: Theme.alpha(tint, 0.16)
    border.color: Theme.alpha(tint, 0.32)

    Text {
        visible: t.iconName === ""
        anchors.centerIn: parent
        text: (t.name.replace(/^[^A-Za-z0-9]+/, "").charAt(0) || "?").toUpperCase()
        color: t.tint
        font.pixelSize: Math.round(t.size * 0.5)
        font.weight: Font.Bold
    }
    Icon {
        visible: t.iconName !== ""
        anchors.centerIn: parent
        name: t.iconName
        size: Math.round(t.size * 0.58)
        color: Theme.textSecondary
    }
}
