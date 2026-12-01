pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Experts library: searchable list | editor (runs-as settings, preprompt with preview, skills) |
// "Build with AI" panel that starts an expert-builder agent.
//   ExpertsPage { onAgentStarted: (a) => Store.openAgent(a) }
Rectangle {
    id: page
    color: Theme.paneBg

    signal agentStarted(var agent)            // expert builder agent started (it is App.currentAgent already)
    signal closeRequested()
    property bool showClose: false

    readonly property color tint: "#e879c6"   // experts accent
    property string selectedId: ""
    property bool drafting: false
    property string tab: "prompt"             // prompt | skills
    property string editorMode: "write"       // write | preview | split
    property bool aiOpen: false
    property var pendingAction: null

    // editor state (fields that aren't plain text inputs)
    property bool fIsolation: false
    property var fCaps: ({})                  // MCP servers / skills it is given (CapabilityPicker's value)
    property int skillsRev: 0
    property string savedSnapshot: ""

    readonly property string template: "You are a specialist in …\n\n## What you produce\n- \n\n## Conventions\n- \n\n## Definition of done\n- \n"
    readonly property var all: App.workspace.experts
    readonly property var current: {
        for (let i = 0; i < all.length; ++i)
            if (all[i].id === selectedId) return all[i]
        return null
    }
    readonly property bool hasEditor: drafting || current !== null
    readonly property string snapshot: hasEditor ? JSON.stringify(collect()) : ""
    readonly property bool dirty: hasEditor && snapshot !== savedSnapshot
    readonly property bool nameOk: nameField.text.trim() !== ""
    readonly property var skillProblems: {
        skillsRev
        const seen = {}
        let empty = 0, dup = 0
        for (let i = 0; i < skillsModel.count; ++i) {
            const s = slug(skillsModel.get(i).name)
            if (s === "") empty++
            else if (seen[s]) dup++
            seen[s] = true
        }
        return empty > 0 ? "Every skill needs a name" : dup > 0 ? "Skill names must be unique" : ""
    }
    readonly property bool canSave: hasEditor && nameOk && skillProblems === "" && (dirty || drafting)
    readonly property string query: searchField.text.trim().toLowerCase()
    readonly property var filtered: query === "" ? all : all.filter(e =>
        (e.name + " " + (e.description || "") + " " + (e.skills || []).join(" ")).toLowerCase().indexOf(query) >= 0
        || Ui.fuzzyScore(query, e.name) >= 0)

    // SKILL.md front matter stores the description quoted; the parser hands the quotes back
    function slug(s) { return (s || "").toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-+|-+$/g, "").substring(0, 40) }

    // ---- editor plumbing ----------------------------------------------------------------
    function collect() {
        skillsRev
        const skills = []
        for (let i = 0; i < skillsModel.count; ++i) {
            const s = skillsModel.get(i)
            skills.push({ name: s.name.trim(), description: s.description.trim(), body: s.body.trim() })
        }
        return {
            name: nameField.text.trim(), description: descField.text.trim(),
            isolation: fIsolation ? "worktree" : "", prompt: promptArea.text.trim(), skills: skills, capabilities: fCaps
        }
    }
    function loadEditor(e, asBaseline) {
        nameField.text = e.name || ""
        descField.text = e.description || ""
        fIsolation = e.isolation === "worktree"
        fCaps = e.capabilities || ({})
        promptArea.text = e.prompt || ""
        skillsModel.clear()
        const list = e.skillDetails || []
        for (let i = 0; i < list.length; ++i) {
            const s = list[i]
            skillsModel.append({ name: s.name || "", description: s.description || "", body: s.body || "", open: i === 0 })
        }
        skillsRev++
        savedSnapshot = asBaseline ? JSON.stringify(collect()) : ""
    }
    function guarded(fn) {
        if (dirty) { pendingAction = fn; discardDialog.open() }
        else fn()
    }

    // ---- actions ----------------------------------------------------------------------------
    function select(id) {
        guarded(() => {
            const e = App.workspace.expert(id)
            if (!e || !e.id) return
            drafting = false
            selectedId = id
            loadEditor(e, true)
        })
    }
    function newExpert() {
        guarded(() => {
            selectedId = ""
            drafting = true
            tab = "prompt"
            loadEditor({ prompt: template }, true)
            nameField.forceActiveFocus()
        })
    }
    function duplicate() {
        const e = collect()
        e.name = (e.name || "Untitled") + " (copy)"
        e.skillDetails = e.skills
        selectedId = ""
        drafting = true
        loadEditor(e, false)
        nameField.forceActiveFocus()
        nameField.selectAll()
    }
    function save() {
        if (!canSave) {
            if (hasEditor && !nameOk) nameField.forceActiveFocus()
            else if (skillProblems !== "") tab = "skills"
            return ""
        }
        const e = collect()
        if (current) e.id = current.id
        const id = App.workspace.saveExpert(e)
        if (!id) {
            Store.toast("Couldn't save expert", "The expert files could not be written.", "", "error")
            return ""
        }
        drafting = false
        selectedId = id
        loadEditor(App.workspace.expert(id), true)
        Store.toast("Expert saved", e.name + (e.skills.length ? " · " + Fmt.plural(e.skills.length, "skill") : ""), "", "success")
        return id
    }
    function remove() {
        if (!current) return
        const name = current.name
        App.workspace.deleteExpert(current.id)
        selectedId = ""
        drafting = false
        savedSnapshot = ""
        loadEditor({}, true)
        Store.toast("Expert deleted", name, "", "info")
    }
    function revert() {
        if (drafting) { drafting = false; loadEditor({}, true); return }
        if (current) loadEditor(App.workspace.expert(current.id), true)
    }
    function addSkill() {
        tab = "skills"
        for (let i = 0; i < skillsModel.count; ++i) skillsModel.setProperty(i, "open", false)
        skillsModel.append({ name: "", description: "", body: "", open: true })
        skillsRev++
        Qt.callLater(() => {
            skillsFlick.contentY = Math.max(0, skillsFlick.contentHeight - skillsFlick.height)
            const it = skillsRep.itemAt(skillsModel.count - 1)
            if (it) it.focusName()
        })
    }
    function openBuilder(goal) {
        aiOpen = true
        builder.refine = false
        Qt.callLater(() => goal ? builder.prefill(goal) : builder.focusGoal())
    }
    function refineWithAi() {
        if (!current) return
        aiOpen = true
        builder.refine = true
        Qt.callLater(() => builder.focusGoal())
    }

    Component.onCompleted: aiOpen = all.length === 0

    // reload the open expert when it changes underneath (e.g. the builder agent saved it)
    Connections {
        target: App.workspace
        function onExpertsChanged() {
            if (page.selectedId === "" || page.drafting) return
            const e = App.workspace.expert(page.selectedId)
            if (!e || !e.id) { page.selectedId = ""; page.savedSnapshot = ""; return }
            if (!page.dirty) page.loadEditor(e, true)
        }
    }

    Shortcut {
        enabled: page.visible && page.hasEditor
        sequences: [StandardKey.Save]
        onActivated: page.save()
    }

    ListModel { id: skillsModel }

    ConfirmActionDialog {
        id: discardDialog
        title: "Discard unsaved changes?"
        message: "Your edits to <b>" + Ui.escapeHtml(nameField.text.trim() || "this expert") + "</b> haven't been saved."
        confirmText: "Discard changes"
        onConfirmed: {
            close()
            page.savedSnapshot = page.snapshot
            const fn = page.pendingAction
            page.pendingAction = null
            if (fn) fn()
        }
    }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete expert?"
        message: "<b>" + Ui.escapeHtml(page.current ? page.current.name : "") + "</b> and its skills will be removed from your library. "
                 + "Backlogs that use it will need a new expert; running agents keep their instructions."
        confirmText: "Delete expert"
        confirmIcon: "trash"
        onConfirmed: { close(); page.remove() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- page header ------------------------------------------------------------------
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
                color: Theme.alpha(page.tint, 0.14)
                border.color: Theme.alpha(page.tint, 0.3)
                Icon { anchors.centerIn: parent; name: "graduation-cap"; size: 17; color: page.tint }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Experts"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: "Reusable specialists: a preprompt and skills they load on demand, on any engine or model"
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Btn {
                iconName: "sparkles"
                text: "Build with AI"
                variant: page.aiOpen ? "tinted" : "secondary"
                tint: Theme.orch
                onClicked: page.aiOpen ? (page.aiOpen = false) : page.openBuilder("")
            }
            Btn {
                variant: "primary"
                iconName: "plus"
                text: "New expert"
                onClicked: page.newExpert()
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

            // ---- library --------------------------------------------------------------------
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 288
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
                        placeholderText: "Search experts, skills"
                        Keys.onEscapePressed: text = ""
                    }
                    SectionHeader {
                        Layout.fillWidth: true
                        Layout.leftMargin: 18
                        Layout.rightMargin: 14
                        Layout.topMargin: 4
                        text: "Your experts"
                        detail: String(page.filtered.length)
                    }
                    ListView {
                        id: list
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.topMargin: 2
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: AppScrollBar {}
                        bottomMargin: 12
                        model: page.filtered
                        header: Item {
                            width: list.width
                            height: page.drafting ? draftCard.implicitHeight : 0
                            visible: page.drafting
                            ExpertCard {
                                id: draftCard
                                width: parent.width
                                draft: true
                                active: true
                                dirty: page.dirty
                                expert: ({ name: nameField.text.trim() || "Untitled expert",
                                           skills: (page.skillsRev, page.collect().skills.map(s => s.name).filter(n => n)) })
                            }
                        }
                        delegate: ExpertCard {
                            required property var modelData
                            width: list.width
                            expert: modelData
                            active: !page.drafting && page.selectedId === modelData.id
                            dirty: active && page.dirty
                            onClicked: page.select(modelData.id)
                        }

                        // empty / no matches
                        Column {
                            visible: list.count === 0 && !page.drafting
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            spacing: 4
                            Rectangle {
                                width: parent.width
                                height: 64
                                radius: Theme.r3
                                color: "transparent"
                                border.color: Theme.border
                                Column {
                                    anchors.centerIn: parent
                                    spacing: 3
                                    Text {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: page.query === "" ? "No experts yet" : "No matches"
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                    }
                                    Text {
                                        visible: page.query === ""
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: "Create one, or build it with AI"
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }

            // ---- editor / explainer ------------------------------------------------------------
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ExpertsIntro {
                    anchors.fill: parent
                    visible: !page.hasEditor
                    tint: page.tint
                    onBuildRequested: (goal) => page.openBuilder(goal)
                    onNewRequested: page.newExpert()
                }

                ColumnLayout {
                    anchors.fill: parent
                    visible: page.hasEditor
                    spacing: 0

                    // ---- title block ----------------------------------------------------------
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.topMargin: 14
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Badge { visible: page.drafting; text: "Draft"; iconName: "pencil"; tint: page.tint }
                            Badge { visible: page.dirty && !page.drafting; text: "Unsaved"; tint: Theme.warning }
                            Text {
                                Layout.fillWidth: true
                                text: page.current && Fmt.valid(page.current.updatedAt) ? "Edited " + Fmt.ago(page.current.updatedAt) : ""
                                color: Theme.textFaint
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                            Btn {
                                visible: page.current !== null && !page.drafting
                                small: true
                                variant: "tinted"
                                tint: Theme.orch
                                iconName: "sparkles"
                                text: "Refine with AI"
                                onClicked: page.refineWithAi()
                            }
                            Btn {
                                visible: page.current !== null && !page.drafting
                                small: true
                                iconName: "play"
                                text: "Run…"
                                enabled: !page.dirty
                                tipText: page.dirty ? "Save your changes first" : "Start an agent as this expert, on the engine and model you pick"
                                onClicked: { Store.pendingExpertId = page.current.id; Store.requestNewAgent() }
                            }
                            IconBtn {
                                iconName: "copy-plus"
                                tip: "Duplicate"
                                onClicked: page.duplicate()
                            }
                            IconBtn {
                                visible: page.current !== null && !page.drafting
                                iconName: "trash"
                                tip: "Delete expert…"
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
                            placeholderText: "Untitled expert"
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
                            placeholderText: "One line: what does this expert do, and when should a backlog use it?"
                            Keys.onReturnPressed: promptArea.area.forceActiveFocus()
                        }
                    }

                    // ---- runs-as settings ---------------------------------------------------------
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.topMargin: 12
                        implicitHeight: settingsGrid.implicitHeight + 28
                        radius: Theme.r4
                        color: Theme.surface
                        border.color: Theme.border

                        GridLayout {
                            id: settingsGrid
                            x: 14
                            y: 14
                            width: parent.width - 28
                            columns: 1
                            columnSpacing: 14
                            rowSpacing: 12

                            FormRow {
                                Layout.fillWidth: true
                                label: "Isolation"
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 32
                                    radius: Theme.r2
                                    color: page.fIsolation ? Theme.alpha(Theme.success, 0.06) : Theme.surfaceRaised
                                    border.color: page.fIsolation ? Theme.alpha(Theme.success, 0.3) : Theme.border
                                    Behavior on color { ColorAnimation { duration: Theme.dur } }
                                    HoverHandler { id: isoHov }
                                    Tip {
                                        visible: isoHov.hovered
                                        text: "Each agent works in its own git worktree + orch/* branch (git projects only)"
                                    }
                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 8
                                        spacing: 8
                                        Icon { name: "git-branch"; size: 14; color: page.fIsolation ? Theme.success : Theme.textMuted }
                                        Text {
                                            Layout.fillWidth: true
                                            text: "Own git worktree"
                                            color: page.fIsolation ? Theme.text : Theme.textSecondary
                                            font.pixelSize: 13
                                            elide: Text.ElideRight
                                        }
                                        Toggle {
                                            checked: page.fIsolation
                                            onToggled: { page.fIsolation = checked; checked = Qt.binding(() => page.fIsolation) }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // ---- tabs -------------------------------------------------------------------------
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
                                { value: "prompt", label: "Preprompt", icon: "file-text" },
                                { value: "skills", label: "Skills · " + (page.skillsRev, skillsModel.count), icon: "puzzle" },
                                { value: "access", label: "MCP & skills", icon: "plug" }
                            ]
                            value: page.tab
                            onActivated: (v) => { page.tab = v; value = Qt.binding(() => page.tab) }
                        }
                        Row {
                            visible: page.skillProblems !== ""
                            spacing: 5
                            Layout.leftMargin: 4
                            Icon { name: "alert-circle"; size: 13; color: Theme.danger; anchors.verticalCenter: parent.verticalCenter }
                            Text { text: page.skillProblems; color: Theme.danger; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
                        }
                        Item { Layout.fillWidth: true }
                        Segmented {
                            visible: page.tab === "prompt"
                            stretch: false
                            options: [
                                { value: "write", label: "Write" },
                                { value: "preview", label: "Preview" },
                                { value: "split", label: "Split" }
                            ]
                            value: page.editorMode
                            onActivated: (v) => { page.editorMode = v; value = Qt.binding(() => page.editorMode) }
                        }
                        Btn {
                            visible: page.tab === "skills"
                            iconName: "plus"
                            text: "Add skill"
                            onClicked: page.addSkill()
                        }
                        Btn {
                            visible: page.dirty && !page.drafting
                            variant: "ghost"
                            text: "Revert"
                            onClicked: page.revert()
                        }
                        Btn {
                            variant: "primary"
                            iconName: "save"
                            text: "Save"
                            enabled: page.canSave
                            tipText: "Save (Ctrl+S)"
                            onClicked: page.save()
                        }
                    }

                    // ---- preprompt ----------------------------------------------------------------------
                    RowLayout {
                        visible: page.tab === "prompt"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.leftMargin: 24
                        Layout.rightMargin: 20
                        Layout.bottomMargin: 20
                        spacing: 10
                        AreaField {
                            id: promptArea
                            visible: page.editorMode !== "preview"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.preferredWidth: 1
                            minHeight: 160
                            maxHeight: 6000
                            mono: true
                            placeholderText: "Who this expert is, what it produces, its conventions and definition of done (markdown)…"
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
                                    markdown: promptArea.text || "_No preprompt yet._"
                                }
                            }
                        }
                    }

                    // ---- MCP servers and installed skills it is given ------------------------------------
                    Flickable {
                        id: accessFlick
                        visible: page.tab === "access"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentHeight: accessCol.implicitHeight + 24
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: AppScrollBar {}

                        ColumnLayout {
                            id: accessCol
                            x: 24
                            width: accessFlick.width - 44
                            spacing: 12
                            Text {
                                Layout.fillWidth: true
                                text: "Which of your installed MCP servers and skills agents running as this expert are given. \"Default\" follows the project's and the app's choice (Settings → Tools), which is none unless set. The skills written in this expert (the Skills tab) are always included."
                                color: Theme.textMuted
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                            CapabilityPicker {
                                Layout.fillWidth: true
                                value: page.fCaps
                                onEdited: (v) => page.fCaps = v
                            }
                        }
                    }

                    // ---- skills -------------------------------------------------------------------------
                    Flickable {
                        id: skillsFlick
                        visible: page.tab === "skills"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentHeight: skillsCol.implicitHeight + 24
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: AppScrollBar {}

                        ColumnLayout {
                            id: skillsCol
                            x: 24
                            width: skillsFlick.width - 44
                            spacing: 8

                            // explainer / empty state
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: skillsHint.implicitHeight + 22
                                radius: Theme.r3
                                color: skillsModel.count === 0 ? "transparent" : Theme.alpha(page.tint, 0.05)
                                border.color: skillsModel.count === 0 ? Theme.borderStrong : Theme.alpha(page.tint, 0.18)
                                RowLayout {
                                    id: skillsHint
                                    x: 14
                                    y: 11
                                    width: parent.width - 28
                                    spacing: 12
                                    Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "puzzle"; size: 15; color: page.tint }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 3
                                        Text {
                                            visible: skillsModel.count === 0
                                            text: "No skills yet"
                                            color: Theme.textSecondary
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: "Each skill becomes a <font face=\"" + Theme.fontMono + "\">skills/&lt;name&gt;/SKILL.md</font> the agent loads only when "
                                                  + "its description matches the task — procedures, checklists, commands and examples. Keep the preprompt short and put the how-to here."
                                            textFormat: Text.StyledText
                                            color: Theme.textMuted
                                            font.pixelSize: 12
                                            wrapMode: Text.Wrap
                                            lineHeight: 1.2
                                        }
                                    }
                                    Btn {
                                        visible: skillsModel.count === 0
                                        Layout.alignment: Qt.AlignVCenter
                                        iconName: "plus"
                                        text: "Add skill"
                                        onClicked: page.addSkill()
                                    }
                                }
                            }

                            Repeater {
                                id: skillsRep
                                model: skillsModel
                                delegate: SkillEditor {
                                    id: skillDelegate
                                    required index
                                    required name
                                    required description
                                    required body
                                    required open
                                    Layout.fillWidth: true
                                    count: (page.skillsRev, skillsModel.count)
                                    onEdited: (field, value) => { skillsModel.setProperty(skillDelegate.index, field, value); page.skillsRev++ }
                                    onToggleRequested: skillsModel.setProperty(skillDelegate.index, "open", !skillDelegate.open)
                                    onMoveRequested: (d) => {
                                        const to = skillDelegate.index + d
                                        if (to < 0 || to >= skillsModel.count) return
                                        skillsModel.move(skillDelegate.index, to, 1)
                                        page.skillsRev++
                                    }
                                    onRemoveRequested: { skillsModel.remove(skillDelegate.index); page.skillsRev++ }
                                }
                            }

                            AbstractButton {
                                visible: skillsModel.count > 0
                                Layout.fillWidth: true
                                implicitHeight: 40
                                hoverEnabled: true
                                onClicked: page.addSkill()
                                background: Rectangle {
                                    radius: Theme.r4
                                    color: parent.hovered ? Theme.hover : "transparent"
                                    border.color: parent.hovered ? Theme.borderStrong : Theme.border
                                }
                                contentItem: Item {
                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 6
                                        Icon { name: "plus"; size: 14; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                                        Text { text: "Add another skill"; color: Theme.textMuted; font.pixelSize: 13; anchors.verticalCenter: parent.verticalCenter }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ---- Build with AI ------------------------------------------------------------------
            Rectangle {
                visible: page.aiOpen
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                color: Theme.border
            }
            ExpertBuilderPanel {
                id: builder
                visible: page.aiOpen
                Layout.fillHeight: true
                Layout.preferredWidth: 320
                refineId: page.current && !page.drafting ? page.current.id : ""
                refineName: page.current ? page.current.name : ""
                onAgentStarted: (a) => page.agentStarted(a)
                onCloseRequested: page.aiOpen = false
            }
        }
    }
}
