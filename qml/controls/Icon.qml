import QtQuick
import Orchestrator

// Monochrome SVG icon tinted with `color` (image://icon renders and caches each name/color/size once).
Item {
    id: ic
    property string name
    property int size: 16
    property color color: Theme.textMuted
    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    Image {
        anchors.fill: parent
        source: ic.name ? "image://icon/" + ic.color.toString().slice(1) + (Theme.flat ? ".sq" : "") + "/" + ic.name : ""
        sourceSize: Qt.size(Math.ceil(ic.size * Store.uiScale), Math.ceil(ic.size * Store.uiScale))
        fillMode: Image.PreserveAspectFit
    }
}
