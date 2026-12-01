pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Which of your installed MCP servers and skills agents are given. `value` is {mcp?: [ids], skills?: [ids]}
// (what App.createAgent's `capabilities`, an expert's / project's / the app default's `capabilities` hold): a
// category that is missing inherits ("Default"; with nothing above to inherit from, that is none), ["*"] is
// everything, a list is exactly those. The control only reports edits (edited(newValue)); the owner keeps the value.
ColumnLayout {
    id: p
    property string cwd: ""
    property string engine: "claude"
    property var value: ({})
    // False where nothing sits above this choice to inherit from (the app-wide default).
    property bool allowInherit: true
    property string inheritLabel: "Default"
    signal edited(var value)

    // What can be chosen, read when the working directory changes.
    readonly property var catalog: App.capabilityCatalog(cwd)
    readonly property var mcpList: catalog.mcp || []
    readonly property var skillList: catalog.skills || []
    // Claude Code takes MCP servers per session; Command Code takes skills per session; Cursor takes neither.
    readonly property bool mcpSupported: engine === "claude" || engine === "ollama" // ollama: Claude Code too
    readonly property bool skillsSupported: engine === "claude" || engine === "ollama" || engine === "cmd"
    spacing: 14

    function modeOf(category) {
        const v = value ? value[category] : undefined
        if (v === undefined || v === null) return allowInherit ? "inherit" : "some"
        return v.indexOf("*") >= 0 ? "all" : "some"
    }
    function listOf(category) {
        const v = value ? value[category] : undefined
        return v && v.indexOf("*") < 0 ? v : []
    }
    function emit(category, list) {
        const next = {}
        for (const k of ["mcp", "skills"])
            if (value && value[k] !== undefined && value[k] !== null) next[k] = value[k]
        if (list === null) delete next[category]
        else next[category] = list
        edited(next)
    }
    function setMode(category, mode, items) {
        if (mode === "inherit") emit(category, null)
        else if (mode === "all") emit(category, ["*"])
        else if (modeOf(category) !== "some") {
            // Start from everything ticked: switching to a choice shouldn't silently remove all of it.
            const all = []
            for (const it of items) all.push(it.id)
            emit(category, all)
        }
    }
    function toggle(category, id, on) {
        const cur = listOf(category).slice()
        const i = cur.indexOf(id)
        if (on && i < 0) cur.push(id)
        else if (!on && i >= 0) cur.splice(i, 1)
        emit(category, cur)
    }

    component Section: ColumnLayout {
        id: sec
        property string category
        property string title
        property string noun
        property var items: []
        property bool supported: true
        property string unsupportedNote: ""
        Layout.fillWidth: true
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: sec.title
                color: Theme.textSecondary
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Item { Layout.fillWidth: true }
            Segmented {
                visible: sec.supported
                stretch: false
                segmentHeight: 22
                options: {
                    const o = []
                    if (p.allowInherit) o.push({ value: "inherit", label: p.inheritLabel })
                    o.push({ value: "all", label: "All" })
                    o.push({ value: "some", label: "Only selected" })
                    return o
                }
                value: p.modeOf(sec.category)
                onActivated: (v) => p.setMode(sec.category, v, sec.items)
            }
        }
        Text {
            visible: !sec.supported
            Layout.fillWidth: true
            text: sec.unsupportedNote
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
        Text {
            visible: sec.supported && p.modeOf(sec.category) === "some" && sec.items.length === 0
            Layout.fillWidth: true
            text: "No " + sec.noun + " found."
            color: Theme.textFaint
            font.pixelSize: 12
        }
        Text {
            visible: sec.supported && p.modeOf(sec.category) === "some" && sec.items.length > 0 && p.listOf(sec.category).length === 0
            Layout.fillWidth: true
            text: "None selected — agents get no " + sec.noun + "."
            color: Theme.textFaint
            font.pixelSize: 12
        }
        GridLayout {
            visible: sec.supported && p.modeOf(sec.category) === "some" && sec.items.length > 0
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 12
            rowSpacing: 6
            Repeater {
                model: sec.items
                delegate: AppCheck {
                    id: row
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    text: modelData.name
                    checked: p.listOf(sec.category).indexOf(modelData.id) >= 0
                    onToggled: p.toggle(sec.category, modelData.id, checked)
                    HoverHandler { id: hov }
                    Tip {
                        visible: hov.hovered && (row.modelData.description || row.modelData.detail || "") !== ""
                        text: (row.modelData.description || row.modelData.detail || "") + (row.modelData.source ? "  ·  " + row.modelData.source : "")
                    }
                }
            }
        }
    }

    Section {
        category: "mcp"
        title: "MCP servers"
        noun: "MCP servers"
        items: p.mcpList
        supported: p.mcpSupported
        unsupportedNote: "Only Claude Code agents can be given a chosen set of MCP servers."
    }
    Section {
        category: "skills"
        title: "Skills"
        noun: "skills"
        items: p.skillList
        supported: p.skillsSupported
        unsupportedNote: "Cursor agents can't be given skills."
    }
}
