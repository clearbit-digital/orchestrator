import QtQuick
import QtQuick.Layouts
import Orchestrator

// "Welcome back": the agents from the last time the app ran, with one button to resume them all,
// each in its own saved session (App.resumeAll). Hidden once they're resumed or dismissed.
Rectangle {
    id: rb
    readonly property var ls: App.lastSession || ({})
    readonly property int count: ls.count || 0
    readonly property int working: ls.working || 0
    readonly property int goals: ls.goals || 0
    readonly property int items: ls.backlogItems || 0
    property bool compact: false     // sidebar: shorter text
    readonly property bool shown: count > 0 && !ls.dismissed
    visible: shown

    implicitHeight: col.implicitHeight + 20
    radius: Theme.r4
    color: Theme.alpha(Theme.accent, 0.08)
    border.color: Theme.alpha(Theme.accent, 0.35)

    function detail() {
        const parts = []
        if (working > 0) parts.push(working === 1 ? (count === 1 ? "It was working and will continue" : "1 was working and will continue")
                                                   : working + " were working and will continue")
        if (goals > 0) parts.push(Fmt.plural(goals, "goal") + " will carry on")
        if (items > 0) parts.push(Fmt.plural(items, "backlog item") + " will continue")
        return parts.length > 0 ? parts.join(" · ") : "All were idle; they'll wait for you"
    }

    ColumnLayout {
        id: col
        x: 12
        y: 10
        width: parent.width - 24
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Icon { name: "history"; size: 15; color: Theme.accent }
            Text {
                Layout.fillWidth: true
                text: Fmt.plural(rb.count, "agent") + " from last time"
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            IconBtn {
                boxSize: 22
                iconSize: 13
                iconName: "x"
                tip: "Dismiss (they stay in the sidebar; resume any of them later)"
                onClicked: App.dismissLastSession()
            }
        }
        Text {
            Layout.fillWidth: true
            text: rb.detail() + (rb.compact ? "" : ". Each resumes its own saved session, so nothing is re-sent or summarised.")
            color: Theme.textSecondary
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.15
        }
        Text {
            visible: !rb.compact && (rb.ls.names || []).length > 0
            Layout.fillWidth: true
            text: (rb.ls.names || []).slice(0, 6).join(", ") + ((rb.ls.names || []).length > 6 ? " +" + ((rb.ls.names || []).length - 6) : "")
            color: Theme.textMuted
            font.pixelSize: 12
            elide: Text.ElideRight
        }
        Btn {
            Layout.fillWidth: rb.compact
            variant: "primary"
            small: true
            iconName: "play"
            text: "Resume all"
            onClicked: App.resumeAll()
        }
    }
}
