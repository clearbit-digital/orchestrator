import QtQuick
import QtQuick.Layouts
import Orchestrator

// A basebox project box for a project folder (App.boxes): with basebox installed, agents run only in boxes.
// The folder becomes the box's project folder (read-write, at its own path); the box gets no shared folders and
// basebox's usual permissions. Its agents run sealed whatever the box allows your own terminal in it.
ModalDialog {
    id: dlg
    property string path: ""
    property string error: ""
    property bool creating: false
    readonly property string boxName: nameField.text.trim()
    readonly property bool nameOk: /^[a-z0-9][a-z0-9_-]{0,47}$/.test(boxName) && boxName !== "home"

    title: "A box for " + (Ui.fileName(path) || App.shortenPath(path))
    subtitle: "Agents here run in a basebox project box: its own home, this folder, nothing else of yours. They reach the "
              + "network only through Orchestrator (the hosts you allow), and your Claude account stays on this computer."
    iconName: "package"
    width: 520

    function openFor(p) {
        path = p
        error = ""
        creating = false
        nameField.text = App.boxes.suggestId(p)
        open()
    }

    function create() {
        if (!nameOk || creating) return
        creating = true
        error = App.boxes.createBox(path, boxName)
        creating = false
        if (error !== "") return
        App.placeAgentsInBox(path) // the project's agents that couldn't start without one
        close()
    }

    FormRow {
        label: "Project folder"
        hint: "read-write in the box, at the same path"
        Text {
            Layout.fillWidth: true
            text: App.shortenPath(dlg.path)
            color: Theme.text
            font.family: Theme.fontMono
            font.pixelSize: 13
            elide: Text.ElideMiddle
        }
    }

    FormRow {
        label: "Box name"
        hint: "lowercase letters, digits, - and _"
        error: dlg.boxName === "" ? "Required" : !dlg.nameOk ? "Not a valid box name" : ""
        Field {
            id: nameField
            Layout.fillWidth: true
            mono: true
            iconName: "package"
            onAccepted: dlg.create()
        }
    }

    Text {
        visible: dlg.error !== ""
        Layout.fillWidth: true
        text: dlg.error
        color: Theme.danger
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "package"
            text: "Create box"
            enabled: dlg.nameOk && !dlg.creating
            busyIndicator: dlg.creating
            onClicked: dlg.create()
        }
    ]
}
