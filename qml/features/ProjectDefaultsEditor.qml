pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Per-project defaults for new agents: engine, model, effort, permission mode.
// Empty values fall back to the app-wide defaults. `value` is what
// App.workspace.setProjectDefaults() takes; load() reads the saved ones.
ColumnLayout {
    id: ed
    property string engine: ""
    property string model: ""
    property string effort: ""
    property string permissionMode: ""
    property var caps: ({})   // MCP servers / skills new agents here are given (CapabilityPicker's value)
    property string path: ""
    readonly property var value: {
        const v = engine === "" ? ({}) : ({ engine: engine, model: model, effort: effort, permissionMode: permissionMode })
        if (caps.mcp !== undefined || caps.skills !== undefined) v.capabilities = caps
        return v
    }
    readonly property var levels: engine === "" ? [] : App.effortLevels(engine, model)
    readonly property var modes: engine === "" ? [] : App.permissionModesFor(engine)
    spacing: 10

    function load(path) {
        const d = App.workspace.projectDefaults(path) || ({})
        engine = d.engine || ""
        model = d.model || ""
        effort = d.effort || ""
        permissionMode = d.permissionMode || ""
        caps = d.capabilities || ({})
        ed.path = path
        modelCombo.editText = model
    }
    function same(d) {
        d = d || ({})
        return (d.engine || "") === engine && (engine === "" || ((d.model || "") === model && (d.effort || "") === effort
                                                                 && (d.permissionMode || "") === permissionMode))
               && JSON.stringify(d.capabilities || ({})) === JSON.stringify(caps)
    }

    onEngineChanged: {
        if (modes.indexOf(permissionMode) < 0) permissionMode = ""
    }
    onLevelsChanged: if (effort !== "" && levels.indexOf(effort) < 0) effort = ""

    FormRow {
        label: "Engine"
        hint: ed.engine === "" ? "new agents here use the app-wide defaults" : "used when you don't pick one"
        Segmented {
            Layout.fillWidth: true
            options: [
                { value: "", label: "App default" },
                { value: "claude", label: "Claude Code", enabled: App.claudeAvailable },
                { value: "cmd", label: "Command Code", enabled: App.cmdAvailable },
                { value: "codex", label: "Codex", enabled: App.codexAvailable },
                { value: "opencode", label: "OpenCode", enabled: App.opencodeAvailable }
            ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama" }] : [])
            value: ed.engine
            onActivated: (v) => {
                if (v === ed.engine) return
                ed.engine = v
                ed.model = ""
                modelCombo.editText = ""
                ed.effort = ""
            }
        }
    }

    RowLayout {
        visible: ed.engine !== ""
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 3
            label: "Model"
            Combo {
                id: modelCombo
                Layout.fillWidth: true
                editable: true
                searchable: true
                mono: true
                readonly property var favs: (Store.favRev, ed.engine === "" ? [] : App.favouriteModels(ed.engine))
                model: ed.engine === "" ? [] : [""].concat(favs).concat((App.cursorVersion, App.modelsFor(ed.engine)).filter(m => m !== "" && favs.indexOf(m) < 0))
                labelFn: (v) => v === "" ? "Default" : v
                hintFn: (v) => v === "" ? "Engine default"
                                          : [favs.indexOf(v) >= 0 ? "★ Favourite" : "", ed.engine !== "" && App.isFreeModel(ed.engine, v) ? "Free" : ""].filter(x => x !== "").join("  ·  ")
                placeholder: "Default model"
                onEditTextChanged: ed.model = editText.trim()
            }
        }
        FormRow {
            Layout.preferredWidth: 2
            label: "Effort"
            hint: ed.levels.length === 0 ? "not supported" : ""
            Combo {
                Layout.fillWidth: true
                enabled: ed.levels.length > 0
                model: [""].concat(ed.levels)
                currentIndex: Math.max(0, model.indexOf(ed.effort))
                labelFn: (v) => v === "" ? "Auto" : Theme.effortLabel(v)
                onActivated: (i) => ed.effort = model[i]
            }
        }
        FormRow {
            Layout.preferredWidth: 2
            label: "Permissions"
            error: ed.permissionMode === "auto" && !App.supportsAutoMode(ed.engine, ed.model) ? "Auto needs Sonnet, Opus or Fable" : ""
            Combo {
                Layout.fillWidth: true
                model: [""].concat(ed.modes)
                currentIndex: Math.max(0, model.indexOf(ed.permissionMode))
                labelFn: (v) => v === "" ? "App default" : Theme.permissionModeLabel(v)
                hintFn: (v) => v === "" ? "Settings → Permissions" : Theme.permissionModeHint(v)
                tintFn: (v) => v === "" ? Theme.textMuted : Theme.permissionModeColor(v)
                iconName: "shield"
                popupWidth: 280
                onActivated: (i) => ed.permissionMode = model[i]
            }
        }
    }

    FormRow {
        label: "MCP servers & skills"
        hint: "what agents here are given when an expert or the new-agent dialog doesn't choose"
        CapabilityPicker {
            Layout.fillWidth: true
            cwd: ed.path
            engine: ed.engine === "" ? "claude" : ed.engine
            value: ed.caps
            inheritLabel: "App default"
            onEdited: (v) => ed.caps = v
        }
    }
}
