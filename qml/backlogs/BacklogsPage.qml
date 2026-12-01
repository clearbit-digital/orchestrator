pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Backlogs: list grouped by project (progress, running state) | the selected BacklogView.
//   BacklogsPage {
//       onOpenAgentRequested: (id) => Store.openAgentId(id)
//       onOpenExpertRequested: (id) => { Store.view = "experts"; expertsPage.select(id) }
//       onCreateExpertRequested: { Store.view = "experts"; expertsPage.newExpert() }
//   }
Rectangle {
    id: page
    color: Theme.paneBg

    signal agentStarted(var agent)            // AI planner started (App.currentAgent already)
    signal openAgentRequested(string agentId)
    signal openExpertRequested(string expertId)   // "" = the experts library
    signal createExpertRequested()
    signal closeRequested()
    property bool showClose: false

    property string selectedId: ""
    property var all: App.backlogs.backlogs       // summaries (overridable for previews)
    readonly property alias view: backlogView
    readonly property string query: searchField.text.trim().toLowerCase()
    readonly property var groups: {
        const out = []
        const byPath = {}
        const list = query === "" ? all : all.filter(b =>
            (b.name + " " + (b.description || "") + " " + (b.expertName || "")).toLowerCase().indexOf(query) >= 0)
        for (const b of list) {
            const p = b.projectPath || ""
            if (byPath[p] === undefined) {
                byPath[p] = out.length
                out.push({ path: p, name: Ui.fileName(p) || App.shortenPath(p) || "No project", backlogs: [] })
            }
            out[byPath[p]].backlogs.push(b)
        }
        return out
    }
    readonly property var rows: {
        const r = []
        for (const g of groups) {
            r.push({ type: "project", path: g.path, name: g.name, count: g.backlogs.length,
                     running: g.backlogs.filter(b => b.running).length })
            for (const b of g.backlogs) r.push({ type: "backlog", b: b })
        }
        return r
    }
    readonly property bool hasSelection: {
        for (const b of all) if (b.id === selectedId) return true
        return false
    }

    function select(id) { selectedId = id }
    function newBacklog(projectPath) { backlogDialog.openNew(projectPath || "") }
    function editBacklog(id) { backlogDialog.openEdit(id || selectedId) }

    // keep a valid selection
    onAllChanged: {
        for (const b of all) if (b.id === selectedId) return
        selectedId = all.length > 0 ? all[0].id : ""
    }
    Component.onCompleted: if (!hasSelection && all.length > 0) selectedId = all[0].id

    BacklogDialog {
        id: backlogDialog
        onCreated: (id) => page.selectedId = id
        onDeleted: (id) => { if (page.selectedId === id) page.selectedId = "" }
        onCreateExpertRequested: page.createExpertRequested()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- page header --------------------------------------------------------------------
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
                color: Theme.alpha(Theme.accent, 0.14)
                border.color: Theme.alpha(Theme.accent, 0.3)
                Icon { anchors.centerIn: parent; name: "list-todo"; size: 17; color: Theme.accentHover }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Backlogs"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: "Queues of work per project, worked through by an expert — one agent per item or one long-lived agent"
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Btn {
                iconName: "graduation-cap"
                text: "Experts"
                tipText: "Manage the experts that work on backlogs"
                onClicked: page.openExpertRequested("")
            }
            Btn {
                variant: "primary"
                iconName: "plus"
                text: "New backlog"
                onClicked: page.newBacklog("")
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

            // ---- list ---------------------------------------------------------------------------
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
                        Layout.bottomMargin: 4
                        iconName: "search"
                        placeholderText: "Search backlogs"
                        Keys.onEscapePressed: text = ""
                    }
                    ListView {
                        id: list
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: AppScrollBar {}
                        bottomMargin: 12
                        model: page.rows
                        delegate: Loader {
                            id: ld
                            required property var modelData
                            required property int index
                            width: list.width
                            sourceComponent: modelData.type === "project" ? projC : blC
                            Component {
                                id: projC
                                Item {
                                    height: ld.index === 0 ? 30 : 42
                                    RowLayout {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.bottomMargin: 4
                                        anchors.leftMargin: 18
                                        anchors.rightMargin: 10
                                        spacing: 6
                                        Icon { name: "folder"; size: 12; color: Theme.textFaint }
                                        Text {
                                            Layout.fillWidth: true
                                            text: ld.modelData.name.toUpperCase()
                                            color: Theme.textFaint
                                            font.pixelSize: 10
                                            font.weight: Font.DemiBold
                                            font.letterSpacing: 0.9
                                            elide: Text.ElideRight
                                        }
                                        StatusDot {
                                            visible: ld.modelData.running > 0
                                            status: "busy"
                                            size: 6
                                        }
                                        IconBtn {
                                            boxSize: 22
                                            iconSize: 13
                                            iconName: "plus"
                                            tip: "New backlog in " + ld.modelData.name
                                            onClicked: page.newBacklog(ld.modelData.path)
                                        }
                                    }
                                }
                            }
                            Component {
                                id: blC
                                MouseArea {
                                    id: br
                                    readonly property var b: ld.modelData.b
                                    readonly property bool active: page.selectedId === b.id
                                    readonly property int done: b.counts ? (b.counts.done || 0) : 0
                                    height: 66
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    onClicked: (m) => {
                                        page.select(br.b.id)
                                        if (m.button === Qt.RightButton) rowMenu.popup()
                                    }
                                    onDoubleClicked: page.editBacklog(br.b.id)

                                    AppMenu {
                                        id: rowMenu
                                        AppMenuItem {
                                            text: br.b.running ? "Pause" : "Start"
                                            iconName: br.b.running ? "pause" : "play"
                                            enabled: br.b.running || (br.b.counts && br.b.counts.todo > 0)
                                            onTriggered: br.b.running ? App.backlogs.pause(br.b.id) : App.backlogs.start(br.b.id)
                                        }
                                        AppMenuItem { text: "Edit…"; iconName: "pencil"; onTriggered: page.editBacklog(br.b.id) }
                                        AppMenuItem {
                                            text: "Open expert"
                                            iconName: "graduation-cap"
                                            enabled: br.b.expertId !== ""
                                            onTriggered: page.openExpertRequested(br.b.expertId)
                                        }
                                    }

                                    Rectangle {
                                        x: 8
                                        y: 2
                                        width: parent.width - 16
                                        height: parent.height - 4
                                        radius: Theme.r3
                                        color: br.active ? Theme.selected : br.containsMouse ? Theme.hover : "transparent"
                                        border.color: br.active ? Theme.borderStrong : "transparent"
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    }
                                    RowLayout {
                                        x: 18
                                        width: parent.width - 34
                                        height: parent.height
                                        spacing: 10
                                        Rectangle {
                                            Layout.alignment: Qt.AlignTop
                                            Layout.topMargin: 12
                                            Layout.preferredWidth: 28
                                            Layout.preferredHeight: 28
                                            radius: Theme.rad(8)
                                            readonly property color tint: br.b.running ? Theme.busy
                                                                        : br.b.total > 0 && br.done === br.b.total ? Theme.success : Theme.accent
                                            color: Theme.alpha(tint, br.active ? 0.2 : 0.12)
                                            border.color: Theme.alpha(tint, 0.28)
                                            Spinner {
                                                visible: br.b.running
                                                anchors.centerIn: parent
                                                size: 14
                                                color: Theme.busy
                                            }
                                            Icon {
                                                visible: !br.b.running
                                                anchors.centerIn: parent
                                                name: br.b.total > 0 && br.done === br.b.total ? "check" : "list-todo"
                                                size: 14
                                                color: parent.tint
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 5
                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 6
                                                Text {
                                                    Layout.fillWidth: true
                                                    text: br.b.name
                                                    color: br.active ? Theme.text : Theme.textSecondary
                                                    font.pixelSize: 13
                                                    font.weight: br.active ? Font.DemiBold : Font.Medium
                                                    elide: Text.ElideRight
                                                }
                                                Badge {
                                                    visible: br.b.counts && br.b.counts.proposed > 0
                                                    text: br.b.counts ? br.b.counts.proposed : 0
                                                    iconName: "lightbulb"
                                                    tint: Theme.orch
                                                    Tip { visible: parent.visible && propHov.hovered; text: "Proposed by agents — waiting for your approval" }
                                                    HoverHandler { id: propHov }
                                                }
                                                Text {
                                                    text: br.done + "/" + br.b.total
                                                    color: Theme.textFaint
                                                    font.pixelSize: 11
                                                    font.family: Theme.fontMono
                                                }
                                            }
                                            BacklogProgress {
                                                Layout.fillWidth: true
                                                barHeight: 4
                                                counts: br.b.counts || ({})
                                                total: br.b.total || 0
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: (br.b.expertName || "No expert") + " · "
                                                      + (br.b.mode === "single" ? "one agent" : (br.b.concurrency > 1 ? br.b.concurrency + " parallel" : "fresh per item"))
                                                      + (br.b.counts && br.b.counts.failed > 0 ? " · " + br.b.counts.failed + " failed" : "")
                                                color: br.b.counts && br.b.counts.failed > 0 ? Theme.alpha(Theme.danger, 0.85) : Theme.textFaint
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Column {
                            visible: list.count === 0
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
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
                                        text: page.query === "" ? "No backlogs yet" : "No matches"
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                    }
                                    Text {
                                        visible: page.query === ""
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        text: "Create one to queue up work"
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

            // ---- detail -------------------------------------------------------------------------
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                BacklogView {
                    id: backlogView
                    anchors.fill: parent
                    visible: page.hasSelection
                    backlogId: page.hasSelection ? page.selectedId : ""
                    onAgentStarted: (a) => page.agentStarted(a)
                    onOpenAgentRequested: (id) => page.openAgentRequested(id)
                    onOpenExpertRequested: (id) => page.openExpertRequested(id)
                    onEditRequested: page.editBacklog(page.selectedId)
                }
                BacklogsIntro {
                    anchors.fill: parent
                    visible: !page.hasSelection
                    hasExperts: App.workspace.experts.length > 0
                    onNewRequested: page.newBacklog("")
                    onExpertsRequested: App.workspace.experts.length > 0 ? page.openExpertRequested("") : page.createExpertRequested()
                }
            }
        }
    }
}
