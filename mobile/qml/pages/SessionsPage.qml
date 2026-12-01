import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Claude / Command Code sessions on the computer: running in a terminal now (take over or fork them
// into the app) or saved earlier (resume them).
SubPage {
    id: page
    property string mode: "live"           // live | recent
    property bool busy: false
    readonly property var sessions: (Store.rev, mode === "live" ? Store.liveSessions : Store.recentSessions)

    title: mode === "live" ? "Grab a session" : "Recent sessions"
    subtitle: Fmt.plural(sessions.length, "session")
    Component.onCompleted: Store.refreshSessions()

    function open(session, how) {
        if (busy) return
        if (session.demo || !Store.live) { Nav.snack("These are sample sessions: there's nothing real to open"); return }
        busy = true
        const a = Store.grabSession(session, how)
        busy = false
        if (a) Nav.openAgent(a.id)
    }
    function title_(s) { return s.title || s.firstPrompt || s.name || "Untitled session" }

    Segmented {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s4
        Layout.rightMargin: Theme.s4
        Layout.topMargin: Theme.s2
        value: page.mode
        model: [{ value: "live", label: "Running now · " + Store.liveSessions.length },
                { value: "recent", label: "Recent · " + Store.recentSessions.length }]
        onPicked: v => page.mode = v
    }

    EmptyState {
        visible: page.sessions.length === 0
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6 * 2
        Layout.rightMargin: Theme.s6 * 2
        Layout.topMargin: 80
        icon: page.mode === "live" ? "hand" : "history"
        iconColor: Theme.accent
        title: page.mode === "live" ? "Nothing running" : "No saved sessions"
        body: page.mode === "live" ? "Sessions you start in a terminal on the computer show up here."
                                   : "Sessions you've had in a terminal on the computer show up here."
    }

    Repeater {
        model: page.sessions
        Card {
            id: card
            required property var modelData
            readonly property bool live: page.mode === "live"
            readonly property var running: live ? null : Store.agentForSession(modelData.sessionId)
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s4
            Layout.rightMargin: Theme.s4
            Layout.topMargin: Theme.s3
            implicitHeight: scol.implicitHeight + 2 * Theme.s4

            ColumnLayout {
                id: scol
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.s2
                Text {
                    Layout.fillWidth: true
                    text: page.title_(card.modelData)
                    color: Theme.text
                    font.pixelSize: Theme.fsBody
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Chip { icon: Icons.engine(card.modelData.engine); text: Theme.engineName(card.modelData.engine) }
                    Chip { icon: "folder"; text: Store.projectName(card.modelData.cwd || "") }
                    Chip { visible: card.live && !!card.modelData.terminal; icon: "terminal"; text: card.modelData.terminal || "" }
                    Chip { visible: card.live; icon: "activity"; text: card.modelData.status === "busy" ? "Working" : card.modelData.status === "idle" ? "Idle" : "Running" }
                    Chip { visible: !card.live && !!card.modelData.updatedAt; icon: "clock"; text: Fmt.ago(new Date(card.modelData.updatedAt)) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.s1
                    spacing: Theme.s2
                    Btn {
                        visible: card.live
                        text: "Take over"
                        icon: "hand"
                        compact: true
                        enabled: !page.busy
                        onClicked: page.open(card.modelData, "takeover")
                    }
                    Btn {
                        visible: card.live
                        text: "Fork"
                        icon: "git-branch"
                        variant: "tonal"
                        compact: true
                        enabled: !page.busy
                        onClicked: page.open(card.modelData, "fork")
                    }
                    Btn {
                        visible: !card.live
                        text: card.running ? "Open" : "Resume"
                        icon: card.running ? "message-square" : "history"
                        compact: true
                        enabled: !page.busy
                        onClicked: card.running ? Nav.openAgent(card.running.id) : page.open(card.modelData, "resume")
                    }
                    Item { Layout.fillWidth: true }
                }
            }
        }
    }
}
