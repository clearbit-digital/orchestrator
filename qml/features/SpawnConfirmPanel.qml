pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Worker spawns proposed by an orchestrator, waiting for the user (App.spawnQueue).
// Compact card: per-row model chip (tier · engine · model, change via tiered menu — which also
// offers models outside the orchestrator's allowed workers), effort chip, inherited permission
// mode, decline / accept per row, "Change all to ▾" / "Effort ▾", and Accept all / Decline all.
//   SpawnConfirmPanel { orchestratorId: App.currentAgent.id }      // above the composer
//   SpawnConfirmPanel { orchestratorId: "" }                         // whole queue
Rectangle {
    id: sp
    property string orchestratorId: ""
    property bool autoHide: true             // hidden when nothing is pending
    property int maxListHeight: 360
    readonly property var queue: App.spawnQueue
    readonly property var orchestrator: orchestratorId !== "" ? agentFor(orchestratorId, App.agents.count) : null
    property int rev: 0
    readonly property int pendingCount: pendingOf(orchestratorId, rev)
    readonly property var rowsInfo: {
        rev
        const names = {}
        let total = 0
        if (queue)
            for (let i = 0; i < queue.count; ++i) {
                const r = queue.get(i)
                if (orchestratorId !== "" && r.orchestratorId !== orchestratorId) continue
                total++
                names[r.orchestratorName] = true
            }
        return { total: total, orchestrators: Object.keys(names) }
    }
    readonly property string orchName: orchestrator ? orchestrator.name
                                     : rowsInfo.orchestrators.length === 1 ? rowsInfo.orchestrators[0] : ""

    // Opens the "Change all to ▾" model picker.
    function openChangeAll() {
        modelMenu.proposalId = ""
        modelMenu.title = "Change all to"
        modelMenu.models = App.workerModelMenu(orchestrator, true)
        modelMenu.currentEngine = ""
        modelMenu.currentModel = ""
        modelMenu.proposedEngine = ""
        modelMenu.proposedModel = ""
        modelMenu.openUnder(changeAll, true)
    }

    // `rev` / `n` only make bindings re-evaluate (the queue's methods aren't notifiable)
    function agentFor(id, n) { return App.agentById(id) }
    function rowAt(i, rev) { return queue ? queue.get(i) : ({}) }
    function pendingOf(id, rev) { return queue ? queue.pendingFor(id) : 0 }

    readonly property bool narrow: width < 560

    visible: !autoHide || pendingCount > 0
    implicitWidth: 640
    implicitHeight: col.implicitHeight + 2
    radius: Theme.r5
    color: Theme.surface
    border.color: Theme.alpha(Theme.orch, 0.38)

    Connections {
        target: sp.queue
        function onCountChanged() { sp.rev++ }
        function onDataChanged() { sp.rev++ }
        function onPendingChanged() { sp.rev++ }
        function onModelReset() { sp.rev++ }
    }

    Shadow { radius: Theme.r5; layers: 4; strength: 0.05; offsetY: 3 }

    // top accent
    Rectangle {
        x: 1
        y: 1
        width: parent.width - 2
        height: 2
        radius: Theme.rad(1)
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: Theme.alpha(Theme.orchA, 0.9) }
            GradientStop { position: 1; color: Theme.alpha(Theme.orchB, 0.6) }
        }
    }

    TierModelMenu {
        id: modelMenu
        property string proposalId: ""        // "" = change all
        onChosen: (engine, model) => {
            if (proposalId === "") sp.queue.setChoiceForAll(sp.orchestratorId, engine, model)
            else sp.queue.setChoice(proposalId, engine, model)
        }
    }

    // The Claude account of one row, or of every pending row (proposalId "").
    ClaudeAccountMenu {
        id: accountMenu
        property string proposalId: ""
        autoHint: "The account with usage to spare; moves on when it is limited"
        function openFor(item, id, account) {
            proposalId = id
            current = id === "" ? "-" : account // all rows: nothing checked
            popup(item, 0, item.height + 4)
        }
        onPicked: (account) => {
            if (proposalId === "") sp.queue.setAccountForAll(sp.orchestratorId, account)
            else sp.queue.setAccount(proposalId, account)
        }
    }

    // Reasoning effort for one row, or every pending row ("" = all; each row clamps to its model).
    AppMenu {
        id: effortMenu
        implicitWidth: 220
        property string proposalId: ""
        property var levels: []
        property string current: ""            // "" = the model's default
        property string defLevel: ""
        property string proposed: ""
        function openFor(item, id, engine, model, effort, proposedEffort) {
            proposalId = id
            levels = id === "" ? ["low", "medium", "high", "xhigh", "max"] : App.effortLevels(engine, model)
            current = effort
            defLevel = id === "" ? "" : App.defaultEffort(engine, model)
            proposed = proposedEffort
            popup(item, 0, item.height + 4)
        }
        function choose(level) {
            if (proposalId === "") sp.queue.setEffortForAll(sp.orchestratorId, level)
            else sp.queue.setEffort(proposalId, level)
        }
        AppMenuItem {
            text: "Model default" + (effortMenu.defLevel !== "" ? "  ·  " + Theme.effortLabel(effortMenu.defLevel).toLowerCase() : "")
            checkable: effortMenu.proposalId !== ""
            checked: effortMenu.current === ""
            onTriggered: effortMenu.choose("")
        }
        AppMenuSeparator {}
        Instantiator {
            model: effortMenu.levels
            delegate: AppMenuItem {
                required property string modelData
                text: Theme.effortLabel(modelData)
                hint: effortMenu.proposalId === "" ? "Models without it use their nearest level"
                      : modelData === effortMenu.proposed && effortMenu.proposed !== effortMenu.current ? "Proposed by the orchestrator" : ""
                checkable: effortMenu.proposalId !== ""
                checked: effortMenu.current === modelData
                onTriggered: effortMenu.choose(modelData)
            }
            onObjectAdded: (i, o) => effortMenu.insertItem(i + 2, o)
            onObjectRemoved: (i, o) => effortMenu.removeItem(o)
        }
    }

    // decline with an optional reason (one row, or all)
    Popup {
        id: declinePop
        property string proposalId: ""        // "" = decline all
        property string workerName: ""
        width: 320
        padding: 12
        margins: 8
        focus: true
        scale: Store.uiScale
        transformOrigin: Popup.TopRight
        function openFor(item, id, name) {
            proposalId = id
            workerName = name
            parent = item
            x = item.width - width
            y = item.height + 4
            reasonField.text = ""
            open()
        }
        function submit() {
            const r = reasonField.text.trim()
            if (proposalId === "") sp.queue.rejectAll(sp.orchestratorId, r)
            else sp.queue.reject(proposalId, r)
            close()
        }
        onOpened: reasonField.forceActiveFocus()
        background: Rectangle {
            color: Theme.surfaceRaised
            radius: Theme.r3
            border.color: Theme.borderStrong
            Shadow { radius: Theme.r3; layers: 5 }
        }
        contentItem: ColumnLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: declinePop.proposalId === "" ? "Decline all proposed workers?" : "Decline “" + declinePop.workerName + "”?"
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Field {
                id: reasonField
                Layout.fillWidth: true
                placeholderText: "Reason for the orchestrator (optional)"
                onAccepted: declinePop.submit()
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: "It's told why, and can re-plan."
                    color: Theme.textFaint
                    font.pixelSize: 11
                }
                Btn { small: true; variant: "ghost"; text: "Cancel"; onClicked: declinePop.close() }
                Btn { small: true; variant: "danger"; iconName: "x"; text: "Decline"; onClicked: declinePop.submit() }
            }
        }
    }

    ColumnLayout {
        id: col
        x: 1
        y: 1
        width: parent.width - 2
        spacing: 0

        // ---- header -------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 10
            Layout.topMargin: 10
            Layout.bottomMargin: 8
            spacing: 10
            EngineMark {
                engine: sp.orchestrator ? sp.orchestrator.engine : "claude"
                role: "orchestrator"
                size: 24
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.StyledText
                    text: (sp.orchName !== "" ? "<b>" + Ui.escapeHtml(sp.orchName) + "</b> proposes "
                                              : Fmt.plural(sp.rowsInfo.orchestrators.length, "orchestrator") + " propose ")
                          + Fmt.plural(sp.pendingCount, "worker")
                    color: Theme.text
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    visible: !sp.narrow
                    text: "Check each job and model — nothing starts until you accept"
                    color: Theme.textFaint
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
            }
            ChipButton {
                id: changeAll
                text: "Change all to"
                iconName: "layers"
                showChevron: true
                tip: "Use one model for every proposed worker"
                enabled: sp.pendingCount > 0
                onClicked: sp.openChangeAll()
            }
            ChipButton {
                id: effortAll
                text: "Effort"
                iconName: "gauge"
                showChevron: true
                tip: "Use one reasoning effort for every proposed worker"
                enabled: sp.pendingCount > 0
                onClicked: effortMenu.openFor(effortAll, "", "", "", "", "")
            }
            ChipButton {
                id: accountAll
                visible: Store.multiClaude
                text: "Account"
                iconName: "user"
                showChevron: true
                tip: "Run every proposed Claude worker on one account"
                enabled: sp.pendingCount > 0
                onClicked: accountMenu.openFor(accountAll, "", "")
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        // ---- proposals -------------------------------------------------------------
        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(rowsCol.implicitHeight, sp.maxListHeight)
            contentHeight: rowsCol.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentHeight > height
            ScrollBar.vertical: AppScrollBar {}

            Column {
                id: rowsCol
                width: flick.width
                Repeater {
                    model: sp.queue
                    delegate: Item {
                        id: row
                        required property int index
                        // roles read through get(): a role named "model" clashes with the delegate's model object
                        readonly property var d: sp.rowAt(index, sp.rev)
                        readonly property string proposalId: d.proposalId || ""
                        readonly property string orchestratorId: d.orchestratorId || ""
                        readonly property string orchestratorName: d.orchestratorName || ""
                        readonly property string name: d.name || ""
                        readonly property string engine: d.engine || "claude"
                        readonly property string modelId: d.model || ""
                        readonly property string tier: d.tier || ""
                        readonly property string proposedEngine: d.proposedEngine || ""
                        readonly property string proposedModel: d.proposedModel || ""
                        readonly property bool changed: d.changed === true
                        readonly property string task: d.task || ""
                        readonly property string isolation: d.isolation || ""
                        readonly property string permissionMode: d.permissionMode || ""
                        readonly property string effort: d.effort || ""
                        readonly property string proposedEffort: d.proposedEffort || ""
                        readonly property string account: d.account || ""
                        readonly property string proposedAccount: d.proposedAccount || ""
                        readonly property var effortLevels: App.effortLevels(engine, modelId)
                        readonly property string reason: d.reason || ""
                        readonly property string decision: d.state || "pending"
                        readonly property bool matches: sp.orchestratorId === "" || orchestratorId === sp.orchestratorId
                        readonly property bool pending: decision === "pending"
                        property bool expanded: false

                        visible: matches
                        width: rowsCol.width
                        height: matches ? rowLay.implicitHeight + 20 : 0
                        opacity: pending ? 1 : 0.55

                        HoverHandler { id: rowHov }
                        Rectangle {
                            anchors.fill: parent
                            color: rowHov.hovered && row.pending ? Theme.alpha("#ffffff", 0.018) : "transparent"
                        }
                        Rectangle {
                            visible: row.index > 0
                            x: 14
                            width: parent.width - 28
                            height: 1
                            color: Theme.borderSoft
                        }

                        GridLayout {
                            id: rowLay
                            x: 14
                            y: 10
                            width: parent.width - 24
                            columns: sp.narrow ? 1 : 2
                            columnSpacing: 12
                            rowSpacing: 8

                            // job
                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignTop
                                spacing: 3
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Icon { name: "bot"; size: 13; color: Theme.textMuted }
                                    Text {
                                        text: row.name || "worker"
                                        color: Theme.text
                                        font.pixelSize: 13
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                        Layout.maximumWidth: 220
                                    }
                                    Text {
                                        visible: sp.orchestratorId === "" && row.orchestratorName !== ""
                                        Layout.maximumWidth: 180
                                        elide: Text.ElideRight
                                        text: "· " + row.orchestratorName
                                        color: Theme.textFaint
                                        font.pixelSize: 12
                                    }
                                    Rectangle {
                                        visible: row.isolation === "worktree"
                                        implicitWidth: wtRow.implicitWidth + 10
                                        implicitHeight: 16
                                        radius: Theme.rad(4)
                                        color: Theme.alpha(Theme.success, 0.08)
                                        border.color: Theme.alpha(Theme.success, 0.22)
                                        Row {
                                            id: wtRow
                                            anchors.centerIn: parent
                                            spacing: 3
                                            Icon { name: "git-branch"; size: 10; color: Theme.success; anchors.verticalCenter: parent.verticalCenter }
                                            Text { text: "worktree"; color: Theme.success; font.pixelSize: 10; anchors.verticalCenter: parent.verticalCenter }
                                        }
                                    }
                                    Badge {
                                        id: modeBadge
                                        visible: row.permissionMode !== ""
                                        implicitHeight: 16
                                        iconName: "shield"
                                        text: Theme.permissionModeLabel(row.permissionMode)
                                        tint: Theme.permissionModeColor(row.permissionMode)
                                        HoverHandler { id: modeHov }
                                        Tip {
                                            visible: modeHov.hovered
                                            text: "Permission mode " + row.permissionMode + " — inherited from " + (row.orchestratorName || "the orchestrator")
                                        }
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                                Text {
                                    id: taskText
                                    Layout.fillWidth: true
                                    text: row.task
                                    color: Theme.textSecondary
                                    font.pixelSize: 12
                                    lineHeight: 1.2
                                    wrapMode: Text.Wrap
                                    maximumLineCount: row.expanded ? 1000 : 2
                                    elide: Text.ElideRight
                                    MouseArea {
                                        anchors.fill: parent
                                        enabled: taskText.truncated || row.expanded
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: row.expanded = !row.expanded
                                    }
                                }
                                Text {
                                    visible: row.reason !== ""
                                    Layout.fillWidth: true
                                    text: row.reason
                                    color: Theme.textFaint
                                    font.pixelSize: 11
                                    font.italic: true
                                    elide: Text.ElideRight
                                }
                            }

                            // model chip + actions (beside the job, or under it when narrow)
                            RowLayout {
                                Layout.alignment: Qt.AlignTop | (sp.narrow ? Qt.AlignLeft : Qt.AlignRight)
                                Layout.fillWidth: sp.narrow
                                spacing: 8
                                AbstractButton {
                                    id: chip
                                    Layout.alignment: Qt.AlignTop
                                    Layout.maximumWidth: 250
                                    enabled: row.pending
                                    hoverEnabled: true
                                    implicitHeight: 28
                                    implicitWidth: chipRow.implicitWidth + 16
                                    onClicked: {
                                        modelMenu.proposalId = row.proposalId
                                        modelMenu.title = "Model for " + (row.name || "worker")
                                        modelMenu.models = App.workerModelMenu(App.agentById(row.orchestratorId), true)
                                        modelMenu.currentEngine = row.engine
                                        modelMenu.currentModel = row.modelId
                                        modelMenu.proposedEngine = row.proposedEngine
                                        modelMenu.proposedModel = row.proposedModel
                                        modelMenu.openUnder(chip, true)
                                    }
                                    background: Rectangle {
                                        radius: Theme.r2
                                        color: chip.down ? Theme.surfaceActive : chip.hovered ? Theme.controlHover : Theme.controlBg
                                        border.color: chip.hovered ? Theme.borderStrong : Theme.border
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    }
                                    contentItem: Item {
                                        Row {
                                            id: chipRow
                                            anchors.centerIn: parent
                                            spacing: 6
                                            TierBadge { tier: row.tier; anchors.verticalCenter: parent.verticalCenter }
                                            Icon {
                                                name: Icons.engineGlyph(row.engine, "")
                                                size: 13
                                                color: Theme.engineColor(row.engine)
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                            Text {
                                                text: Fmt.shortModel(row.modelId)
                                                color: Theme.text
                                                font.pixelSize: 12
                                                font.family: Theme.fontMono
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                            Badge {
                                                visible: App.isFreeModel(row.engine, row.modelId)
                                                text: "Free"
                                                tint: Theme.success
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                            Icon {
                                                visible: row.pending
                                                name: "chevron-down"
                                                size: 12
                                                color: Theme.textFaint
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                        }
                                    }
                                    // "changed" dot
                                    Rectangle {
                                        visible: row.changed
                                        width: 8; height: 8; radius: Theme.rad(4)
                                        x: parent.width - 5
                                        y: -3
                                        color: Theme.warning
                                        border.color: Theme.surface
                                        border.width: 2
                                    }
                                    Tip {
                                        visible: chip.hovered
                                        text: row.changed ? "Changed — orchestrator proposed " + Theme.engineShort(row.proposedEngine) + " · " + row.proposedModel
                                                          : Theme.engineName(row.engine) + " · " + row.modelId + " — click to change"
                                    }
                                }

                                AbstractButton {
                                    id: effortChip
                                    Layout.alignment: Qt.AlignTop
                                    visible: row.effortLevels.length > 0
                                    enabled: row.pending
                                    hoverEnabled: true
                                    implicitHeight: 28
                                    implicitWidth: effortRow.implicitWidth + 16
                                    onClicked: effortMenu.openFor(effortChip, row.proposalId, row.engine, row.modelId, row.effort, row.proposedEffort)
                                    background: Rectangle {
                                        radius: Theme.r2
                                        color: effortChip.down ? Theme.surfaceActive : effortChip.hovered ? Theme.controlHover : Theme.controlBg
                                        border.color: effortChip.hovered ? Theme.borderStrong : Theme.border
                                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                                    }
                                    contentItem: Item {
                                        Row {
                                            id: effortRow
                                            anchors.centerIn: parent
                                            spacing: 5
                                            Icon { name: "gauge"; size: 13; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                                            Text {
                                                text: Theme.effortShort(row.effort !== "" ? row.effort : App.defaultEffort(row.engine, row.modelId))
                                                color: Theme.text
                                                font.pixelSize: 12
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                            Icon {
                                                visible: row.pending
                                                name: "chevron-down"
                                                size: 12
                                                color: Theme.textFaint
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                        }
                                    }
                                    // "changed" dot
                                    Rectangle {
                                        visible: row.effort !== row.proposedEffort
                                        width: 8; height: 8; radius: Theme.rad(4)
                                        x: parent.width - 5
                                        y: -3
                                        color: Theme.warning
                                        border.color: Theme.surface
                                        border.width: 2
                                    }
                                    Tip {
                                        visible: effortChip.hovered
                                        text: row.effort !== row.proposedEffort
                                              ? "Changed — orchestrator proposed " + (row.proposedEffort !== "" ? Theme.effortLabel(row.proposedEffort).toLowerCase() : "the model default")
                                              : "Reasoning effort" + (row.effort === "" ? " (model default)" : "") + " — click to change"
                                    }
                                }

                                ChipButton {
                                    // Several Claude accounts: the one this worker runs on
                                    id: accountChip
                                    Layout.alignment: Qt.AlignTop
                                    visible: row.engine === "claude" && Store.multiClaude
                                    enabled: row.pending
                                    implicitHeight: 28
                                    iconName: row.account !== "" ? "pin" : "user"
                                    readonly property var acct: (App.claudeAccounts.accounts, Store.claudeAccount(row.account))
                                    tint: acct && acct.limited ? Theme.warning : row.account !== row.proposedAccount ? Theme.warning : Theme.textMuted
                                    text: acct ? acct.name : "Auto account"
                                    showChevron: row.pending
                                    tip: (row.account !== row.proposedAccount ? "Changed — orchestrator proposed " + (row.proposedAccount !== "" ? Store.claudeAccountName(row.proposedAccount) : "automatic") + ". "
                                                                              : "Claude account — ")
                                         + (acct ? Store.claudeAccountUsageText(acct) : "the one with usage to spare")
                                    onClicked: accountMenu.openFor(accountChip, row.proposalId, row.account)
                                }

                                Item { visible: sp.narrow; Layout.fillWidth: true }
                                // actions / decided state
                                Row {
                                    Layout.alignment: Qt.AlignTop
                                    Layout.topMargin: 2
                                    spacing: 2
                                    visible: row.pending
                                    IconBtn {
                                        id: declineBtn
                                        boxSize: 24
                                        iconSize: 14
                                        iconName: "x"
                                        tip: "Decline…"
                                        hoverColor: Theme.alpha(Theme.danger, 0.14)
                                        iconColor: hovered ? Theme.danger : Theme.textMuted
                                        onClicked: declinePop.openFor(declineBtn, row.proposalId, row.name)
                                    }
                                    IconBtn {
                                        boxSize: 24
                                        iconSize: 14
                                        iconName: "check"
                                        tip: "Accept"
                                        hoverColor: Theme.alpha(Theme.success, 0.14)
                                        iconColor: hovered ? Theme.success : Theme.textMuted
                                        onClicked: sp.queue.accept(row.proposalId)
                                    }
                                }
                                Badge {
                                    visible: !row.pending
                                    Layout.alignment: Qt.AlignTop
                                    Layout.topMargin: 4
                                    text: row.decision === "accepted" ? "Accepted" : "Declined"
                                    tint: row.decision === "accepted" ? Theme.success : Theme.danger
                                }
                        
                            }
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        // ---- footer -------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 10
            Layout.topMargin: 8
            Layout.bottomMargin: 8
            spacing: 8
            Item { visible: sp.narrow; Layout.fillWidth: true }
            Text {
                Layout.fillWidth: true
                visible: !sp.narrow
                text: sp.rowsInfo.total > sp.pendingCount
                      ? (sp.rowsInfo.total - sp.pendingCount) + " decided · waiting for the rest of the batch"
                      : "Your choices are sent back to " + (sp.orchName !== "" ? sp.orchName : "the orchestrator")
                color: Theme.textFaint
                font.pixelSize: 11
                elide: Text.ElideRight
            }
            Btn {
                id: declineAllBtn
                small: true
                variant: "ghost"
                text: "Decline all"
                enabled: sp.pendingCount > 0
                onClicked: declinePop.openFor(declineAllBtn, "", "")
            }
            Btn {
                variant: "primary"
                iconName: "check"
                text: sp.pendingCount > 1 ? "Accept all " + sp.pendingCount : "Accept"
                enabled: sp.pendingCount > 0
                onClicked: sp.queue.acceptAll(sp.orchestratorId)
            }
        }
    }
}
