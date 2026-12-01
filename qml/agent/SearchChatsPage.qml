pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Search all chats: the query runs on the server over every agent's transcript (one call); hits come back grouped
// by agent with a snippet and the turn they are in. Clicking one opens that agent at that row.
//   SearchChatsPage {}
Rectangle {
    id: page
    color: Theme.paneBg

    property string scope: "project"      // "project" | "all"
    property var result: ({})
    property bool searched: false
    readonly property var groups: result.groups || []
    readonly property int count: result.count || 0
    readonly property bool capped: result.capped === true
    readonly property bool canScopeProject: Store.currentProject !== ""

    // the flat list the view shows: an agent header row, then its hits
    readonly property var rows: {
        const out = []
        for (const g of groups) {
            out.push({ header: true, group: g })
            for (const h of g.hits) out.push({ header: false, group: g, hit: h })
        }
        return out
    }

    function focusQuery() { Qt.callLater(() => field.forceActiveFocus()) }
    function run() {
        debounce.stop()
        const q = field.text.trim()
        if (q === "") {
            result = ({})
            searched = false
            return
        }
        result = App.searchChats(q, scope === "project" ? Store.currentProject : "", 200)
        searched = true
    }
    // plain text to StyledText with the match in bold accent
    function esc(s) { return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;") }
    function marked(hit) {
        const s = hit.snippet, a = hit.matchStart, b = a + hit.matchLength
        return esc(s.slice(0, a)) + "<b><font color=\"" + Theme.accent + "\">" + esc(s.slice(a, b)) + "</font></b>" + esc(s.slice(b))
    }

    onScopeChanged: if (searched) run()
    Connections {
        target: Store
        function onViewChanged() { if (Store.view === "searchchats") page.focusQuery() }
        function onCurrentProjectChanged() { if (page.scope === "project" && page.searched) page.run() }
    }
    Component.onCompleted: focusQuery()

    Timer { id: debounce; interval: 200; onTriggered: page.run() }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 24
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: "Search all chats"
                color: Theme.text
                font.pixelSize: 18
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            Segmented {
                stretch: false
                value: page.scope
                options: [{ value: "project", label: "This project", enabled: page.canScopeProject },
                          { value: "all", label: "All projects" }]
                onActivated: v => page.scope = v
            }
        }

        Field {
            id: field
            Layout.fillWidth: true
            iconName: "search"
            placeholderText: "Search every conversation"
            onTextEdited: debounce.restart()
            onAccepted: page.run()
            Keys.onEscapePressed: text = ""
        }

        Text {
            Layout.fillWidth: true
            visible: page.searched
            color: Theme.textMuted
            font.pixelSize: 12
            font.family: Theme.fontMono
            text: page.count === 0 ? "No results"
                : Fmt.plural(page.count, "match", "matches") + " in " + Fmt.plural(page.groups.length, "conversation")
                  + (page.capped ? " — more matches than shown, narrow the query" : "")
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: page.rows
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}

            delegate: Item {
                id: d
                required property var modelData
                readonly property bool isHeader: modelData.header
                width: ListView.view.width
                height: isHeader ? 40 : 44

                // agent header
                Row {
                    visible: d.isHeader
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 4
                    spacing: 8
                    EngineMark {
                        engine: d.modelData.group.engine
                        role: d.modelData.group.role
                        size: 22
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: d.modelData.group.name
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: Store.projectName(d.modelData.group.project) + " · " + d.modelData.group.engineLabel
                              + " · " + d.modelData.group.hits.length
                        color: Theme.textMuted
                        font.pixelSize: 11
                    }
                }

                // a hit
                Rectangle {
                    visible: !d.isHeader
                    anchors.fill: parent
                    anchors.leftMargin: 30
                    anchors.topMargin: 1
                    anchors.bottomMargin: 1
                    radius: Theme.r2
                    color: ma.containsMouse ? Theme.surfaceRaised : "transparent"
                    Text {
                        id: turn
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        width: 62
                        text: d.isHeader ? "" : (d.modelData.hit.turn > 0 ? "turn " + d.modelData.hit.turn : "start")
                        color: Theme.textFaint
                        font.pixelSize: 11
                        font.family: Theme.fontMono
                    }
                    Text {
                        anchors.left: turn.right
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        textFormat: Text.StyledText
                        text: d.isHeader ? "" : page.marked(d.modelData.hit)
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                    MouseArea {
                        id: ma
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Store.openAgentAt(d.modelData.group.agentId, d.modelData.hit.row)
                    }
                }
            }
        }

        EmptyState {
            Layout.alignment: Qt.AlignHCenter
            visible: !page.searched
            iconName: "search"
            title: "Find it in any conversation"
            body: "Searches what you and the agents said and what the tools printed, in every agent."
        }
    }
}
