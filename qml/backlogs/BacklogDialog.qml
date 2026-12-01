pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// Create or edit a backlog: name, description, project, expert ("Create expert…"), mode, concurrency.
//   BacklogDialog { id: bd; onCreated: (id) => page.selectedId = id; onCreateExpertRequested: … }
//   bd.openNew(projectPath)   /   bd.openEdit(backlogId)
ModalDialog {
    id: dlg
    property string backlogId: ""             // edit mode when set
    property string mode: "fresh"
    property int concurrency: 1
    property string expertId: ""
    signal created(string backlogId)
    signal saved(string backlogId)
    signal deleted(string backlogId)
    signal createExpertRequested()

    readonly property bool editing: backlogId !== ""
    readonly property string projectPath: expand(projectCombo.editText.trim())
    readonly property bool projectOk: projectPath !== "" && App.directoryExists(projectPath)
    readonly property bool nameOk: nameField.text.trim() !== ""
    readonly property bool canSave: nameOk && (projectOk || editing && projectPath === original.projectPath)
    readonly property var experts: App.workspace.experts
    readonly property var expertChoices: [""].concat(experts.map(e => e.id)).concat(["__new__"])
    readonly property var expert: {
        for (const e of experts) if (e.id === expertId) return e
        return null
    }
    property var original: ({})

    function expand(p) { return p.startsWith("~") ? App.homePath() + p.substring(1) : p }
    function fillProjects(current) {
        const dirs = App.workspace.projects.map(p => p.path)
        for (const d of App.recentDirectories()) if (dirs.indexOf(d) < 0) dirs.push(d)
        if (current && dirs.indexOf(current) < 0) dirs.unshift(current)
        projectCombo.model = dirs
        projectCombo.editText = App.shortenPath(current || (dirs.length > 0 ? dirs[0] : App.defaultCwd))
    }
    function openNew(projectPath) {
        backlogId = ""
        original = ({})
        nameField.text = ""
        descField.text = ""
        mode = "fresh"
        concurrency = 1
        expertId = experts.length === 1 ? experts[0].id : ""
        fillProjects(projectPath || "")
        open()
    }
    function openEdit(id) {
        const b = App.backlogs.backlog(id)
        if (!b || !b.id) return
        backlogId = id
        original = b
        nameField.text = b.name || ""
        descField.text = b.description || ""
        mode = b.mode === "single" ? "single" : "fresh"
        concurrency = b.concurrency || 1
        expertId = b.expertId || ""
        fillProjects(b.projectPath || "")
        open()
    }
    function submit() {
        if (!canSave) {
            if (!nameOk) nameField.forceActiveFocus()
            return
        }
        const m = {
            name: nameField.text.trim(), description: descField.text.trim(), projectPath: projectPath,
            expertId: expertId, mode: mode, concurrency: concurrency
        }
        if (editing) {
            App.backlogs.updateBacklog(backlogId, m)
            close()
            saved(backlogId)
        } else {
            const id = App.backlogs.createBacklog(m)
            if (!id) {
                Store.toast("Couldn't create backlog", "", "", "error")
                return
            }
            close()
            Store.toast("Backlog created", m.name, "", "success")
            created(id)
        }
    }

    title: editing ? "Edit backlog" : "New backlog"
    subtitle: editing ? "Changes apply to items that start from now on." : "A typed queue of work for one project, worked through by an expert."
    iconName: "list-todo"
    width: 600
    onOpened: nameField.forceActiveFocus()

    Shortcut {
        enabled: dlg.opened
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.submit()
    }
    FolderDialog {
        id: folderDialog
        title: "Project folder"
        currentFolder: Ui.fileUrl(dlg.projectOk ? dlg.projectPath : App.defaultCwd)
        onAccepted: projectCombo.editText = App.shortenPath(decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, "")))
    }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete backlog?"
        message: "<b>" + Ui.escapeHtml(dlg.original.name || "") + "</b> and its " + Fmt.plural(dlg.original.total || 0, "item")
                 + " will be deleted. Agents that are already working keep running."
        confirmText: "Delete backlog"
        confirmIcon: "trash"
        onConfirmed: {
            const id = dlg.backlogId
            App.backlogs.deleteBacklog(id)
            close()
            dlg.close()
            Store.toast("Backlog deleted", dlg.original.name || "", "", "info")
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
                placeholderText: "e.g. 3D props"
                Keys.onReturnPressed: descField.forceActiveFocus()
            }
        }
        FormRow {
            Layout.preferredWidth: 3
            label: "Description"
            hint: "given to every item's agent"
            Field {
                id: descField
                Layout.fillWidth: true
                placeholderText: "e.g. Low-poly props for the forest level"
            }
        }
    }

    FormRow {
        label: "Project"
        error: dlg.projectPath === "" ? "Required" : !dlg.projectOk && !(dlg.editing && dlg.projectPath === dlg.original.projectPath) ? "Directory not found" : ""
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Combo {
                id: projectCombo
                Layout.fillWidth: true
                editable: true
                mono: true
                iconName: "folder"
                labelFn: (v) => App.shortenPath(v)
                onActivated: (i) => editText = App.shortenPath(model[i])
            }
            Btn {
                iconName: "folder-open"
                text: "Browse…"
                onClicked: folderDialog.open()
            }
        }
    }

    FormRow {
        label: "Expert"
        hint: "works through every item"
        Combo {
            id: expertCombo
            Layout.fillWidth: true
            iconName: "graduation-cap"
            model: dlg.expertChoices
            popupWidth: 420
            labelFn: (v) => {
                if (v === "") return "No expert — plain Claude Code agent"
                if (v === "__new__") return "Create expert…"
                for (const e of dlg.experts) if (e.id === v) return e.name
                return "Missing expert"
            }
            hintFn: (v) => {
                if (v === "") return "A plain agent, no preprompt or skills"
                if (v === "__new__") return "Opens the Experts page"
                for (const e of dlg.experts) if (e.id === v)
                    return (e.skills || []).length ? Fmt.plural(e.skills.length, "skill") : "No skills"
                return ""
            }
            tintFn: (v) => {
                if (v === "" || v === "__new__") return v === "__new__" ? "#e879c6" : Theme.textFaint
                for (const e of dlg.experts) if (e.id === v) return "#e879c6"
                return Theme.warning
            }
            currentIndex: Math.max(0, dlg.expertChoices.indexOf(dlg.expertId))
            onActivated: (i) => {
                const v = dlg.expertChoices[i]
                if (v === "__new__") {
                    dlg.close()
                    dlg.createExpertRequested()
                    return
                }
                dlg.expertId = v
                currentIndex = Qt.binding(() => Math.max(0, dlg.expertChoices.indexOf(dlg.expertId)))
            }
        }
        // expert summary
        Rectangle {
            visible: dlg.expert !== null
            Layout.fillWidth: true
            implicitHeight: expRow.implicitHeight + 18
            radius: Theme.r2
            color: Theme.alpha("#e879c6", 0.04)
            border.color: Theme.alpha("#e879c6", 0.16)
            RowLayout {
                id: expRow
                x: 10
                y: 9
                width: parent.width - 20
                spacing: 10
                Icon { name: "graduation-cap"; size: 16; color: "#e879c6" }
                Text {
                    Layout.fillWidth: true
                    text: dlg.expert ? (dlg.expert.description || dlg.expert.name) : ""
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                Repeater {
                    model: dlg.expert ? (dlg.expert.skills || []).slice(0, 3) : []
                    delegate: Badge {
                        required property string modelData
                        text: modelData
                        iconName: "puzzle"
                        tint: Theme.textMuted
                        mono: true
                    }
                }
            }
        }
        Text {
            visible: dlg.experts.length === 0
            Layout.fillWidth: true
            text: "No experts yet — create one so every item is handled with the same preprompt and skills."
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 3
            label: "Agents"
            Segmented {
                Layout.fillWidth: true
                options: [
                    { value: "fresh", label: "Fresh per item", icon: "layers" },
                    { value: "single", label: "One long-lived", icon: "bot" }
                ]
                value: dlg.mode
                onActivated: (v) => { dlg.mode = v; value = Qt.binding(() => dlg.mode) }
            }
        }
        FormRow {
            Layout.preferredWidth: 2
            label: "In parallel"
            hint: dlg.mode === "single" ? "one agent" : "1–8"
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 32
                radius: Theme.r2
                color: Theme.surfaceRaised
                border.color: Theme.border
                opacity: dlg.mode === "single" ? 0.45 : 1
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 2
                    spacing: 0
                    IconBtn {
                        boxSize: 28
                        iconName: "minus"
                        enabled: dlg.mode !== "single" && dlg.concurrency > 1
                        onClicked: dlg.concurrency = Math.max(1, dlg.concurrency - 1)
                    }
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: dlg.mode === "single" ? "1" : dlg.concurrency
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        font.family: Theme.fontMono
                    }
                    IconBtn {
                        boxSize: 28
                        iconName: "plus"
                        enabled: dlg.mode !== "single" && dlg.concurrency < 8
                        onClicked: dlg.concurrency = Math.min(8, dlg.concurrency + 1)
                    }
                }
            }
        }
    }
    Text {
        Layout.fillWidth: true
        Layout.topMargin: -8
        text: dlg.mode === "single"
              ? "One agent works through the items in order and keeps its context between them — good when items build on each other."
              : "Every item gets a new agent with a clean context" + (dlg.concurrency > 1 ? ", up to " + dlg.concurrency + " at a time." : ", one after another.")
        color: Theme.textFaint
        font.pixelSize: 12
        wrapMode: Text.Wrap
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
            Kbd { keys: "Ctrl+Enter"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to create"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: dlg.editing ? "save" : "plus"
            text: dlg.editing ? "Save changes" : "Create backlog"
            enabled: dlg.canSave
            onClicked: dlg.submit()
        }
    ]
}
