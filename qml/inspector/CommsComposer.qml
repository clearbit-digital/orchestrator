import QtQuick
import QtQuick.Layouts
import Orchestrator

// "Message any agent" box (App.sendDirect).
ColumnLayout {
    id: cc
    property var targets: []          // Agent objects
    property var preferred: null      // default recipient
    spacing: 6

    readonly property var target: {
        const i = combo.currentIndex
        return i >= 0 && i < targets.length ? targets[i] : null
    }
    onTargetsChanged: syncDefault()
    onPreferredChanged: syncDefault()
    function syncDefault() {
        const idx = preferred ? targets.indexOf(preferred) : -1
        combo.currentIndex = idx >= 0 ? idx : (targets.length > 0 ? 0 : -1)
    }
    function send() {
        if (!target || field.text.trim() === "") return
        App.sendDirect(target.id, field.text.trim())
        Store.toast("Message sent", "Pushed to " + target.name, target.id, "success")
        field.text = ""
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        Combo {
            id: combo
            Layout.preferredWidth: 150
            implicitHeight: 30
            model: cc.targets.map(a => a.name)
            labelFn: (v) => v
            font.pixelSize: 12
            iconName: "at-sign"
        }
        Field {
            id: field
            Layout.fillWidth: true
            implicitHeight: 30
            font.pixelSize: 12
            placeholderText: cc.target ? "Message " + cc.target.name + "…" : "No agents"
            enabled: cc.target !== null
            onAccepted: cc.send()
        }
        IconBtn {
            boxSize: 30
            iconName: "send"
            iconColor: field.text.trim() !== "" ? Theme.accent : Theme.textFaint
            enabled: field.text.trim() !== "" && cc.target !== null
            tip: "Send side-channel message"
            onClicked: cc.send()
        }
    }
}
