import QtQuick
import OrchestratorMobile

// Monochrome SVG icon tinted with `color` (image://icon caches each name/color/size once).
Item {
    id: ic
    property string name
    property int size: 24
    property color color: Theme.textMuted
    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    Image {
        anchors.fill: parent
        source: ic.name ? "image://icon/" + ic.color.toString().slice(1) + "/" + ic.name : ""
        sourceSize: Qt.size(Math.ceil(ic.size * Screen.devicePixelRatio), Math.ceil(ic.size * Screen.devicePixelRatio))
        fillMode: Image.PreserveAspectFit
        asynchronous: false
    }
}
