import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Grab a session running in another terminal, or resume a recent one.
ModalDialog {
    id: dlg
    title: "Grab a session"
    subtitle: "Take over a Claude Code or Command Code session that's running in another terminal, or resume a recent one."
    iconName: "hand"
    width: 780
    height: Math.min(640, fitHeight)
    bodySpacing: 12
    showFooter: false

    property string tab: "live"
    property string query: ""

    // Sample rows so the dialog can be reviewed with --demo before the scanner lands.
    readonly property var demoLive: [
        { engine: "claude", pid: 48211, sessionId: "9b2e41c0-7d1a-4c55-b0e2-1f9a3c7d2e10", cwd: App.homePath() + "/projects/acme-api",
          name: "", title: "Investigate the flaky checkout test in CI", status: "busy", tty: "/dev/pts/3",
          startedAt: new Date(Date.now() - 23 * 60000), transcriptPath: "", terminal: "kitty", demo: true },
        { engine: "cmd", pid: 50377, sessionId: "c4d1e7aa-22f0-4b8e-9a51-6e0f2b3c4d5e", cwd: App.homePath() + "/projects/infra",
          name: "infra", title: "Terraform: move staging into the new VPC", status: "idle", tty: "/dev/pts/7",
          startedAt: new Date(Date.now() - 2 * 3600000), transcriptPath: "", terminal: "tmux", demo: true },
        { engine: "claude", pid: 51002, sessionId: "0f3a9d12-5b6c-4e7f-8a9b-0c1d2e3f4a5b", cwd: App.homePath() + "/dotfiles",
          name: "", title: "Refactor the zsh prompt and lazy-load nvm", status: "idle", tty: "",
          startedAt: new Date(Date.now() - 6 * 60000), transcriptPath: "", terminal: "", demo: true }
    ]
    readonly property var demoRecent: [
        { engine: "claude", sessionId: "9b2e41c0-7d1a-4c55-b0e2-1f9a3c7d2e10", cwd: App.homePath() + "/projects/acme-api", title: "Investigate the flaky checkout test in CI", updatedAt: new Date(Date.now() - 60000), sizeBytes: 412000, live: true, demo: true },
        { engine: "cmd", sessionId: "aa01", cwd: App.homePath() + "/projects/docs", title: "Fix broken anchors in the API reference sidebar", updatedAt: new Date(Date.now() - 3 * 3600000), sizeBytes: 88000, live: false, demo: true },
        { engine: "claude", sessionId: "aa02", cwd: App.homePath() + "/projects/acme-web", title: "Add dark mode to the settings page", updatedAt: new Date(Date.now() - 26 * 3600000), sizeBytes: 1290000, live: false, demo: true },
        { engine: "claude", sessionId: "aa03", cwd: App.homePath() + "/projects/acme-web", title: "Upgrade to React 20 and fix the hydration warnings", updatedAt: new Date(Date.now() - 3 * 86400000), sizeBytes: 2400000, live: false, demo: true },
        { engine: "cmd", sessionId: "aa04", cwd: App.homePath() + "/projects/ml-pipeline", title: "Profile the feature extraction step", updatedAt: new Date(Date.now() - 5 * 86400000), sizeBytes: 640000, live: false, demo: true },
        { engine: "claude", sessionId: "aa05", cwd: App.homePath() + "/projects/infra", title: "Write a runbook for the database failover", updatedAt: new Date(Date.now() - 9 * 86400000), sizeBytes: 310000, live: false, demo: true }
    ]

    readonly property var live: Store.demo && App.scanner.liveSessions.length === 0 ? demoLive : App.scanner.liveSessions
    readonly property var recentAll: Store.demo && App.scanner.recentSessions.length === 0 ? demoRecent : App.scanner.recentSessions
    readonly property var recent: {
        const q = query.trim()
        if (q === "") return recentAll
        return recentAll
            .map(s => ({ s: s, score: Ui.fuzzyScore(q, (s.title || "") + " " + (s.cwd || "") + " " + (s.sessionId || "")) }))
            .filter(x => x.score >= 0)
            .sort((a, b) => b.score - a.score)
            .map(x => x.s)
    }

    onAboutToShow: {
        query = ""
        App.scanner.refresh()
    }

    function openInApp(session) {
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            if (a.sessionId === session.sessionId) { Store.openAgent(a); close(); return }
        }
    }

    function grab(session, mode) {
        if (session.demo) {
            Store.toast("Demo session", "This is sample data — there's nothing real to grab.", "", "info")
            return
        }
        const a = App.scanner.grab(session, mode)
        if (a) {
            Store.openAgent(a)
            close()
        }
    }

    Connections {
        target: App.scanner
        function onError(message) { Store.toast("Couldn't grab session", message, "", "error") }
    }

    // ---- toolbar ----------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Segmented {
            Layout.preferredWidth: 300
            options: [
                { value: "live", label: "Running now · " + dlg.live.length, icon: "activity" },
                { value: "recent", label: "Recent · " + dlg.recentAll.length, icon: "history" }
            ]
            value: dlg.tab
            onActivated: (v) => dlg.tab = v
        }
        Item { Layout.fillWidth: true }
        Row {
            visible: App.scanner.scanning
            spacing: 6
            Spinner { size: 13; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "Scanning…"; color: Theme.textMuted; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
        Btn {
            small: true
            iconName: "refresh"
            text: "Refresh"
            enabled: !App.scanner.scanning
            onClicked: App.scanner.refresh()
        }
    }

    StackLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        currentIndex: dlg.tab === "live" ? 0 : 1

        // ---- running now ----------------------------------------------------------
        ColumnLayout {
            spacing: 10

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: infoRow.implicitHeight + 20
                radius: Theme.r3
                color: Theme.alpha(Theme.warning, 0.06)
                border.color: Theme.alpha(Theme.warning, 0.28)
                RowLayout {
                    id: infoRow
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 10
                    Icon { Layout.alignment: Qt.AlignTop; name: "alert-triangle"; size: 15; color: Theme.warning }
                    Text {
                        Layout.fillWidth: true
                        textFormat: Text.StyledText
                        text: "<b>Take over</b> ends the process in that terminal and continues the session here. "
                            + "<b>When idle</b> waits for its current turn to finish first. "
                            + "<b>Fork</b> leaves the original running and continues a copy here.<br/>"
                            + "Careful: one of these may be the very Claude Code session you're chatting in right now."
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.2
                    }
                }
            }

            ListView {
                id: liveList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 8
                boundsBehavior: Flickable.StopAtBounds
                model: dlg.live
                ScrollBar.vertical: AppScrollBar {}
                delegate: Rectangle {
                    id: lr
                    required property var modelData
                    readonly property var s: modelData
                    width: liveList.width
                    implicitHeight: 74
                    radius: Theme.r4
                    color: lrHov.hovered ? Theme.surfaceHover : Theme.surfaceRaised
                    border.color: lrHov.hovered ? Theme.borderStrong : Theme.border
                    HoverHandler { id: lrHov }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 12
                        spacing: 12
                        EngineMark { engine: lr.s.engine; size: 30 }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Text {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: Math.ceil(implicitWidth)
                                    text: lr.s.title || lr.s.firstPrompt || lr.s.name || "Untitled session"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Rectangle {
                                    implicitHeight: 18
                                    implicitWidth: stRow.implicitWidth + 12
                                    radius: Theme.rad(9)
                                    color: Theme.alpha(lr.s.status === "busy" ? Theme.busy : lr.s.status === "idle" ? Theme.success : Theme.textMuted, 0.12)
                                    Row {
                                        id: stRow
                                        anchors.centerIn: parent
                                        spacing: 5
                                        StatusDot { status: lr.s.status === "busy" ? "busy" : lr.s.status === "idle" ? "idle" : "stopped"; size: 6; anchors.verticalCenter: parent.verticalCenter }
                                        Text {
                                            text: lr.s.status === "busy" ? "Busy" : lr.s.status === "idle" ? "Idle" : "Unknown"
                                            color: lr.s.status === "busy" ? Theme.busy : lr.s.status === "idle" ? Theme.success : Theme.textMuted
                                            font.pixelSize: 11
                                            font.weight: Font.DemiBold
                                            anchors.verticalCenter: parent.verticalCenter
                                        }
                                    }
                                }
                                Item { Layout.fillWidth: true }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: [App.shortenPath(lr.s.cwd || ""),
                                       "pid " + lr.s.pid,
                                       lr.s.tty ? lr.s.tty.replace("/dev/", "") : "",
                                       lr.s.terminal || "",
                                       lr.s.startedAt ? "started " + Fmt.ago(lr.s.startedAt) : ""].filter(x => x !== "").join("  ·  ")
                                color: Theme.textMuted
                                font.pixelSize: 12
                                font.family: Theme.fontMono
                                elide: Text.ElideRight
                            }
                        }
                        Badge {
                            visible: lr.s.inApp === true
                            text: "In Orchestrator"
                            tint: Theme.accent
                        }
                        Btn {
                            small: true
                            variant: "primary"
                            iconName: "hand"
                            text: "Take over"
                            enabled: lr.s.inApp !== true
                            tipText: "Stop it in its terminal and continue here"
                            onClicked: dlg.grab(lr.s, "takeover")
                        }
                        Btn {
                            small: true
                            text: "When idle"
                            iconName: "clock"
                            enabled: lr.s.status !== "idle" && lr.s.inApp !== true
                            tipText: "Take over as soon as the current turn finishes"
                            onClicked: dlg.grab(lr.s, "whenIdle")
                        }
                        Btn {
                            small: true
                            text: "Fork"
                            iconName: "git-fork"
                            enabled: lr.s.inApp !== true
                            tipText: "Leave the original running; continue a copy here"
                            onClicked: dlg.grab(lr.s, "fork")
                        }
                    }
                }

                EmptyState {
                    visible: liveList.count === 0
                    anchors.centerIn: parent
                    iconName: "terminal"
                    title: App.scanner.scanning ? "Looking for sessions…" : "No running sessions found"
                    body: "Start claude or cmd in any terminal and it will show up here."
                }
            }
        }

        // ---- recent ---------------------------------------------------------------
        ColumnLayout {
            spacing: 10
            Field {
                Layout.fillWidth: true
                iconName: "search"
                placeholderText: "Search by title, directory or session id…"
                text: dlg.query
                onTextChanged: dlg.query = text
            }
            ListView {
                id: recentList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                boundsBehavior: Flickable.StopAtBounds
                model: dlg.recent
                ScrollBar.vertical: AppScrollBar {}
                delegate: Rectangle {
                    id: rr
                    required property var modelData
                    readonly property var s: modelData
                    width: recentList.width
                    implicitHeight: 58
                    radius: Theme.r4
                    color: rrHov.hovered ? Theme.surfaceHover : "transparent"
                    border.color: rrHov.hovered ? Theme.border : "transparent"
                    HoverHandler { id: rrHov }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 10
                        spacing: 12
                        EngineMark { engine: rr.s.engine; size: 26 }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Text {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: Math.ceil(implicitWidth)
                                    text: rr.s.title || rr.s.firstPrompt || "Untitled session"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    font.weight: Font.Medium
                                    elide: Text.ElideRight
                                }
                                Badge { visible: rr.s.live === true && rr.s.inApp !== true; text: "Running in terminal"; tint: Theme.busy }
                                Badge { visible: rr.s.inApp === true; text: "In Orchestrator"; tint: Theme.accent }
                                Item { Layout.fillWidth: true }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: [App.shortenPath(rr.s.cwd || ""), Fmt.ago(rr.s.updatedAt), Fmt.bytes(rr.s.sizeBytes),
                                       rr.s.entrypoint && rr.s.entrypoint !== "cli" ? rr.s.entrypoint : ""].filter(x => x).join("  ·  ")
                                color: Theme.textFaint
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                        Btn {
                            small: true
                            iconName: rr.s.inApp === true ? "arrow-right" : "rotate-ccw"
                            text: rr.s.inApp === true ? "Open" : "Resume"
                            opacity: rrHov.hovered ? 1 : 0.85
                            tipText: rr.s.live === true && rr.s.inApp !== true ? "Still running in a terminal — resuming forks a second copy" : ""
                            onClicked: rr.s.inApp === true ? dlg.openInApp(rr.s) : dlg.grab(rr.s, "resume")
                        }
                    }
                }
                EmptyState {
                    visible: recentList.count === 0
                    anchors.centerIn: parent
                    iconName: "history"
                    title: dlg.query !== "" ? "No matches" : "No recent sessions"
                    body: dlg.query !== "" ? "Try a different search." : "Sessions you've run with claude or cmd will be listed here."
                }
            }
        }
    }
}
