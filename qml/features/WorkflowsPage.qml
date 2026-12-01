pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// Full-page "workflow building mode": searchable library (yours + built-in) | editor
// with markdown preview | "Draft with AI" panel that starts a workflow-builder agent.
Rectangle {
    id: page
    color: Theme.paneBg

    signal useWorkflowRequested(string workflowId)   // "Use in new orchestrator…"
    signal agentStarted(var agent)                    // a workflow-builder agent was started
    signal closeRequested()
    property bool showClose: false

    property string selectedId: ""
    property bool drafting: false                     // unsaved new workflow in the editor
    property string editorMode: "write"               // write | preview | split
    property bool aiOpen: true
    property var saved: ({ name: "", description: "", body: "" })
    property var pendingAction: null

    // Draft with AI
    property string aiEngine: App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd"
    property string aiProject: ""

    readonly property string template: "## Where to work\n- \n\n## Splitting work\n- \n\n## Tools\n- \n\n## Verification\n- \n\n## Merging\n- \n"
    readonly property var all: App.workspace.workflows
    readonly property var current: {
        for (let i = 0; i < all.length; ++i)
            if (all[i].id === selectedId) return all[i]
        return null
    }
    readonly property bool isBuiltin: current !== null && current.builtin === true
    readonly property bool hasEditor: drafting || current !== null
    readonly property bool dirty: hasEditor && (nameField.text !== saved.name || descField.text !== saved.description
                                               || bodyArea.text !== saved.body)
    readonly property bool nameOk: nameField.text.trim() !== ""
    readonly property bool canSave: hasEditor && nameOk && (dirty || drafting || isBuiltin)
    readonly property string query: searchField.text.trim().toLowerCase()
    readonly property var filtered: query === "" ? all : all.filter(w =>
        (w.name + " " + (w.description || "")).toLowerCase().indexOf(query) >= 0 || Ui.fuzzyScore(query, w.name) >= 0)
    readonly property var userList: filtered.filter(w => !w.builtin)
    readonly property var builtinList: filtered.filter(w => w.builtin)
    readonly property var builtins: all.filter(w => w.builtin)
    readonly property var rows: {
        const out = []
        out.push({ type: "section", label: "Your workflows", count: userList.length })
        if (drafting) out.push({ type: "draft" })
        for (const w of userList) out.push({ type: "item", w: w })
        if (userList.length === 0 && !drafting) out.push({ type: "placeholder" })
        if (builtinList.length > 0) {
            out.push({ type: "section", label: "Built-in", count: builtinList.length })
            for (const w of builtinList) out.push({ type: "item", w: w })
        }
        return out
    }

    // ---- actions ----------------------------------------------------------------------
    function guarded(fn) {
        if (dirty) { pendingAction = fn; discardDialog.open() }
        else fn()
    }
    function loadEditor(name, description, body, asBaseline) {
        nameField.text = name
        descField.text = description
        bodyArea.text = body
        nameField.cursorPosition = 0
        descField.cursorPosition = 0
        bodyArea.area.cursorPosition = 0
        page.saved = asBaseline ? { name: name, description: description, body: body } : { name: "", description: "", body: "" }
    }
    function select(id) {
        guarded(() => {
            const w = App.workspace.workflow(id)
            if (!w || !w.id) return
            drafting = false
            selectedId = id
            loadEditor(w.name || "", w.description || "", w.body || "", true)
        })
    }
    function newWorkflow() {
        guarded(() => {
            selectedId = ""
            drafting = true
            loadEditor("", "", template, true)
            nameField.forceActiveFocus()
        })
    }
    function duplicate() {
        const n = (nameField.text.trim() || "Untitled") + " (copy)"
        const d = descField.text, b = bodyArea.text
        selectedId = ""
        drafting = true
        loadEditor(n, d, b, false)
        nameField.forceActiveFocus()
        nameField.selectAll()
    }
    function save() {
        if (!canSave) {
            if (hasEditor && !nameOk) nameField.forceActiveFocus()
            return ""
        }
        const wasBuiltin = isBuiltin
        const w = { name: nameField.text.trim(), description: descField.text.trim(), body: bodyArea.text }
        if (current && !current.builtin) w.id = current.id
        const id = App.workspace.saveWorkflow(w)
        if (!id) {
            Store.toast("Couldn't save workflow", "The workflow file could not be written.", "", "error")
            return ""
        }
        const stored = App.workspace.workflow(id)
        drafting = false
        selectedId = id
        loadEditor(stored.name || w.name, stored.description || "", stored.body || "", true)
        Store.toast(wasBuiltin ? "Saved as your own copy" : "Workflow saved", w.name, "", "success")
        return id
    }
    function remove() {
        if (!current || isBuiltin) return
        const name = current.name
        App.workspace.deleteWorkflow(current.id)
        selectedId = ""
        drafting = false
        loadEditor("", "", "", true)
        Store.toast("Workflow deleted", name, "", "info")
    }
    function useInOrchestrator() {
        let id = selectedId
        if (drafting || dirty) id = save()
        if (id) useWorkflowRequested(id)
    }
    function openAi() {
        aiOpen = true
        Qt.callLater(() => goalArea.area.forceActiveFocus())
    }
    // Preselect a project in the AI panel (e.g. from a project's context menu).
    function draftForProject(path) {
        aiProject = path || ""
        openAi()
    }
    function startDraft() {
        const wfId = refineToggle.visible && refineToggle.checked && current ? current.id : ""
        const a = App.workspace.startWorkflowBuilder(aiEngine, modelCombo.editText.trim(), aiProject, goalArea.text.trim(), wfId)
        if (!a) {
            Store.toast("Couldn't start the workflow builder", Theme.engineName(aiEngine) + " is not available", "", "error")
            return
        }
        goalArea.text = ""
        Store.toast("Workflow builder started", "Answer its questions — it saves the workflow here when you're done.", a.id, "success")
        agentStarted(a)
    }

    Shortcut {
        enabled: page.visible && page.hasEditor
        sequences: [StandardKey.Save]
        onActivated: page.save()
    }

    ConfirmActionDialog {
        id: discardDialog
        title: "Discard unsaved changes?"
        message: "Your edits to <b>" + Ui.escapeHtml(nameField.text.trim() || "this workflow") + "</b> haven't been saved."
        confirmText: "Discard changes"
        onConfirmed: {
            close()
            page.saved = { name: nameField.text, description: descField.text, body: bodyArea.text }
            const fn = page.pendingAction
            page.pendingAction = null
            if (fn) fn()
        }
    }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete workflow?"
        message: "<b>" + Ui.escapeHtml(page.current ? page.current.name : "") + "</b> will be removed from your library. "
                 + "Agents already running with it keep their instructions."
        confirmText: "Delete workflow"
        confirmIcon: "trash"
        onConfirmed: { close(); page.remove() }
    }
    FolderDialog {
        id: folderDialog
        title: "Project for the workflow"
        currentFolder: Ui.fileUrl(page.aiProject !== "" ? page.aiProject : App.defaultCwd)
        onAccepted: page.aiProject = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- page header ------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 67
            Layout.leftMargin: 20
            Layout.rightMargin: 14
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                radius: Theme.rad(9)
                color: Theme.alpha(Theme.orch, 0.14)
                border.color: Theme.alpha(Theme.orch, 0.3)
                Icon { anchors.centerIn: parent; name: "workflow"; size: 17; color: Theme.orch }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Workflows"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: "Playbooks for how an orchestrator and its workers split work, verify and merge"
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Btn {
                iconName: "sparkles"
                text: "Draft with AI"
                variant: page.aiOpen ? "tinted" : "secondary"
                tint: Theme.orch
                onClicked: page.aiOpen ? (page.aiOpen = false) : page.openAi()
            }
            Btn {
                variant: "primary"
                iconName: "plus"
                text: "New workflow"
                onClicked: page.newWorkflow()
            }
            IconBtn {
                visible: page.showClose
                iconName: "x"
                tip: "Close"
                onClicked: page.closeRequested()
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // ---- library --------------------------------------------------------------
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 272
                color: Theme.bgSidebar
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0
                    Field {
                        id: searchField
                        Layout.fillWidth: true
                        Layout.margins: 12
                        Layout.bottomMargin: 6
                        iconName: "search"
                        placeholderText: "Search workflows"
                        Keys.onEscapePressed: text = ""
                    }
                    ListView {
                        id: list
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: AppScrollBar {}
                        model: page.rows
                        bottomMargin: 12
                        delegate: Loader {
                            id: rowLoader
                            required property var modelData
                            required property int index
                            width: list.width
                            sourceComponent: modelData.type === "section" ? sectionC
                                           : modelData.type === "placeholder" ? placeholderC
                                           : itemC
                            Component {
                                id: sectionC
                                Item {
                                    height: rowLoader.index === 0 ? 30 : 44
                                    SectionHeader {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.leftMargin: 18
                                        anchors.rightMargin: 14
                                        text: rowLoader.modelData.label
                                        detail: String(rowLoader.modelData.count)
                                    }
                                }
                            }
                            Component {
                                id: placeholderC
                                Item {
                                    height: 58
                                    Rectangle {
                                        x: 12
                                        y: 4
                                        width: parent.width - 24
                                        height: 50
                                        radius: Theme.r3
                                        color: "transparent"
                                        border.color: Theme.border
                                        Column {
                                            anchors.centerIn: parent
                                            spacing: 2
                                            Text {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: page.query === "" ? "None of your own yet" : "No matches"
                                                color: Theme.textMuted
                                                font.pixelSize: 12
                                            }
                                            Text {
                                                visible: page.query === ""
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: "Create one, or draft it with AI"
                                                color: Theme.textFaint
                                                font.pixelSize: 11
                                            }
                                        }
                                    }
                                }
                            }
                            Component {
                                id: itemC
                                MouseArea {
                                    id: it
                                    readonly property bool isDraft: rowLoader.modelData.type === "draft"
                                    readonly property var w: isDraft ? null : rowLoader.modelData.w
                                    readonly property bool active: isDraft ? page.drafting : (page.selectedId === (w ? w.id : "") && !page.drafting)
                                    readonly property bool builtin: w !== null && w.builtin === true
                                    height: 54
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: if (!it.isDraft && it.w) page.select(it.w.id)
                                    Rectangle {
                                        x: 8
                                        width: parent.width - 16
                                        height: parent.height - 2
                                        radius: Theme.r2 + 1
                                        color: it.active ? Theme.selected : it.containsMouse ? Theme.hover : "transparent"
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    }
                                    RowLayout {
                                        x: 18
                                        width: parent.width - 34
                                        height: parent.height - 2
                                        spacing: 10
                                        Rectangle {
                                            Layout.preferredWidth: 26
                                            Layout.preferredHeight: 26
                                            radius: Theme.rad(7)
                                            readonly property color tint: it.builtin ? Theme.textMuted : Theme.orch
                                            color: Theme.alpha(tint, it.active ? 0.2 : 0.12)
                                            border.color: Theme.alpha(tint, 0.25)
                                            Icon {
                                                anchors.centerIn: parent
                                                name: it.isDraft ? "pencil" : "workflow"
                                                size: 13
                                                color: parent.tint
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 1
                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 6
                                                Text {
                                                    Layout.fillWidth: true
                                                    text: it.isDraft ? (nameField.text.trim() || "Untitled workflow") : it.w.name
                                                    color: it.active ? Theme.text : Theme.textSecondary
                                                    font.pixelSize: 13
                                                    font.weight: it.active ? Font.DemiBold : Font.Medium
                                                    elide: Text.ElideRight
                                                }
                                                Rectangle {
                                                    visible: it.active && page.dirty
                                                    Layout.preferredWidth: 6; Layout.preferredHeight: 6; radius: Theme.rad(3)
                                                    color: Theme.warning
                                                }
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: it.isDraft ? "Draft · not saved yet" : (it.w.description || "No description")
                                                color: Theme.textFaint
                                                font.pixelSize: 12
                                                elide: Text.ElideRight
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }

            // ---- editor / explainer --------------------------------------------------------
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                // ---- empty state: what workflows are ----------------------------------------
                Flickable {
                    id: intro
                    anchors.fill: parent
                    visible: !page.hasEditor
                    clip: true
                    contentHeight: introCol.implicitHeight + 64
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: AppScrollBar {}
                    ColumnLayout {
                        id: introCol
                        width: Math.min(600, intro.width - 64)
                        x: (intro.width - width) / 2
                        y: Math.max(32, (intro.height - implicitHeight) / 2 - 20)
                        spacing: 0

                        Rectangle {
                            Layout.alignment: Qt.AlignHCenter
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            radius: Theme.rad(13)
                            gradient: Gradient {
                                orientation: Gradient.Horizontal
                                GradientStop { position: 0; color: Theme.orchA }
                                GradientStop { position: 1; color: Theme.orchB }
                            }
                            border.color: Theme.alpha("#ffffff", 0.18)
                            Icon { anchors.centerIn: parent; name: "workflow"; size: 22; color: "#ffffff" }
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: 16
                            horizontalAlignment: Text.AlignHCenter
                            text: "Teach your agent team how you work"
                            color: Theme.text
                            font.pixelSize: 20
                            font.weight: Font.DemiBold
                            font.letterSpacing: -0.3
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: 8
                            horizontalAlignment: Text.AlignHCenter
                            text: "A workflow is a reusable playbook. Pick one when you start an orchestrator: it's added to the orchestrator's instructions and passed on to every worker it spawns."
                            color: Theme.textMuted
                            font.pixelSize: 13
                            wrapMode: Text.Wrap
                            lineHeight: 1.25
                        }

                        SectionHeader {
                            Layout.fillWidth: true
                            Layout.topMargin: 24
                            Layout.bottomMargin: 6
                            text: "A good workflow covers"
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: topics.implicitHeight
                            radius: Theme.r4
                            color: Theme.surface
                            border.color: Theme.border
                            Column {
                                id: topics
                                width: parent.width
                                Repeater {
                                    model: [
                                        { icon: "git-branch", tint: Theme.success, title: "Where to work",
                                          body: "Same checkout with strict file ownership, or a git worktree and branch per worker." },
                                        { icon: "layers", tint: Theme.orch, title: "How to split tasks",
                                          body: "One worker per feature or area, who owns which files, shared interfaces decided up front." },
                                        { icon: "wrench", tint: Theme.warning, title: "How to use tools",
                                          body: "Which commands, test runners and MCP servers to use — and what to avoid." },
                                        { icon: "check-circle", tint: Theme.info, title: "How to verify",
                                          body: "Builds, tests and reviews that must pass before a worker reports done." },
                                        { icon: "git-fork", tint: Theme.cc, title: "How to merge",
                                          body: "Who reviews diffs, merge order, conflict handling and the final test run." }
                                    ]
                                    delegate: Item {
                                        id: topic
                                        required property var modelData
                                        required property int index
                                        width: topics.width
                                        height: topicRow.implicitHeight + 24
                                        Rectangle {
                                            visible: topic.index > 0
                                            x: 14
                                            width: parent.width - 28
                                            height: 1
                                            color: Theme.borderSoft
                                        }
                                        RowLayout {
                                            id: topicRow
                                            x: 14
                                            y: 12
                                            width: parent.width - 28
                                            spacing: 12
                                            Rectangle {
                                                Layout.alignment: Qt.AlignTop
                                                Layout.preferredWidth: 28
                                                Layout.preferredHeight: 28
                                                radius: Theme.rad(8)
                                                color: Theme.alpha(topic.modelData.tint, 0.12)
                                                border.color: Theme.alpha(topic.modelData.tint, 0.25)
                                                Icon { anchors.centerIn: parent; name: topic.modelData.icon; size: 14; color: topic.modelData.tint }
                                            }
                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 2
                                                Text { text: topic.modelData.title; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                                                Text {
                                                    Layout.fillWidth: true
                                                    text: topic.modelData.body
                                                    color: Theme.textMuted
                                                    font.pixelSize: 12
                                                    wrapMode: Text.Wrap
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.alignment: Qt.AlignHCenter
                            Layout.topMargin: 22
                            spacing: 8
                            Btn {
                                variant: "primary"
                                iconName: "sparkles"
                                text: "Draft with AI"
                                onClicked: page.openAi()
                            }
                            Btn {
                                iconName: "plus"
                                text: "New blank workflow"
                                onClicked: page.newWorkflow()
                            }
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            Layout.topMargin: 18
                            text: "or start from a built-in"
                            color: Theme.textFaint
                            font.pixelSize: 12
                        }
                        GridLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: 8
                            columns: introCol.width > 520 ? 3 : 1
                            columnSpacing: 8
                            rowSpacing: 8
                            Repeater {
                                model: page.builtins
                                delegate: MouseArea {
                                    id: bt
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    Layout.fillHeight: true
                                    implicitHeight: btCol.implicitHeight + 22
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: page.select(bt.modelData.id)
                                    Rectangle {
                                        anchors.fill: parent
                                        radius: Theme.r3
                                        color: bt.containsMouse ? Theme.surfaceHover : Theme.surface
                                        border.color: bt.containsMouse ? Theme.borderStrong : Theme.border
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    }
                                    ColumnLayout {
                                        id: btCol
                                        x: 12
                                        y: 11
                                        width: parent.width - 24
                                        spacing: 4
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 6
                                            Icon { name: "workflow"; size: 13; color: Theme.textMuted }
                                            Text {
                                                Layout.fillWidth: true
                                                text: bt.modelData.name
                                                color: Theme.textSecondary
                                                font.pixelSize: 12
                                                font.weight: Font.DemiBold
                                                elide: Text.ElideRight
                                            }
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: bt.modelData.description
                                            color: Theme.textFaint
                                            font.pixelSize: 11
                                            wrapMode: Text.Wrap
                                            maximumLineCount: 3
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // ---- editor ---------------------------------------------------------------
                ColumnLayout {
                    anchors.fill: parent
                    visible: page.hasEditor
                    spacing: 0

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.topMargin: 16
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Badge {
                                visible: page.isBuiltin
                                text: "Built-in"
                                iconName: "shield"
                                tint: Theme.textMuted
                            }
                            Badge {
                                visible: page.drafting
                                text: "Draft"
                                iconName: "pencil"
                                tint: Theme.orch
                            }
                            Badge {
                                visible: page.dirty && !page.drafting
                                text: "Unsaved"
                                tint: Theme.warning
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.current && !page.isBuiltin && Fmt.valid(page.current.updatedAt)
                                      ? "Edited " + Fmt.ago(page.current.updatedAt) : ""
                                color: Theme.textFaint
                                font.pixelSize: 12
                            }
                            IconBtn {
                                iconName: "copy-plus"
                                tip: "Duplicate"
                                onClicked: page.duplicate()
                            }
                            IconBtn {
                                visible: page.current !== null && !page.isBuiltin && !page.drafting
                                iconName: "trash"
                                tip: "Delete workflow…"
                                hoverColor: Theme.alpha(Theme.danger, 0.14)
                                iconColor: hovered ? Theme.danger : Theme.textMuted
                                onClicked: deleteDialog.open()
                            }
                        }
                        Field {
                            id: nameField
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            implicitHeight: 38
                            flat: true
                            leftPadding: 0
                            font.pixelSize: 20
                            font.weight: Font.DemiBold
                            placeholderText: "Untitled workflow"
                            invalid: page.drafting && text.trim() === "" && page.dirty
                            Keys.onReturnPressed: descField.forceActiveFocus()
                        }
                        Field {
                            id: descField
                            Layout.fillWidth: true
                            implicitHeight: 26
                            flat: true
                            leftPadding: 0
                            color: Theme.textSecondary
                            placeholderText: "One line: when should someone pick this workflow?"
                            Keys.onReturnPressed: bodyArea.area.forceActiveFocus()
                        }
                    }

                    Rectangle {
                        visible: page.isBuiltin
                        Layout.fillWidth: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.topMargin: 10
                        implicitHeight: 34
                        radius: Theme.r2
                        color: Theme.alpha(Theme.info, 0.07)
                        border.color: Theme.alpha(Theme.info, 0.2)
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 8
                            Icon { name: "info"; size: 14; color: Theme.info }
                            Text {
                                Layout.fillWidth: true
                                text: "Built-in template — saving creates your own editable copy."
                                color: Theme.textSecondary
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.topMargin: 14
                        Layout.bottomMargin: 10
                        spacing: 8
                        Segmented {
                            stretch: false
                            options: [
                                { value: "write", label: "Write" },
                                { value: "preview", label: "Preview" },
                                { value: "split", label: "Split" }
                            ]
                            value: page.editorMode
                            onActivated: (v) => page.editorMode = v
                        }
                        Item { Layout.fillWidth: true }
                        Btn {
                            variant: "tinted"
                            tint: Theme.orch
                            iconName: "network"
                            text: "Use in new orchestrator…"
                            enabled: page.nameOk
                            tipText: page.dirty || page.drafting ? "Saves first" : ""
                            onClicked: page.useInOrchestrator()
                        }
                        Btn {
                            variant: "primary"
                            iconName: "save"
                            text: page.isBuiltin && !page.dirty ? "Save copy" : "Save"
                            enabled: page.canSave
                            tipText: "Save (Ctrl+S)"
                            onClicked: page.save()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.bottomMargin: 20
                        spacing: 10
                        AreaField {
                            id: bodyArea
                            visible: page.editorMode !== "preview"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.preferredWidth: 1
                            minHeight: 200
                            maxHeight: 6000
                            mono: true
                            placeholderText: "Markdown instructions for the orchestrator and its workers…"
                        }
                        Rectangle {
                            visible: page.editorMode !== "write"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.preferredWidth: 1
                            radius: Theme.r2
                            color: Theme.surface
                            border.color: Theme.border
                            Flickable {
                                id: pv
                                anchors.fill: parent
                                anchors.margins: 1
                                clip: true
                                contentHeight: md.height + 32
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: AppScrollBar {}
                                MarkdownView {
                                    id: md
                                    x: 16
                                    y: 14
                                    width: pv.width - 32
                                    markdown: bodyArea.text
                                }
                            }
                        }
                    }
                }
            }

            // ---- Draft with AI -------------------------------------------------------------
            Rectangle {
                visible: page.aiOpen
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                color: Theme.border
            }
            Rectangle {
                id: aiPanel
                visible: page.aiOpen
                Layout.fillHeight: true
                Layout.preferredWidth: 320
                color: Theme.bgSidebar

                readonly property var favs: page.favsOf(page.aiEngine, Store.favRev)
                readonly property var projects: App.workspace.projects.map(p => p.path)
                readonly property var projectChoices: {
                    const l = [""].concat(projects)
                    if (page.aiProject !== "" && l.indexOf(page.aiProject) < 0) l.push(page.aiProject)
                    return l
                }

                // soft glow at the top
                Rectangle {
                    width: parent.width
                    height: 140
                    gradient: Gradient {
                        GradientStop { position: 0; color: Theme.alpha(Theme.orch, 0.09) }
                        GradientStop { position: 1; color: Theme.alpha(Theme.orch, 0) }
                    }
                }

                Flickable {
                    id: aiFlick
                    anchors.fill: parent
                    clip: true
                    contentHeight: aiCol.implicitHeight + 36
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: AppScrollBar {}

                    ColumnLayout {
                        id: aiCol
                        x: 18
                        y: 18
                        width: aiFlick.width - 36
                        spacing: 14

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Rectangle {
                                Layout.preferredWidth: 30
                                Layout.preferredHeight: 30
                                radius: Theme.rad(8)
                                gradient: Gradient {
                                    orientation: Gradient.Horizontal
                                    GradientStop { position: 0; color: Theme.orchA }
                                    GradientStop { position: 1; color: Theme.orchB }
                                }
                                Icon { anchors.centerIn: parent; name: "sparkles"; size: 15; color: "#ffffff" }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: "Draft with AI"
                                color: Theme.text
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                            }
                            IconBtn {
                                iconName: "x"
                                tip: "Hide panel"
                                boxSize: 24
                                iconSize: 14
                                onClicked: page.aiOpen = false
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: -6
                            text: "An agent interviews you about how your team should work, drafts the workflow and saves it to this library."
                            color: Theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            lineHeight: 1.2
                        }

                        FormRow {
                            label: "Engine"
                            Segmented {
                                Layout.fillWidth: true
                                options: [
                                    { value: "claude", label: "Claude Code", icon: "glyph-cc", tint: Theme.cc, enabled: App.claudeAvailable },
                                    { value: "cmd", label: "Command Code", icon: "glyph-cmd", tint: Theme.cmd, enabled: App.cmdAvailable },
                                    { value: "codex", label: "Codex", icon: "glyph-codex", tint: Theme.codex, enabled: App.codexAvailable },
                                    { value: "opencode", label: "OpenCode", icon: "glyph-opencode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                                ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", icon: "glyph-ollama", tint: Theme.ollama }] : [])
                                value: page.aiEngine
                                onActivated: (v) => { page.aiEngine = v; modelCombo.currentIndex = 0; modelCombo.editText = "" }
                            }
                        }
                        FormRow {
                            label: "Model"
                            hint: "favourites first"
                            Combo {
                                id: modelCombo
                                Layout.fillWidth: true
                                editable: true
                                mono: true
                                model: [""].concat(aiPanel.favs)
                                labelFn: (v) => v === "" ? "Default" : v
                                hintFn: (v) => v === "" ? "Engine default" : App.isFreeModel(page.aiEngine, v) ? "Free" : ""
                                placeholder: "Default model"
                            }
                        }
                        FormRow {
                            label: "Project"
                            hint: "optional"
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Combo {
                                    id: projectCombo
                                    Layout.fillWidth: true
                                    iconName: "folder"
                                    model: aiPanel.projectChoices
                                    labelFn: (v) => v === "" ? "Any project" : (Ui.fileName(v) || v)
                                    hintFn: (v) => v === "" ? "A general workflow, not tied to one repo" : App.shortenPath(v)
                                    popupWidth: 280
                                    currentIndex: Math.max(0, aiPanel.projectChoices.indexOf(page.aiProject))
                                    onActivated: (i) => {
                                        page.aiProject = aiPanel.projectChoices[i]
                                        projectCombo.currentIndex = Qt.binding(() => Math.max(0, aiPanel.projectChoices.indexOf(page.aiProject)))
                                    }
                                }
                                IconBtn {
                                    boxSize: 32
                                    iconName: "folder-open"
                                    tip: "Browse…"
                                    onClicked: folderDialog.open()
                                }
                            }
                        }
                        FormRow {
                            label: "Goal"
                            hint: "optional"
                            AreaField {
                                id: goalArea
                                Layout.fillWidth: true
                                minHeight: 104
                                maxHeight: 200
                                placeholderText: "What should the workflow achieve?"
                                onSubmitted: page.startDraft()
                            }
                            Text {
                                Layout.fillWidth: true
                                text: "e.g. “3 workers in their own worktrees, a reviewer on a different engine checks each branch, merge only after the tests pass”"
                                color: Theme.textFaint
                                font.pixelSize: 11
                                wrapMode: Text.Wrap
                            }
                        }
                        RowLayout {
                            id: refineToggle
                            property alias checked: refineSw.checked
                            visible: page.current !== null && !page.drafting
                            Layout.fillWidth: true
                            spacing: 10
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                Text {
                                    Layout.fillWidth: true
                                    text: "Start from “" + (page.current ? page.current.name : "") + "”"
                                    color: Theme.text
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    elide: Text.ElideRight
                                }
                                Text {
                                    text: page.isBuiltin ? "Refines it into your own copy" : "Refines the selected workflow"
                                    color: Theme.textFaint
                                    font.pixelSize: 11
                                }
                            }
                            Toggle { id: refineSw }
                        }
                        Btn {
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            variant: "primary"
                            iconName: "sparkles"
                            text: "Start drafting"
                            shortcutHint: "Ctrl+Enter"
                            enabled: App.engineAvailable(page.aiEngine)
                            onClicked: page.startDraft()
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "shield-check"; size: 13; color: Theme.textFaint }
                            Text {
                                Layout.fillWidth: true
                                text: "Runs in plan mode — it reads the project but won't change your code."
                                color: Theme.textFaint
                                font.pixelSize: 11
                                wrapMode: Text.Wrap
                            }
                        }

                        Rectangle { Layout.fillWidth: true; Layout.topMargin: 4; Layout.preferredHeight: 1; color: Theme.border }
                        SectionHeader { Layout.fillWidth: true; text: "How it works" }
                        Repeater {
                            model: [
                                ["1", "Interview", "A few focused questions about where agents work, how to split and verify."],
                                ["2", "Draft", "It writes the workflow as markdown and shows it to you in the conversation."],
                                ["3", "Save", "When you're happy it saves it here — ready for your next orchestrator."]
                            ]
                            delegate: RowLayout {
                                id: step
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 10
                                Rectangle {
                                    Layout.alignment: Qt.AlignTop
                                    Layout.preferredWidth: 20
                                    Layout.preferredHeight: 20
                                    radius: Theme.rad(10)
                                    color: Theme.alpha(Theme.orch, 0.14)
                                    border.color: Theme.alpha(Theme.orch, 0.3)
                                    Text {
                                        anchors.centerIn: parent
                                        text: step.modelData[0]
                                        color: Theme.orch
                                        font.pixelSize: 10
                                        font.weight: Font.Bold
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Text { text: step.modelData[1]; color: Theme.textSecondary; font.pixelSize: 12; font.weight: Font.DemiBold }
                                    Text {
                                        Layout.fillWidth: true
                                        text: step.modelData[2]
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // `rev` only makes bindings re-evaluate (favourites aren't notifiable)
    function favsOf(engine, rev) { return App.favouriteModels(engine) }
}
