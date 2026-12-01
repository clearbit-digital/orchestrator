pragma ComponentBehavior: Bound
import QtQuick
import Orchestrator

// Right-click menu for a project (sidebar group header, project overview "⋯").
//   ProjectContextMenu { projectPath: "/home/me/acme"; project: map } … menu.popup()
// Shell-handled actions are signals; the rest calls the backend directly.
AppMenu {
    id: m
    // {path, name, isGit, branch, agentCount, busyCount, waitingCount, hasContext, pinned} — optional;
    // looked up in App.workspace.projects when not given.
    property var project: null
    property string projectPath: project && project.path ? project.path : ""
    property bool showOverviewItem: true
    // open the improvement-search agent right away (Store.openAgent)
    property bool openStartedAgents: true

    signal newAgentRequested(string path)
    signal editContextRequested(string path)
    signal workflowBuilderRequested(string path)
    signal overviewRequested(string path)
    signal agentStarted(var agent)

    readonly property var info: {
        if (project && project.path === projectPath) return project
        const list = App.workspace.projects
        for (let i = 0; i < list.length; ++i)
            if (list[i].path === projectPath) return list[i]
        return null
    }
    readonly property string projectName: info && info.name ? info.name : (Ui.fileName(projectPath) || projectPath)
    readonly property bool pinned: info ? info.pinned === true : false
    readonly property bool hasContext: info ? info.hasContext === true : false
    property int rev: 0

    implicitWidth: 268
    onAboutToShow: rev++

    // `rev` only makes bindings re-evaluate (favourites aren't notifiable)
    function favsOf(engine, rev) { return App.favouriteModels(engine) }
    function startSearch(engine, model) {
        const a = App.startImprovementSearch(m.projectPath, engine, model)
        if (!a) {
            Store.toast("Couldn't start improvement search", Theme.engineName(engine) + " is not available", "", "error")
            return
        }
        Store.toast("Improvement search started",
                    m.projectName + " · " + Theme.engineName(engine) + " · " + (model || "default model"), a.id, "success")
        if (m.openStartedAgents) Store.openAgent(a)
        m.agentStarted(a)
    }

    // Submenus carry their own icon / hint / availability for the item that opens them.
    component SubMenu: AppMenu {
        property string iconName: ""
        property string hint: ""
        property bool available: true
        delegate: Entry {}
    }
    component Entry: AppMenuItem {
        readonly property SubMenu sub: subMenu as SubMenu
        iconName: sub ? sub.iconName : ""
        hint: sub ? sub.hint : ""
        enabled: sub ? sub.available : true
    }
    delegate: Entry {}

    // An engine's "Improvement search" submenu: default model, favourites, edit favourites.
    component EngineMenu: SubMenu {
        id: em
        property string engine: "claude"
        property var host: null            // the ProjectContextMenu (inline components can't see its id)
        readonly property var favs: host ? host.favsOf(engine, host.rev + Store.favRev) : []
        title: Theme.engineName(engine)
        iconName: Icons.engineGlyph(engine, "")
        available: App.engineAvailable(engine)
        hint: available ? "" : "Not installed"
        implicitWidth: 250

        AppMenuItem {
            text: "Default model"
            hint: "Whatever " + Theme.engineShort(em.engine) + " picks"
            onTriggered: em.host.startSearch(em.engine, "")
        }
        AppMenuSeparator { id: favTop }
        Instantiator {
            model: em.favs
            delegate: AppMenuItem {
                required property string modelData
                text: modelData
                iconName: "sparkles"
                onTriggered: em.host.startSearch(em.engine, modelData)
            }
            onObjectAdded: (i, o) => em.insertItem(2 + i, o)
            onObjectRemoved: (i, o) => em.removeItem(o)
        }
        AppMenuItem {
            visible: em.favs.length === 0
            height: visible ? implicitHeight : 0
            enabled: false
            text: "No favourite models yet"
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "Edit favourites…"
            iconName: "pencil"
            onTriggered: Store.openSettings("models")
        }
    }

    // ---- header: which project this is about ---------------------------------
    Item {
        implicitHeight: 44
        Column {
            x: 14
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - 28
            spacing: 2
            Text {
                width: parent.width
                text: m.projectName
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                width: parent.width
                text: App.shortenPath(m.projectPath)
                color: Theme.textFaint
                font.pixelSize: 11
                font.family: Theme.fontMono
                elide: Text.ElideMiddle
            }
        }
    }
    AppMenuSeparator {}

    AppMenuItem {
        text: "New agent here…"
        iconName: "plus"
        onTriggered: m.newAgentRequested(m.projectPath)
    }
    AppMenuItem {
        visible: m.showOverviewItem
        height: visible ? implicitHeight : 0
        text: "Open project overview"
        iconName: "layout-grid"
        onTriggered: m.overviewRequested(m.projectPath)
    }
    AppMenuItem {
        text: "Code map"
        iconName: "code-graph"
        hint: "The code index: files, references, summaries"
        onTriggered: Store.openCodeMap(m.projectPath)
    }
    SubMenu {
        title: "Improvement search"
        iconName: "scan-search"
        available: App.claudeAvailable || App.cmdAvailable || App.cursorAvailable || App.codexAvailable || App.opencodeAvailable
        implicitWidth: 230
        EngineMenu { engine: "claude"; host: m }
        EngineMenu { engine: "cmd"; host: m }
        EngineMenu { engine: "cursor"; host: m }
        EngineMenu { engine: "codex"; host: m }
        EngineMenu { engine: "opencode"; host: m }
        EngineMenu { engine: "ollama"; host: m }
    }
    AppMenuSeparator {}
    AppMenuItem {
        text: "Project context…"
        iconName: "book-open"
        hint: m.hasContext ? "Shared notes are set" : "Notes injected into every agent here"
        onTriggered: m.editContextRequested(m.projectPath)
    }
    AppMenuItem {
        text: "Build a workflow for this project…"
        iconName: "workflow"
        onTriggered: m.workflowBuilderRequested(m.projectPath)
    }
    AppMenuSeparator {}
    AppMenuItem {
        text: m.pinned ? "Unpin project" : "Pin project"
        iconName: m.pinned ? "pin-off" : "pin"
        onTriggered: m.pinned ? App.workspace.unpinProject(m.projectPath) : App.workspace.pinProject(m.projectPath)
    }
    AppMenuItem {
        text: "Open shell here"
        iconName: "square-terminal"
        onTriggered: Store.openTerminal({ title: m.projectName, cwd: m.projectPath, kind: "shell" })
    }
    AppMenuItem {
        text: "Copy path"
        iconName: "copy"
        onTriggered: {
            App.copyToClipboard(m.projectPath)
            Store.toast("Path copied", App.shortenPath(m.projectPath), "", "success")
        }
    }
}
