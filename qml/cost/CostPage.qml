pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Cost dashboard: what the agents spent, from the server's usage ledger (it outlives the agents and the app).
// One server call per range / scope change; everything else is drawn from the returned maps.
// Only Claude reports USD: other engines count as "tokens only" and no price is ever guessed.
//   CostPage { onOpenAgentRequested: (id) => Store.openAgentId(id) }
Rectangle {
    id: page
    color: Theme.paneBg

    property string range: "7d"           // today | 7d | 30d | all
    property string scope: "all"          // "project" | "all"
    property var summary: ({})
    property int hovered: -1              // day under the pointer
    signal openAgentRequested(string agentId)

    readonly property var totals: summary.totals || ({})
    readonly property var days: summary.days || []
    readonly property bool empty: (totals.agentsCount || 0) === 0
    readonly property real knownShare: totals.costKnownShare === undefined ? 1 : totals.costKnownShare
    readonly property bool canScopeProject: Store.currentProject !== ""
    readonly property real maxCost: days.reduce((m, d) => Math.max(m, d.costUsd), 0)
    readonly property real maxTokens: days.reduce((m, d) => Math.max(m, d.tokensOnly ? d.inTokens + d.outTokens : 0), 0)

    function reload() {
        summary = App.usageSummary(range, scope === "project" ? Store.currentProject : "")
    }
    function dayLabel(d) {
        const p = d.day.split("-")
        return Qt.formatDate(new Date(Number(p[0]), Number(p[1]) - 1, Number(p[2])), "ddd d MMM")
    }
    function shortDay(d) {
        const p = d.day.split("-")
        return Qt.formatDate(new Date(Number(p[0]), Number(p[1]) - 1, Number(p[2])), "d MMM")
    }

    onRangeChanged: reload()
    onScopeChanged: reload()
    Component.onCompleted: {
        if (!canScopeProject) scope = "all"
        reload()
    }
    Connections {
        target: Store
        function onViewChanged() { if (Store.view === "cost") page.reload() }
        function onCurrentProjectChanged() { if (page.scope === "project") page.reload() }
    }
    // spend arrives while the page is open
    Connections {
        target: App
        function onDailySpendChanged() { if (Store.view === "cost") refresh.restart() }
    }
    Timer { id: refresh; interval: 400; onTriggered: page.reload() }

    Flickable {
        id: flick
        anchors.fill: parent
        contentHeight: col.implicitHeight + 56
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: col
            x: 32
            y: 28
            width: flick.width - 64
            spacing: 20

            // ---- header ------------------------------------------------------------
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Text {
                    text: "Cost"
                    color: Theme.text
                    font.pixelSize: 22
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.4
                }
                Item { Layout.fillWidth: true }
                Segmented {
                    stretch: false
                    value: page.range
                    options: [{ value: "today", label: "Today" }, { value: "7d", label: "7 days" },
                              { value: "30d", label: "30 days" }, { value: "all", label: "All time" }]
                    onActivated: v => page.range = v
                }
                Segmented {
                    stretch: false
                    value: page.scope
                    options: [{ value: "project", label: "This project", enabled: page.canScopeProject },
                              { value: "all", label: "All projects" }]
                    onActivated: v => page.scope = v
                }
            }

            // "tokens only" note
            Rectangle {
                visible: !page.empty && page.knownShare < 1
                Layout.fillWidth: true
                implicitHeight: note.implicitHeight + 20
                radius: Theme.r4
                color: Theme.alpha(Theme.info, 0.06)
                border.color: Theme.alpha(Theme.info, 0.28)
                RowLayout {
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 8
                    Icon { name: "info"; size: 14; color: Theme.info }
                    Text {
                        id: note
                        Layout.fillWidth: true
                        text: page.knownShare <= 0
                              ? "None of this spend has a price: the engines used report tokens only. No dollar amounts are estimated."
                              : Math.round((1 - page.knownShare) * 100) + "% of the tokens below come from engines that don't report a price (Command Code, "
                                + "Cursor Agent, Codex). They are shown as tokens only, and the dollar totals leave them out."
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
            }

            EmptyState {
                visible: page.empty
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 40
                iconName: "coins"
                title: "No spend recorded yet"
                body: page.range === "all" ? "Every agent turn is added to the ledger as it finishes, and it is kept after agents are removed."
                                           : "Nothing was spent in this range" + (page.scope === "project" ? " in this project." : ".")
            }

            // ---- tiles ----------------------------------------------------------------
            GridLayout {
                visible: !page.empty
                Layout.fillWidth: true
                columns: col.width > 760 ? 5 : 2
                columnSpacing: 12
                rowSpacing: 12
                StatTile {
                    Layout.fillWidth: true
                    iconName: "coins"
                    tint: Theme.success
                    label: "Spend"
                    value: Fmt.cost(page.totals.costUsd)
                    detail: page.knownShare < 1 ? "USD only" : ""
                }
                StatTile {
                    Layout.fillWidth: true
                    iconName: "arrow-down"
                    label: "Tokens in"
                    value: Fmt.tokens(page.totals.inTokens)
                    detail: (page.totals.cachedTokens || 0) > 0 ? Fmt.tokens(page.totals.cachedTokens) + " cached" : ""
                }
                StatTile {
                    Layout.fillWidth: true
                    iconName: "arrow-up"
                    label: "Tokens out"
                    value: Fmt.tokens(page.totals.outTokens)
                }
                StatTile {
                    Layout.fillWidth: true
                    iconName: "activity"
                    tint: Theme.busy
                    label: "Turns"
                    value: String(page.totals.turns || 0)
                }
                StatTile {
                    Layout.fillWidth: true
                    iconName: "bot"
                    label: "Agents"
                    value: String(page.totals.agentsCount || 0)
                }
            }

            // ---- per-day chart ----------------------------------------------------------
            ColumnLayout {
                visible: !page.empty
                Layout.fillWidth: true
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "PER DAY"
                        color: Theme.textMuted
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        font.letterSpacing: 0.9
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        readonly property var d: page.hovered >= 0 ? page.days[page.hovered] : null
                        text: d ? page.dayLabel(d) + " · " + (d.tokensOnly ? "tokens only" : Fmt.cost(d.costUsd)) + " · "
                                  + Fmt.tokens(d.inTokens + d.outTokens) + " tokens · " + Fmt.plural(d.turns, "turn")
                                : ""
                        color: Theme.textSecondary
                        font.pixelSize: 11
                        font.family: Theme.fontMono
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 170
                    radius: Theme.r4
                    color: Theme.surface
                    border.color: Theme.border

                    Row {
                        id: bars
                        anchors.fill: parent
                        anchors.margins: 12
                        anchors.bottomMargin: 26
                        spacing: page.days.length > 45 ? 1 : 3
                        Repeater {
                            model: page.days
                            delegate: Item {
                                id: bar
                                required property var modelData
                                required property int index
                                readonly property bool tokensOnly: modelData.tokensOnly === true
                                width: Math.max(1, (bars.width - bars.spacing * (page.days.length - 1)) / page.days.length)
                                height: bars.height
                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    width: parent.width
                                    // USD days scale with spend; tokens-only days stay short, hatched look = faint outline
                                    height: bar.tokensOnly ? Math.max(3, parent.height * 0.3 * (page.maxTokens > 0 ? (bar.modelData.inTokens + bar.modelData.outTokens) / page.maxTokens : 0))
                                                           : (page.maxCost > 0 && bar.modelData.costUsd > 0 ? Math.max(3, parent.height * bar.modelData.costUsd / page.maxCost) : 0)
                                    radius: Theme.rad(2)
                                    color: bar.tokensOnly ? "transparent" : page.hovered === bar.index ? Theme.accentHover : Theme.accent
                                    border.width: bar.tokensOnly ? 1 : 0
                                    border.color: Theme.textFaint
                                }
                                // the empty slot also reacts, so the whole column is the hover target
                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onEntered: page.hovered = bar.index
                                    onExited: if (page.hovered === bar.index) page.hovered = -1
                                }
                            }
                        }
                    }
                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 6
                        text: page.days.length > 0 ? page.shortDay(page.days[0]) : ""
                        color: Theme.textFaint
                        font.pixelSize: 10
                    }
                    Text {
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 6
                        text: page.days.length > 1 ? page.shortDay(page.days[page.days.length - 1]) : ""
                        color: Theme.textFaint
                        font.pixelSize: 10
                    }
                    Text {
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.top: parent.top
                        anchors.topMargin: 6
                        text: page.maxCost > 0 ? "max " + Fmt.cost(page.maxCost) : ""
                        color: Theme.textFaint
                        font.pixelSize: 10
                    }
                }
                RowLayout {
                    spacing: 14
                    Row {
                        spacing: 6
                        Rectangle { width: 10; height: 10; radius: Theme.rad(2); color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: "USD spend"; color: Theme.textFaint; font.pixelSize: 11 }
                    }
                    Row {
                        spacing: 6
                        Rectangle { width: 10; height: 10; radius: Theme.rad(2); color: "transparent"; border.color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: "tokens only (no price reported)"; color: Theme.textFaint; font.pixelSize: 11 }
                    }
                }
            }

            // ---- breakdowns --------------------------------------------------------------
            GridLayout {
                visible: !page.empty
                Layout.fillWidth: true
                columns: col.width > 900 ? 2 : 1
                columnSpacing: 32
                rowSpacing: 20
                BreakdownTable {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    title: "BY PROJECT"
                    kind: "project"
                    rows: page.summary.projects || []
                }
                BreakdownTable {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    title: "BY ENGINE"
                    kind: "engine"
                    rows: page.summary.engines || []
                }
                BreakdownTable {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    title: "BY MODEL"
                    kind: "model"
                    rows: page.summary.models || []
                }

                // ---- top agents ----------------------------------------------------------
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: 6
                    Text {
                        text: "TOP AGENTS"
                        color: Theme.textMuted
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        font.letterSpacing: 0.9
                    }
                    Repeater {
                        model: page.summary.agents || []
                        delegate: Rectangle {
                            id: ag
                            required property var modelData
                            // an agent that was removed can't be opened; its spend stays
                            readonly property bool exists: (App.agents.count, App.agentById(modelData.agentId)) !== null
                            Layout.fillWidth: true
                            implicitHeight: 32
                            radius: Theme.r2
                            color: ma.containsMouse && ag.exists ? Theme.surfaceRaised : "transparent"
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                spacing: 8
                                EngineMark { engine: ag.modelData.engine; role: ag.modelData.role; size: 20 }
                                Text {
                                    Layout.fillWidth: true
                                    text: ag.modelData.name + (ag.exists ? "" : " · removed")
                                    color: ag.exists ? Theme.text : Theme.textFaint
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                                Text {
                                    text: Store.projectName(ag.modelData.project)
                                    color: Theme.textFaint
                                    font.pixelSize: 11
                                }
                                Text {
                                    Layout.preferredWidth: 130
                                    horizontalAlignment: Text.AlignRight
                                    text: ag.modelData.tokensOnly ? "tokens only · " + Fmt.tokens(ag.modelData.inTokens + ag.modelData.outTokens)
                                                                  : Fmt.cost(ag.modelData.costUsd) + " · " + Fmt.tokens(ag.modelData.inTokens + ag.modelData.outTokens)
                                    color: ag.modelData.tokensOnly ? Theme.textFaint : Theme.textSecondary
                                    font.pixelSize: 11
                                    font.family: Theme.fontMono
                                }
                            }
                            MouseArea {
                                id: ma
                                anchors.fill: parent
                                hoverEnabled: true
                                enabled: ag.exists
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.openAgentRequested(ag.modelData.agentId)
                            }
                        }
                    }
                }
            }
        }
    }
}
