import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Agent title bar: identity, meta chips (cwd / model / permission mode), usage, actions.
Rectangle {
    id: h
    property var agent: null
    readonly property bool editing: agent !== null && Store.renamingId === agent.id && Store.renameIn === "header"
    readonly property var parentAgent: agent && agent.parentId ? (App.agents.count, App.agentById(agent.parentId)) : null

    color: Theme.paneBg
    implicitHeight: 68

    function openBtw() { if (h.agent) btwPop.openBelow(btwBtn) }

    BtwPopover { id: btwPop; agent: h.agent }

    function commitRename() {
        if (agent && nameField.text.trim() !== "") agent.name = nameField.text.trim()
        Store.renamingId = ""
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Theme.border
    }

    AgentContextMenu { id: moreMenu; agent: h.agent }

    ModelSwitchPopup { id: modelMenu; agent: h.agent }

    AppMenu {
        id: effortMenu
        implicitWidth: 220
        readonly property var levels: h.agent ? h.agent.effortLevels : []
        readonly property string defLevel: h.agent ? App.defaultEffort(h.agent.engine, h.agent.model) : ""
        // The project's saved effort for new agents, when it applies to this agent's engine and model.
        readonly property var pd: h.agent ? Store.projectDefaultsFor(h.agent.cwd) : ({})
        readonly property bool hasProject: h.agent !== null && App.workspace.projectFor(h.agent.cwd) !== ""
        readonly property string pdLevel: h.agent && pd.engine === h.agent.engine && levels.indexOf(pd.effort || "") >= 0 ? pd.effort : ""
        readonly property string current: h.agent ? (h.agent.effort !== "" ? h.agent.effort : defLevel) : ""
        Instantiator {
            active: effortMenu.showing
            model: effortMenu.levels
            delegate: AppMenuItem {
                required property string modelData
                text: Theme.effortLabel(modelData)
                      + (modelData === effortMenu.pdLevel ? "  ·  new-agent default"
                         : effortMenu.pdLevel === "" && modelData === effortMenu.defLevel ? "  ·  default" : "")
                checkable: true
                checked: h.agent && (h.agent.effort === modelData || (h.agent.effort === "" && modelData === effortMenu.defLevel))
                onTriggered: h.agent.setEffort(modelData)
            }
            onObjectAdded: (i, o) => effortMenu.insertItem(i, o)
            onObjectRemoved: (i, o) => effortMenu.removeItem(o)
        }
        AppMenuSeparator {}
        AppMenuItem {
            iconName: "pin"
            text: effortMenu.current === "" ? "" : "Make " + Theme.effortLabel(effortMenu.current) + " the default"
            hint: !effortMenu.hasProject ? "No project for this directory"
                  : "New agents in " + Store.projectNameFor(h.agent.cwd) + " use "
                    + (effortMenu.pdLevel !== "" ? Theme.effortLabel(effortMenu.pdLevel) : "the model's default (" + Theme.effortLabel(effortMenu.defLevel).toLowerCase() + ")")
            enabled: effortMenu.hasProject && effortMenu.current !== "" && effortMenu.current !== effortMenu.pdLevel
            onTriggered: Store.makeProjectDefault(h.agent.cwd, h.agent.engine, { effort: effortMenu.current })
        }
        AppMenuSeparator { visible: h.agent && h.agent.engine === "claude" }
        AppMenuItem {
            visible: h.agent && h.agent.engine === "claude"
            height: visible ? implicitHeight : 0
            enabled: false
            text: "Restarts the process on the same session"
        }
    }

    ClaudeAccountMenu {
        id: accountMenu
        current: h.agent ? h.agent.claudeAccountPin : ""
        autoHint: "The account in use (a worker: the one with usage to spare); moves on when it is limited"
        onPicked: (id) => h.agent.setClaudeAccountPin(id)
    }

    readonly property string goalId: agent ? (App.goals.goals.length, App.goals.goalForAgent(agent.id)) : ""
    readonly property var goal: goalId !== "" ? (App.goals.goals, App.goals.goal(goalId)) : null

    AppMenu {
        id: ctxMenu
        implicitWidth: 260
        AppMenuItem {
            enabled: false
            text: h.agent ? Fmt.tokens(h.agent.contextTokens) + " of " + Fmt.tokens(h.agent.contextWindow) + " tokens used" : ""
            hint: h.agent && h.agent.contextWindow > 0 ? Math.round(100 * h.agent.contextTokens / h.agent.contextWindow) + "% of the context window" : ""
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "Compact context"
            iconName: "layers"
            hint: "Summarise the conversation to free up space"
            onTriggered: h.agent.compact()
        }
    }

    AppMenu {
        id: modeMenu
        implicitWidth: 280
        Instantiator {
            active: modeMenu.showing
            model: h.agent ? App.permissionModesFor(h.agent.engine) : []
            delegate: AppMenuItem {
                required property string modelData
                // Claude's auto mode needs a supporting model (not Haiku / pre-4.6).
                readonly property bool unsupported: modelData === "auto" && h.agent && !App.supportsAutoMode(h.agent.engine, h.agent.model)
                text: Theme.permissionModeLabel(modelData) + "  ·  " + modelData
                hint: unsupported ? "Not available for " + (h.agent.model || "this model") + " — needs Sonnet, Opus or Fable" : Theme.permissionModeHint(modelData)
                enabled: !unsupported
                checkable: true
                checked: h.agent && h.agent.permissionMode === modelData
                onTriggered: h.agent.permissionMode = modelData
            }
            onObjectAdded: (i, o) => modeMenu.insertItem(i, o)
            onObjectRemoved: (i, o) => modeMenu.removeItem(o)
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 20
        anchors.rightMargin: 12
        anchors.bottomMargin: 1
        spacing: 12
        visible: h.agent !== null

        EngineMark {
            Layout.alignment: Qt.AlignVCenter
            engine: h.agent ? h.agent.engine : "claude"
            role: h.agent ? h.agent.role : "standalone"
            size: 34
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 160
            Layout.alignment: Qt.AlignVCenter
            spacing: 2
            clip: true          // chips give way to the usage + actions on narrow widths

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item {
                    Layout.preferredHeight: 24
                    Layout.preferredWidth: h.editing ? 220 : nameText.implicitWidth + (nameHover.hovered ? 22 : 0)
                    Layout.maximumWidth: 320
                    Text {
                        id: nameText
                        visible: !h.editing
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, 300)
                        text: h.agent ? h.agent.name : ""
                        color: Theme.text
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                        font.letterSpacing: -0.15
                        elide: Text.ElideRight
                        HoverHandler { id: nameHover }
                        TapHandler { onDoubleTapped: Store.startRename(h.agent.id, "header") }
                    }
                    Icon {
                        visible: !h.editing && nameHover.hovered
                        anchors.left: nameText.right
                        anchors.leftMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        name: "pencil"
                        size: 13
                        color: Theme.textFaint
                    }
                    Field {
                        id: nameField
                        visible: h.editing
                        anchors.fill: parent
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        onVisibleChanged: if (visible) { text = h.agent.name; forceActiveFocus(); selectAll() }
                        onAccepted: h.commitRename()
                        onActiveFocusChanged: if (!activeFocus && h.editing) h.commitRename()
                        Keys.onEscapePressed: Store.renamingId = ""
                    }
                }

                Badge {
                    visible: h.agent && h.agent.role !== "standalone"
                    text: h.agent ? Theme.roleLabel(h.agent.role) : ""
                    tint: h.agent ? Theme.roleColor(h.agent.role) : Theme.textMuted
                    iconName: h.agent ? Theme.roleIcon(h.agent.role) : "bot"
                }
                EngineBadge { engine: h.agent ? h.agent.engine : "claude" }
                Badge {
                    // the basebox box it runs in, sealed (Settings → Boxes)
                    visible: h.agent !== null && h.agent.box !== ""
                    text: h.agent ? h.agent.box : ""
                    iconName: "package"
                    mono: true
                }

                Rectangle {
                    implicitHeight: 20
                    implicitWidth: statusRow.implicitWidth + 16
                    radius: Theme.rad(10)
                    color: Theme.alpha(Theme.statusColor(h.agent ? h.agent.status : ""), 0.1)
                    Row {
                        id: statusRow
                        anchors.centerIn: parent
                        spacing: 6
                        StatusDot { status: h.agent ? h.agent.status : "stopped"; size: 7; anchors.verticalCenter: parent.verticalCenter }
                        Text {
                            text: h.agent ? Theme.statusLabel(h.agent.status) : ""
                            color: Theme.statusColor(h.agent ? h.agent.status : "")
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: h.agent && h.agent.title !== "" && h.agent.title !== h.agent.name
                    opacity: width < 48 ? 0 : 1   // don't show a lone "…"
                    text: h.agent ? h.agent.title : ""
                    color: Theme.textMuted
                    font.pixelSize: 13
                    elide: Text.ElideRight
                    leftPadding: 4
                }
                Item { Layout.fillWidth: true; visible: !h.agent || h.agent.title === "" || h.agent.title === h.agent.name }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: -7
                spacing: 0
                ChipButton {
                    Layout.maximumWidth: 260
                    iconName: "folder"
                    text: h.agent ? App.shortenPath(h.agent.cwd) : ""
                    mono: true
                    pixelSize: 12
                    tip: "Copy path"
                    onClicked: { App.copyToClipboard(h.agent.cwd); Store.toast("Path copied", App.shortenPath(h.agent.cwd), "", "success") }
                }
                ChipButton {
                    // Claude Code moved it off the model you picked (e.g. Opus 5.5's safeguards -> Opus 4.8): amber, with why.
                    readonly property bool fellBack: h.agent !== null && h.agent.modelFallbackFrom !== ""
                    iconName: fellBack ? "alert-triangle" : "cpu"
                    tint: fellBack ? Theme.warning : Theme.textMuted
                    textColor: fellBack ? Theme.warning : (hovered ? Theme.text : Theme.textSecondary)
                    text: h.agent ? Fmt.shortModel(fellBack ? h.agent.modelFallbackTo : h.agent.model) : ""
                    showChevron: true
                    tip: fellBack ? "Not on " + Fmt.shortModel(h.agent.modelFallbackFrom) + ": " + h.agent.modelFallbackReason
                                    + "\nClick to switch model" : "Switch model"
                    onClicked: modelMenu.openUnder(this)
                }
                ChipButton {
                    visible: h.agent !== null && h.agent.effortLevels.length > 0
                    iconName: "gauge"
                    text: h.agent ? Theme.effortShort(h.agent.effort !== "" ? h.agent.effort : App.defaultEffort(h.agent.engine, h.agent.model)) : ""
                    showChevron: true
                    tip: "Reasoning effort"
                    onClicked: effortMenu.popup(this, 0, height + 4)
                }
                ChipButton {
                    // Several Claude accounts: the one it runs on (pinned or automatic)
                    visible: h.agent !== null && h.agent.engine === "claude" && Store.multiClaude
                    iconName: h.agent && h.agent.claudeAccountPin !== "" ? "pin" : "user"
                    readonly property string shown: h.agent ? (h.agent.claudeAccountPin !== "" ? h.agent.claudeAccountPin : h.agent.claudeAccountId) : ""
                    readonly property var acct: (App.claudeAccounts.accounts, Store.claudeAccount(shown))
                    tint: acct && acct.limited ? Theme.warning : Theme.textMuted
                    text: acct ? acct.name : App.claudeAccounts.activeName
                    showChevron: true
                    tip: (h.agent && h.agent.claudeAccountPin !== "" ? "Claude account (kept on it)" : "Claude account (automatic)")
                         + (acct ? " · " + Store.claudeAccountUsageText(acct) : "")
                    onClicked: accountMenu.popup(this, 0, height + 4)
                }
                ChipButton {
                    iconName: "shield"
                    tint: Theme.permissionModeColor(h.agent ? h.agent.permissionMode : "")
                    text: h.agent ? Theme.permissionModeLabel(h.agent.permissionMode) : ""
                    showChevron: true
                    tip: "Permission mode"
                    onClicked: modeMenu.popup(this, 0, height + 4)
                }
                DispatchChip {
                    agent: h.agent
                }
                ChipButton {
                    visible: h.goal !== null
                    iconName: "target"
                    tint: Theme.roleColor("goal")
                    text: h.goal ? "Goal · " + (h.goal.done || 0) + "/" + (h.goal.total || 0) : ""
                    tip: "Goal progress — open the goal panel"
                    onClicked: Store.showInspectorTab("goal")
                }
                WorktreeChip {
                    agent: h.agent
                }
                ChipButton {
                    visible: h.parentAgent !== null
                    iconName: "network"
                    tint: Theme.orch
                    text: h.parentAgent ? "worker of " + h.parentAgent.name : ""
                    tip: "Open orchestrator"
                    onClicked: Store.openAgent(h.parentAgent)
                }
                Item { Layout.fillWidth: true }
            }
        }

        // ---- usage ---------------------------------------------------------------
        Row {
            Layout.alignment: Qt.AlignVCenter
            spacing: 18
            visible: h.width > 700

            Column {
                spacing: 2
                Text {
                    anchors.right: parent.right
                    text: h.agent ? Fmt.cost(h.agent.costUsd) : ""
                    color: Theme.text
                    font.pixelSize: 13
                    font.family: Theme.fontMono
                    font.weight: Font.Medium
                }
                Text {
                    anchors.right: parent.right
                    text: h.agent ? Fmt.tokens(h.agent.inputTokens) + " in · " + Fmt.tokens(h.agent.outputTokens) + " out" : ""
                    color: Theme.textFaint
                    font.pixelSize: 11
                }
            }
            MouseArea {
                id: ctxArea
                visible: h.agent !== null && h.agent.contextTokens > 0
                width: ctxCol.implicitWidth
                height: ctxCol.implicitHeight
                anchors.verticalCenter: parent.verticalCenter
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: ctxMenu.popup(ctxArea, 0, ctxArea.height + 6)
                Column {
                    id: ctxCol
                    spacing: 5
                    readonly property real f: h.agent && h.agent.contextWindow > 0 ? Math.min(1, h.agent.contextTokens / h.agent.contextWindow) : 0
                    Text {
                        text: h.agent ? (h.agent.contextWindow > 0
                              ? "ctx " + Math.round(ctxCol.f * 100) + "%"
                              : "ctx " + Fmt.tokens(h.agent.contextTokens)) : ""
                        color: ctxArea.containsMouse ? Theme.text : Theme.textMuted
                        font.pixelSize: 11
                        font.family: Theme.fontMono
                    }
                    Rectangle {
                        visible: h.agent && h.agent.contextWindow > 0
                        width: 64
                        height: 4
                        radius: Theme.rad(2)
                        color: Theme.surfaceActive
                        Rectangle {
                            width: Math.max(4, parent.width * ctxCol.f)
                            height: parent.height
                            radius: Theme.rad(2)
                            color: ctxCol.f > 0.85 ? Theme.danger : ctxCol.f > 0.6 ? Theme.warning : Theme.accent
                        }
                    }
                }
                Tip {
                    visible: ctxArea.containsMouse
                    text: h.agent ? Fmt.tokens(h.agent.contextTokens) + (h.agent.contextWindow > 0 ? " / " + Fmt.tokens(h.agent.contextWindow) : "") + " tokens in context — click to compact" : ""
                }
            }
        }

        Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 28; color: Theme.border; visible: h.width > 700 }

        // ---- actions ---------------------------------------------------------------
        Row {
            Layout.alignment: Qt.AlignVCenter
            spacing: 2
            Btn {
                visible: h.agent && h.agent.busy
                small: true
                variant: "danger"
                iconName: "circle-stop"
                text: "Interrupt"
                tipText: "Interrupt the current turn"
                anchors.verticalCenter: parent.verticalCenter
                onClicked: h.agent.interrupt()
            }
            Item { width: 6; height: 1; visible: h.agent && h.agent.busy }
            IconBtn {
                id: btwBtn
                iconName: "message-circle-question"
                tip: "Ask a side question (btw)"
                shortcut: "Ctrl+Shift+B"
                active: btwPop.opened
                onClicked: h.openBtw()
                Rectangle {
                    readonly property int pending: h.agent ? (h.agent.btwHistory || []).filter(x => x.state === "pending").length : 0
                    visible: pending > 0
                    width: 7; height: 7; radius: Theme.rad(3.5)
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 4
                    color: Theme.accent
                }
            }
            IconBtn {
                iconName: h.agent && h.agent.alive ? "power" : "rotate-ccw"
                tip: h.agent && h.agent.alive ? "Stop session" : "Resume session"
                onClicked: h.agent.alive ? h.agent.stop() : h.agent.resume()
            }
            IconBtn {
                iconName: "square-terminal"
                tip: "Open in terminal"
                onClicked: Store.openInTerminalRequested(h.agent)
            }
            IconBtn {
                iconName: "more"
                tip: "More"
                onClicked: moreMenu.popup(this, width - moreMenu.implicitWidth, height + 4)
            }
            Rectangle { width: 1; height: 20; color: Theme.border; anchors.verticalCenter: parent.verticalCenter }
            IconBtn {
                iconName: "panel-right"
                tip: Store.inspectorVisible ? "Hide inspector" : "Show inspector"
                shortcut: "Ctrl+I"
                active: Store.inspectorVisible
                onClicked: Store.inspectorVisible = !Store.inspectorVisible
            }
        }
    }
}
