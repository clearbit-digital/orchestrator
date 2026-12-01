import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Claude subscription windows with "use it or lose it" estimates: current usage,
// projected usage at the reset (ghost bar), countdown and advice; then Command Code
// and Cursor Agent plan usage.
Popup {
    id: up
    width: 340
    padding: 0
    focus: true
    scale: Store.uiScale
    transformOrigin: Popup.BottomLeft
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    // Accounts no agent has reported on yet: asked now (one tiny call each), so every bar fills in
    onAboutToShow: App.claudeAccounts.checkMissingUsage()

    readonly property var fc: Store.forecast
    readonly property var usage: App.claudeUsage || ({})
    readonly property bool hasClaude: usage.fiveHour !== undefined || usage.sevenDay !== undefined

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.98; to: Store.uiScale; duration: 130; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }

    background: Rectangle {
        color: Theme.surfaceRaised
        radius: Theme.r4
        border.color: Theme.borderStrong
        Shadow { radius: Theme.r4; layers: 6; strength: 0.07; offsetY: 6 }
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 14
            Layout.bottomMargin: 10
            spacing: 8
            EngineMark { engine: "claude"; size: 22 }
            Text {
                Layout.fillWidth: true
                // With several Claude accounts (Settings → General): the one in use, whose limits these are
                text: App.claudeAccounts.accounts.length > 1 ? "Claude usage · " + App.claudeAccounts.activeName : "Claude usage"
                elide: Text.ElideRight
                color: Theme.text
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
            UsageChip { status: up.fc.status || "unknown" }
        }

        Text {
            visible: (up.fc.message || "") !== ""
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 12
            text: up.fc.message || ""
            color: Theme.textSecondary
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.2
        }

        // Claude Code's /low-priority for every Claude agent, once the 5-hour limit is reached
        Rectangle {
            visible: App.claudeLowPriority || up.usage.sessionLimited === true
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 12
            implicitHeight: lpCol.implicitHeight + 20
            radius: Theme.r3
            color: Theme.alpha(App.claudeLowPriority ? Theme.accent : Theme.warning, 0.08)
            border.color: Theme.alpha(App.claudeLowPriority ? Theme.accent : Theme.warning, 0.3)
            ColumnLayout {
                id: lpCol
                x: 10
                y: 10
                width: parent.width - 20
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: App.claudeLowPriority ? "Lower priority until " + Fmt.time(App.claudeLowPriorityUntil)
                                                : "5-hour limit reached · resets " + Fmt.time(up.usage.limitResetsAt)
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                }
                Text {
                    Layout.fillWidth: true
                    text: App.claudeLowPriority
                          ? "Claude agents keep working on your weekly limit; without spare capacity they try again every 10 minutes. Ends by itself when the 5-hour window resets, and the agents carry on."
                          : "The agents it stopped carry on when it resets. If your plan offers it, they can continue now at lower priority (Claude Code's /low-priority): it uses your weekly limit, and replies may wait for spare capacity."
                    color: Theme.textMuted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    lineHeight: 1.2
                }
                Btn {
                    small: true
                    variant: "tinted"
                    tint: Theme.accent
                    iconName: App.claudeLowPriority ? "circle-stop" : "play"
                    text: App.claudeLowPriority ? "Stop lower priority" : "Continue at lower priority"
                    onClicked: App.setClaudeLowPriority(!App.claudeLowPriority)
                }
            }
        }

        Repeater {
            model: [
                { key: "fiveHour", label: "5-hour window", fallback: up.usage.fiveHour, resets: up.usage.fiveHourResetsAt },
                { key: "sevenDay", label: "Weekly", fallback: up.usage.sevenDay, resets: up.usage.sevenDayResetsAt }
            ]
            delegate: ColumnLayout {
                id: win
                required property var modelData
                required property int index
                readonly property var w: up.fc[modelData.key] || ({})
                readonly property real used: Math.max(0, Math.min(1, Number(w.used !== undefined ? w.used : modelData.fallback) || 0))
                readonly property real projected: w.projected !== undefined ? Math.max(used, Number(w.projected) || 0) : used
                readonly property var resetsAt: w.resetsAt || modelData.resets
                readonly property color tint: Store.usageColor(w.status || "unknown")
                visible: w.used !== undefined || modelData.fallback !== undefined
                Layout.fillWidth: true
                Layout.leftMargin: 14
                Layout.rightMargin: 14
                Layout.bottomMargin: 12
                spacing: 6

                Rectangle {
                    visible: win.index > 0
                    Layout.fillWidth: true
                    Layout.bottomMargin: 6
                    Layout.preferredHeight: 1
                    color: Theme.border
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Text { text: win.modelData.label; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: Math.round(win.used * 100) + "% used"
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        font.family: Theme.fontMono
                    }
                }
                // bar: used (solid) + projected at reset (ghost)
                Item {
                    Layout.fillWidth: true
                    implicitHeight: 8
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.rad(4)
                        color: Theme.surfaceActive
                    }
                    Rectangle {
                        width: parent.width * Math.min(1, win.projected)
                        height: parent.height
                        radius: Theme.rad(4)
                        color: Theme.alpha(win.tint, 0.28)
                        border.color: Theme.alpha(win.tint, 0.45)
                    }
                    Rectangle {
                        width: Math.max(4, parent.width * win.used)
                        height: parent.height
                        radius: Theme.rad(4)
                        color: win.used > 0.9 ? Theme.danger : win.used > 0.7 ? Theme.warning : Theme.cc
                    }
                    Rectangle {
                        // projection would exceed the limit before the reset
                        visible: win.projected > 1
                        x: parent.width - 2
                        y: -2
                        width: 2
                        height: parent.height + 4
                        color: Theme.danger
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Text {
                        Layout.fillWidth: true
                        text: win.w.projected !== undefined
                              ? "→ " + Math.round(win.projected * 100) + "% at reset" + (win.projected > 1 ? " (limit hit first)" : "")
                              : "Not enough data for a projection yet"
                        color: win.projected > 1 ? Theme.danger : Theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                    Text {
                        Layout.alignment: Qt.AlignTop
                        text: Store.resetCountdown(win.resetsAt)
                        color: Theme.textFaint
                        font.pixelSize: 12
                    }
                }
                Text {
                    visible: Fmt.valid(win.w.exhaustAt)
                    Layout.fillWidth: true
                    text: "At this pace the limit is reached " + Store.relativeFuture(win.w.exhaustAt)
                    color: Theme.warning
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                Text {
                    visible: (win.w.advice || "") !== "" && win.w.advice !== up.fc.message
                    Layout.fillWidth: true
                    text: win.w.advice || ""
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.margins: 10
            Layout.leftMargin: 14
            text: (up.fc.sampleCount || 0) > 0
                  ? "Estimated from " + Fmt.plural(up.fc.sampleCount, "sample") + " · updated " + Fmt.ago(up.fc.updatedAt)
                  : "Estimates appear after a Claude session reports its limits"
            color: Theme.textFaint
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }
    
        // ---- Every Claude account (several: Settings → Logins), as each last reported ----
        Rectangle {
            visible: Store.multiClaude
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.border
        }
        ColumnLayout {
            visible: Store.multiClaude
            Layout.fillWidth: true
            Layout.margins: 14
            Layout.topMargin: 12
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: "All Claude accounts"
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }
                IconBtn {
                    visible: App.claudeAccounts.canCheckUsage
                    iconName: "refresh"
                    iconSize: 14
                    boxSize: 24
                    tip: "Check every account's usage now (one tiny Haiku call each)"
                    onClicked: App.claudeAccounts.accounts.forEach(a => App.claudeAccounts.checkUsage(a.id))
                }
            }
            Repeater {
                model: App.claudeAccounts.accounts
                delegate: ColumnLayout {
                    id: acc
                    required property var modelData
                    readonly property var counts: App.claudeAccounts.agentCounts[modelData.id] || ({})
                    Layout.fillWidth: true
                    spacing: 2
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            text: acc.modelData.name
                            elide: Text.ElideRight
                            color: Theme.text
                            font.pixelSize: 12
                            font.weight: acc.modelData.active ? Font.DemiBold : Font.Normal
                        }
                        Badge { visible: acc.modelData.active; text: "in use"; tint: Theme.accent }
                        Badge { visible: acc.modelData.limited; text: "limited"; tint: Theme.warning }
                        Badge {
                            visible: (acc.counts.live || 0) > 0
                            text: (acc.counts.working || 0) + "/" + acc.counts.live + " working"
                            iconName: "bot"
                        }
                        Spinner { visible: acc.modelData.checking; size: 12 }
                        IconBtn {
                            visible: App.claudeAccounts.canCheckUsage && !acc.modelData.checking
                            iconName: "refresh"
                            iconSize: 12
                            boxSize: 20
                            tip: "Check this account's usage now" + (Fmt.valid(acc.modelData.updatedAt) ? " (reported " + Fmt.ago(acc.modelData.updatedAt) + ")" : "")
                            onClicked: App.claudeAccounts.checkUsage(acc.modelData.id)
                        }
                        Btn {
                            visible: !acc.modelData.active
                            small: true
                            variant: "ghost"
                            text: "Use"
                            onClicked: App.claudeAccounts.use(acc.modelData.id)
                        }
                    }
                    // both windows on one line: label, bar, % (the reset time in the tooltip)
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Repeater {
                            model: [
                                { label: "5h", used: acc.modelData.fiveHour, resets: acc.modelData.fiveHourResetsAt },
                                { label: "wk", used: acc.modelData.sevenDay, resets: acc.modelData.sevenDayResetsAt }
                            ]
                            delegate: RowLayout {
                                id: bar
                                required property var modelData
                                readonly property bool known: modelData.used !== undefined
                                readonly property real used: Math.max(0, Math.min(1, Number(modelData.used) || 0))
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                spacing: 6
                                Text { text: bar.modelData.label; color: Theme.textMuted; font.pixelSize: 11 }
                                Item {
                                    Layout.fillWidth: true
                                    implicitHeight: 5
                                    Rectangle { anchors.fill: parent; radius: Theme.rad(3); color: Theme.surfaceActive }
                                    Rectangle {
                                        visible: bar.known
                                        width: Math.max(3, parent.width * bar.used)
                                        height: parent.height
                                        radius: Theme.rad(3)
                                        color: bar.used > 0.9 ? Theme.danger : bar.used > 0.7 ? Theme.warning : Theme.cc
                                    }
                                }
                                Text {
                                    Layout.preferredWidth: 30
                                    horizontalAlignment: Text.AlignRight
                                    text: bar.known ? Math.round(bar.used * 100) + "%" : "—"
                                    color: Theme.textSecondary
                                    font.pixelSize: 11
                                    font.family: Theme.fontMono
                                }
                                HoverHandler { id: barHov }
                                Tip { visible: barHov.hovered && Fmt.valid(bar.modelData.resets); text: Store.resetCountdown(bar.modelData.resets) }
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: acc.modelData.checkError ? acc.modelData.checkError
                              : acc.modelData.limited ? "Limited · resets " + Fmt.time(acc.modelData.limitedUntil)
                              : !Fmt.valid(acc.modelData.updatedAt) ? "No usage reported yet" : ""
                        color: acc.modelData.checkError ? Theme.warning : Theme.textFaint
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        Rectangle {
            visible: App.cmdAvailable
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.border
        }
        CmdUsageSection {
            visible: App.cmdAvailable
            Layout.fillWidth: true
        }
        Rectangle {
            visible: App.cursorAvailable
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.border
        }
        CursorUsageSection {
            visible: App.cursorAvailable
            Layout.fillWidth: true
        }
        Rectangle {
            visible: App.codexAvailable
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.border
        }
        CodexUsageSection {
            visible: App.codexAvailable
            Layout.fillWidth: true
        }
    }
}
