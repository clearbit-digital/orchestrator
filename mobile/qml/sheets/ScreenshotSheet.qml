import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// One screenshot, larger. data.shot: an entry of Store.screenshots().
Sheet {
    id: s
    property var data: ({})
    readonly property var shot: data.shot || ({})
    property string url: ""
    property bool failed: false
    fullHeight: true
    title: shot.caption || shot.fileName || "Screenshot"
    subtitle: (shot.agentName ? shot.agentName + " · " : "") + Store.projectName(shot.projectPath) + (shot.createdAt ? " · " + Fmt.ago(shot.createdAt) : "")

    Component.onCompleted: Store.screenshotPreview(shot.path, 1600, (u) => { if (!s) return; url = u; failed = u === "" })

    Item {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s4
        Layout.rightMargin: Theme.s4
        Layout.preferredHeight: img.status === Image.Ready && img.implicitWidth > 0 ? width * img.implicitHeight / img.implicitWidth : 220
        Spinner { anchors.centerIn: parent; visible: !s.failed && img.status !== Image.Ready; size: 24 }
        Text {
            anchors.centerIn: parent
            visible: s.failed
            text: shot.demo ? "No image in demo mode" : "Couldn't load this screenshot"
            color: Theme.textMuted
            font.pixelSize: Theme.fsSmall
        }
        Image {
            id: img
            anchors.fill: parent
            source: s.url
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            cache: false
        }
    }
}
