pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// Create / edit a product: name, description, default dispatch engine + model, and its subprojects
// (name, path with folder picker + validation, platform, description).
//   ProductEditor { id: pe }   …   pe.openNew()   /   pe.openEdit(productId)
ModalDialog {
    id: dlg
    property string productId: ""
    property string dispatchEngine: ""        // "" = same engine as the dispatching agent
    property string dispatchModel: ""
    property int rev: 0
    property int browseRow: -1
    signal saved(string productId)
    signal deleted(string productId)

    readonly property bool editing: productId !== ""
    readonly property bool nameOk: nameField.text.trim() !== ""
    readonly property var rowProblems: {
        rev
        const out = []
        const names = {}
        for (let i = 0; i < subs.count; ++i) {
            const s = subs.get(i)
            const path = expand(s.path.trim())
            const name = (s.name.trim() || Ui.fileName(path)).toLowerCase()
            let p = ""
            if (path === "") p = "Path required"
            else if (!App.directoryExists(path)) p = "Folder not found"
            else if (name !== "" && names[name]) p = "Duplicate name"
            names[name] = true
            out.push(p)
        }
        return out
    }
    readonly property int problemCount: rowProblems.filter(p => p === "Path required" || p === "Duplicate name").length
    readonly property bool canSave: nameOk && problemCount === 0

    function expand(p) { return p.startsWith("~") ? App.homePath() + p.substring(1) : p }
    function openNew() {
        productId = ""
        nameField.text = ""
        descField.text = ""
        dispatchEngine = ""
        dispatchModel = ""
        subs.clear()
        subs.append({ name: "", path: "", platform: "backend", description: "" })
        subs.append({ name: "", path: "", platform: "web", description: "" })
        rev++
        open()
    }
    function openEdit(id) {
        const p = App.workspace.products.find(x => x.id === id)
        if (!p) return
        productId = id
        nameField.text = p.name || ""
        descField.text = p.description || ""
        dispatchEngine = p.dispatchEngine || ""
        dispatchModel = p.dispatchModel || ""
        subs.clear()
        for (const s of (p.subprojects || []))
            subs.append({ name: s.name || "", path: App.shortenPath(s.path || ""), platform: s.platform || "other", description: s.description || "" })
        rev++
        open()
    }
    function addRow() {
        subs.append({ name: "", path: "", platform: "other", description: "" })
        rev++
        Qt.callLater(() => subsFlick.contentY = Math.max(0, subsFlick.contentHeight - subsFlick.height))
    }
    function setRow(i, field, value) {
        subs.setProperty(i, field, value)
        rev++
    }
    function save() {
        if (!canSave) {
            if (!nameOk) nameField.forceActiveFocus()
            return
        }
        const list = []
        for (let i = 0; i < subs.count; ++i) {
            const s = subs.get(i)
            const path = expand(s.path.trim())
            list.push({ name: s.name.trim() || Ui.fileName(path), path: path, platform: s.platform, description: s.description.trim() })
        }
        const m = {
            name: nameField.text.trim(), description: descField.text.trim(),
            dispatchEngine: dispatchEngine, dispatchModel: dispatchEngine === "" ? "" : dispatchModel.trim(),
            subprojects: list
        }
        if (editing) m.id = productId
        const id = App.workspace.saveProduct(m)
        if (!id) {
            Store.toast("Couldn't save product", "", "", "error")
            return
        }
        close()
        Store.toast(editing ? "Product saved" : "Product created", m.name + " · " + Fmt.plural(list.length, "subproject"), "", "success")
        saved(id)
    }

    title: editing ? "Edit product" : "New product"
    subtitle: "Related codebases — a website, a backend, mobile apps — that should stay in step. Agents in one subproject can dispatch changes to the others."
    iconName: "blocks"
    iconTint: Theme.success
    width: 760

    ListModel { id: subs }
    PlatformTile { id: pt; visible: false }

    Shortcut {
        enabled: dlg.opened
        sequences: [StandardKey.Save, "Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.save()
    }
    FolderDialog {
        id: folderDialog
        title: "Subproject folder"
        onAccepted: {
            const i = dlg.browseRow
            if (i < 0 || i >= subs.count) return
            const path = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
            dlg.setRow(i, "path", App.shortenPath(path))
            if (subs.get(i).name.trim() === "") dlg.setRow(i, "name", Ui.fileName(path))
            if (subs.get(i).platform === "other") dlg.setRow(i, "platform", pt.guess(path))
        }
    }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete product?"
        message: "<b>" + Ui.escapeHtml(nameField.text.trim()) + "</b> is removed. Its folders and repositories are not touched — agents just stop seeing them as siblings."
        confirmText: "Delete product"
        confirmIcon: "trash"
        onConfirmed: {
            const id = dlg.productId
            App.workspace.deleteProduct(id)
            close()
            dlg.close()
            Store.toast("Product deleted", nameField.text.trim(), "", "info")
            dlg.deleted(id)
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 2
            label: "Name"
            Field {
                id: nameField
                Layout.fillWidth: true
                placeholderText: "e.g. Acme"
                Keys.onReturnPressed: descField.forceActiveFocus()
            }
        }
        FormRow {
            Layout.preferredWidth: 3
            label: "Description"
            hint: "optional"
            Field {
                id: descField
                Layout.fillWidth: true
                placeholderText: "e.g. Project management app on web, iOS and Android"
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 3
            label: "Dispatch workers run on"
            Segmented {
                Layout.fillWidth: true
                options: [
                    { value: "", label: "Same as agent" },
                    { value: "claude", label: "Claude Code", icon: "glyph-cc", tint: Theme.cc },
                    { value: "cmd", label: "Command Code", icon: "glyph-cmd", tint: Theme.cmd },
                    { value: "cursor", label: "Cursor", icon: "glyph-cursor", tint: Theme.cursor, enabled: App.cursorAvailable },
                    { value: "codex", label: "Codex", icon: "glyph-codex", tint: Theme.codex, enabled: App.codexAvailable },
                    { value: "opencode", label: "OpenCode", icon: "glyph-opencode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", icon: "glyph-ollama", tint: Theme.ollama }] : [])
                value: dlg.dispatchEngine
                onActivated: (v) => {
                    if (v !== dlg.dispatchEngine) { dlg.dispatchEngine = v; dlg.dispatchModel = "" }
                    value = Qt.binding(() => dlg.dispatchEngine)
                }
            }
        }
        FormRow {
            Layout.preferredWidth: 2
            label: "Model"
            hint: dlg.dispatchEngine === "" ? "agent's model" : ""
            ModelChoice {
                Layout.fillWidth: true
                enabled: dlg.dispatchEngine !== ""
                opacity: enabled ? 1 : 0.45
                engine: dlg.dispatchEngine || "claude"
                model: dlg.dispatchModel
                onEdited: (m) => dlg.dispatchModel = m
            }
        }
    }

    // ---- subprojects --------------------------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: "Subprojects"
                color: Theme.textSecondary
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Text {
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                text: subs.count < 2 ? "add at least two to dispatch between them" : Fmt.plural((dlg.rev, subs.count), "folder") + " · separate repos are fine"
                color: subs.count < 2 ? Theme.warning : Theme.textFaint
                font.pixelSize: 12
            }
            Btn {
                small: true
                iconName: "plus"
                text: "Add subproject"
                onClicked: dlg.addRow()
            }
        }
        Flickable {
            id: subsFlick
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(subsCol.implicitHeight, Math.max(160, dlg.fitHeight - 420))
            contentHeight: subsCol.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentHeight > height
            ScrollBar.vertical: AppScrollBar {}
            Column {
                id: subsCol
                width: subsFlick.width - (subsFlick.interactive ? 10 : 0)
                spacing: 8
                Repeater {
                    model: subs
                    delegate: Rectangle {
                        id: sr
                        required property int index
                        required property string name
                        required property string path
                        required property string platform
                        required property string description
                        readonly property string problem: dlg.rowProblems[index] || ""
                        readonly property bool blocking: problem === "Path required" || problem === "Duplicate name"
                        readonly property color problemTint: blocking ? Theme.danger : Theme.warning
                        width: subsCol.width
                        implicitHeight: srCol.implicitHeight + 20
                        radius: Theme.r3
                        color: Theme.surfaceRaised
                        border.color: sr.problem !== "" && sr.path !== "" ? Theme.alpha(sr.problemTint, 0.35) : Theme.border
                        ColumnLayout {
                            id: srCol
                            x: 10
                            y: 10
                            width: parent.width - 20
                            spacing: 8
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Combo {
                                    Layout.preferredWidth: 132
                                    model: pt.platforms
                                    iconName: pt.iconOf(sr.platform)
                                    labelFn: (v) => pt.labelOf(v)
                                    tintFn: (v) => pt.tintOf(v)
                                    currentIndex: Math.max(0, pt.platforms.indexOf(sr.platform))
                                    onActivated: (i) => dlg.setRow(sr.index, "platform", pt.platforms[i])
                                }
                                Field {
                                    Layout.preferredWidth: 150
                                    text: sr.name
                                    placeholderText: Ui.fileName(dlg.expand(sr.path)) || "name"
                                    onTextEdited: dlg.setRow(sr.index, "name", text)
                                }
                                Field {
                                    Layout.fillWidth: true
                                    mono: true
                                    iconName: "folder"
                                    text: sr.path
                                    placeholderText: "~/code/acme-ios"
                                    invalid: sr.blocking && sr.path !== ""
                                    onTextEdited: {
                                        dlg.setRow(sr.index, "path", text)
                                        if (sr.platform === "other" && text.length > 3) dlg.setRow(sr.index, "platform", pt.guess(text))
                                    }
                                }
                                IconBtn {
                                    boxSize: 32
                                    iconName: "folder-open"
                                    tip: "Browse…"
                                    onClicked: {
                                        dlg.browseRow = sr.index
                                        const p = dlg.expand(sr.path)
                                        folderDialog.currentFolder = Ui.fileUrl(p !== "" && App.directoryExists(p) ? p : App.homePath())
                                        folderDialog.open()
                                    }
                                }
                                IconBtn {
                                    boxSize: 32
                                    iconName: "trash"
                                    tip: "Remove subproject"
                                    hoverColor: Theme.alpha(Theme.danger, 0.14)
                                    iconColor: hovered ? Theme.danger : Theme.textMuted
                                    onClicked: { subs.remove(sr.index); dlg.rev++ }
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Field {
                                    Layout.fillWidth: true
                                    implicitHeight: 28
                                    font.pixelSize: 12
                                    text: sr.description
                                    placeholderText: "What lives here — stack, conventions, how to run it (helps agents port changes)"
                                    onTextEdited: dlg.setRow(sr.index, "description", text)
                                }
                                Row {
                                    visible: sr.path !== ""
                                    spacing: 5
                                    Icon {
                                        name: sr.problem === "" ? "check-circle" : "alert-circle"
                                        size: 13
                                        color: sr.problem === "" ? Theme.success : sr.problemTint
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                    Text {
                                        text: sr.problem === "" ? "Found" : sr.problem
                                        color: sr.problem === "" ? Theme.textFaint : sr.problemTint
                                        font.pixelSize: 11
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    footerLeft: [
        Btn {
            visible: dlg.editing
            variant: "ghost"
            iconName: "trash"
            text: "Delete…"
            onClicked: deleteDialog.open()
        },
        Row {
            visible: !dlg.editing
            spacing: 6
            Kbd { keys: "Ctrl+S"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to save"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "save"
            text: dlg.editing ? "Save product" : "Create product"
            enabled: dlg.canSave
            tipText: dlg.problemCount > 0 ? "Fix the highlighted subprojects first" : ""
            onClicked: dlg.save()
        }
    ]
}
