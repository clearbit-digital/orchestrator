pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// "Propose items with AI": starts a planner agent (App.backlogs.proposeItems) that explores the
// project and adds items to the backlog with its add_backlog_items tool.
//   ProposeItemsDialog { id: pd; onAgentStarted: (a) => … }   …   pd.openFor(backlogId)
ModalDialog {
    id: dlg
    property string backlogId: ""
    property var backlog: ({})
    property string engine: App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd"
    property string model: ""
    signal agentStarted(var agent)

    readonly property bool engineOk: App.engineAvailable(engine)

    function openFor(id) {
        backlogId = id
        backlog = App.backlogs.backlog(id)
        const e = backlog.expertId ? App.workspace.expert(backlog.expertId) : ({})
        engine = (e.engine === "cmd" || e.engine === "cursor" || e.engine === "codex" || e.engine === "opencode" || e.engine === "ollama") && App.engineAvailable(e.engine) ? e.engine
               : (App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd")
        model = ""
        hintArea.text = ""
        open()
    }
    function start() {
        if (!engineOk) return
        const a = App.backlogs.proposeItems(backlogId, engine, model.trim(), hintArea.text.trim())
        if (!a) {
            Store.toast("Couldn't start the planner", Theme.engineName(engine) + " is not available", "", "error")
            return
        }
        close()
        Store.toast("Planner started", "It adds its proposals to “" + (backlog.name || "the backlog") + "” as it goes.", a.id, "success")
        agentStarted(a)
    }

    title: "Propose items with AI"
    subtitle: "A planner agent explores " + (Ui.fileName(backlog.projectPath || "") || "the project") + " and adds items to “"
              + (backlog.name || "") + "”. Existing items are skipped; edit or remove proposals afterwards."
    iconName: "sparkles"
    iconTint: Theme.orch
    width: 560
    onOpened: hintArea.area.forceActiveFocus()

    Shortcut {
        enabled: dlg.opened
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.start()
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 1
            label: "Engine"
            Segmented {
                Layout.fillWidth: true
                options: [
                    { value: "claude", label: "Claude Code", icon: "glyph-cc", tint: Theme.cc, enabled: App.claudeAvailable },
                    { value: "cmd", label: "Command Code", icon: "glyph-cmd", tint: Theme.cmd, enabled: App.cmdAvailable },
                    { value: "codex", label: "Codex", icon: "glyph-codex", tint: Theme.codex, enabled: App.codexAvailable },
                    { value: "opencode", label: "OpenCode", icon: "glyph-opencode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", icon: "glyph-ollama", tint: Theme.ollama }] : [])
                value: dlg.engine
                onActivated: (v) => { dlg.engine = v; dlg.model = ""; value = Qt.binding(() => dlg.engine) }
            }
        }
        FormRow {
            Layout.preferredWidth: 1
            label: "Model"
            ModelChoice {
                Layout.fillWidth: true
                engine: dlg.engine
                model: dlg.model
                onEdited: (m) => dlg.model = m
            }
        }
    }
    FormRow {
        label: "What should it look for?"
        hint: "optional"
        AreaField {
            id: hintArea
            Layout.fillWidth: true
            minHeight: 96
            maxHeight: 200
            placeholderText: "e.g. every prop mentioned in docs/level-design.md that has no model in assets/models yet"
            onSubmitted: dlg.start()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "shield-check"; size: 13; color: Theme.textFaint }
        Text {
            Layout.fillWidth: true
            text: dlg.engine === "cmd" || dlg.engine === "opencode" ? "Runs in plan mode — it reads the project but doesn't change it."
                                       : "Runs in Ask mode — you approve any edit or command it wants to run."
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
    }

    footerLeft: [
        Row {
            spacing: 6
            Kbd { keys: "Ctrl+Enter"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to start"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "sparkles"
            text: "Start planner"
            enabled: dlg.engineOk
            tipText: dlg.engineOk ? "" : Theme.engineName(dlg.engine) + " is not installed"
            onClicked: dlg.start()
        }
    ]
}
