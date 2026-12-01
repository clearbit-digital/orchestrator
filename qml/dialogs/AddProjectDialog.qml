import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// "Add project…" with basebox (App.boxes.enabled): a project is a box's project folder, so you pick a box, or make a new
// one for a folder. Agents of the project then run in that box. A box's project folder holds many projects: "Folder…"
// adds any folder inside it as a project of that box.
ModalDialog {
    id: dlg
    title: "Add a project"
    subtitle: "With basebox, each project is a project box: its agents run in it, sealed. Pick one of your boxes, or create one for a folder."
    iconName: "package"
    width: 600

    property string error: ""
    property bool creating: false
    readonly property var boxes: (App.boxes.boxes || []).filter(b => b.path !== "")
    readonly property string folder: expand(folderField.text.trim())
    readonly property string boxName: nameField.text.trim()
    readonly property bool nameOk: /^[a-z0-9][a-z0-9_-]{0,47}$/.test(boxName) && boxName !== "home"

    function expand(p) { return p.startsWith("~") ? App.homePath() + p.substring(1) : p }
    function isProject(path) { return Store.projects.some(g => g.path === path) }
    function within(path, dir) { return path === dir || path.startsWith(dir.endsWith("/") ? dir : dir + "/") }
    // `b`'s project folder, or a folder inside it (path), as a project whose agents run in the box.
    function addBox(b, path) {
        const p = path || b.path
        if (!within(p, b.path)) {
            error = "Pick a folder inside " + App.shortenPath(b.path) + " — that is what box " + b.id + " can see."
            return
        }
        error = App.boxes.useBox(p, b.id)
        if (error !== "") return
        App.workspace.pinProject(p)
        Store.selectProject(p)
        Store.toast("Project added", App.shortenPath(p) + " — its agents run in box " + b.id, "", "success")
        close()
    }
    function create() {
        if (!nameOk || folder === "" || creating) return
        creating = true
        error = App.boxes.createBox(folder, boxName)
        creating = false
        if (error !== "") return
        App.placeAgentsInBox(folder)
        App.workspace.pinProject(folder)
        Store.selectProject(folder)
        Store.toast("Box created", "Box " + boxName + " for " + App.shortenPath(folder), "", "success")
        close()
    }

    onAboutToShow: {
        App.boxes.refresh() // boxes made on the host meanwhile
        error = ""
        folderField.text = ""
        nameField.text = ""
    }

    FolderDialog {
        id: folderDialog
        title: "Project folder for the new box"
        currentFolder: Ui.fileUrl(App.homePath())
        onAccepted: {
            const p = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
            folderField.text = App.shortenPath(p)
            if (nameField.text.trim() === "") nameField.text = App.boxes.suggestId(p)
        }
    }

    FolderDialog {
        id: boxFolderDialog
        property var box: null
        title: box ? "Project folder inside box " + box.id : "Project folder"
        currentFolder: Ui.fileUrl(box ? box.path : App.homePath())
        onAccepted: dlg.addBox(box, decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, "")))
    }

    SectionHeader { Layout.fillWidth: true; text: "Your boxes" }
    Text {
        visible: dlg.boxes.length === 0
        Layout.fillWidth: true
        text: "No project boxes yet. Create one below, or on the host with `basebox project new <name> --files <folder>`."
        color: Theme.textFaint
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }
    Flickable {
        visible: dlg.boxes.length > 0
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(boxCol.implicitHeight, 260)
        contentHeight: boxCol.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}
        ColumnLayout {
            id: boxCol
            width: parent.width - 8
            spacing: 4
            Repeater {
                model: dlg.boxes
                delegate: Rectangle {
                    id: row
                    required property var modelData
                    readonly property bool added: dlg.isProject(row.modelData.path)
                    Layout.fillWidth: true
                    implicitHeight: 40
                    radius: Theme.r2
                    color: hover.containsMouse ? Theme.hover : "transparent"
                    MouseArea {
                        id: hover
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: dlg.addBox(row.modelData)
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 10
                        Icon { name: "package"; size: 16; color: row.modelData.color || Theme.textSecondary }
                        Text { text: row.modelData.id; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                        Text {
                            Layout.fillWidth: true
                            text: row.modelData.files === "private" ? App.shortenPath(row.modelData.inBox) + "  (in the box)" : App.shortenPath(row.modelData.path)
                            color: Theme.textFaint
                            font.family: Theme.fontMono
                            font.pixelSize: 12
                            elide: Text.ElideMiddle
                        }
                        StatusDot { status: row.modelData.running ? "idle" : "stopped" }
                        Badge { visible: row.added; text: "added" }
                        Btn {
                            small: true
                            variant: "ghost"
                            iconName: "folder-open"
                            text: "Folder…"
                            onClicked: { boxFolderDialog.box = row.modelData; boxFolderDialog.open() }
                        }
                        Btn {
                            visible: !row.added
                            small: true
                            text: "Add"
                            onClicked: dlg.addBox(row.modelData)
                        }
                    }
                }
            }
        }
    }

    SectionHeader { Layout.fillWidth: true; Layout.topMargin: 6; text: "New box" }
    FormRow {
        label: "Project folder"
        hint: "read-write in the box, at the same path"
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Field {
                id: folderField
                Layout.fillWidth: true
                mono: true
                iconName: "folder"
                placeholderText: "~/code/my-project"
                onEditingFinished: if (nameField.text.trim() === "" && text.trim() !== "") nameField.text = App.boxes.suggestId(dlg.folder)
            }
            Btn { iconName: "folder-open"; text: "Browse…"; onClicked: folderDialog.open() }
        }
    }
    FormRow {
        label: "Box name"
        hint: "lowercase letters, digits, - and _"
        error: dlg.boxName !== "" && !dlg.nameOk ? "Not a valid box name" : ""
        Field {
            id: nameField
            Layout.fillWidth: true
            mono: true
            iconName: "package"
            onAccepted: dlg.create()
        }
    }
    Text {
        Layout.fillWidth: true
        text: "Orchestrator can only make a box for a folder it may write: give it one with "
              + "`basebox sandbox set orchestrator --add-folder rw:~/code` (then restart it), or create the box on the host and it shows up above."
        color: Theme.textFaint
        font.pixelSize: 12
        wrapMode: Text.Wrap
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
        Btn { text: "Close"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "package"
            text: "Create box"
            enabled: dlg.nameOk && dlg.folder !== "" && !dlg.creating
            busyIndicator: dlg.creating
            onClicked: dlg.create()
        }
    ]
}
