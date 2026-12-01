import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Claude 5 h / weekly and Command Code monthly usage bars.
Card {
    id: u
    property bool tappable: true
    readonly property var usage: Store.usage
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    Pressable { anchors.fill: parent; radius: parent.radius; enabled: u.tappable; onClicked: Nav.openSheet("usage") }

    component UsageLine: ColumnLayout {
        id: line
        property string label
        property real used
        property real projected
        property string detail
        property color tint: Theme.cc
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            Text { elide: Text.ElideRight; text: line.label; color: Theme.textSecondary; font.pixelSize: Theme.fsSmall; Layout.fillWidth: true }
            Text { text: Fmt.pct(line.used); color: Theme.text; font.pixelSize: Theme.fsSmall; font.weight: Font.DemiBold }
            Text { text: line.detail; color: Theme.textFaint; font.pixelSize: Theme.fsCaption }
        }
        Bar { Layout.fillWidth: true; value: line.used; projected: line.projected; color: line.tint }
    }

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Icon { name: "gauge"; size: 18; color: Theme.textMuted }
            Text { text: "Usage"; color: Theme.text; font.pixelSize: Theme.fsBody; font.weight: Font.DemiBold; Layout.fillWidth: true }
            Badge {
                visible: u.usage.status === "ok" || u.usage.status === "use" || u.usage.status === "conserve"
                text: u.usage.status === "use" ? "Use it" : u.usage.status === "conserve" ? "Conserve" : "On track"
                tint: u.usage.status === "conserve" ? Theme.warning : Theme.success
            }
        }
        UsageLine { Layout.fillWidth: true; visible: u.usage.hasClaude !== false; label: "Claude · 5 hours"; used: u.usage.fiveHour.used; projected: u.usage.fiveHour.projected; detail: "resets " + u.usage.fiveHour.resets }
        UsageLine { Layout.fillWidth: true; visible: u.usage.hasClaude !== false; label: "Claude · week"; used: u.usage.sevenDay.used; projected: u.usage.sevenDay.projected; detail: u.usage.sevenDay.resets }
        // at the 5-hour limit: continue at lower priority (uses the weekly limit; some plans only)
        RowLayout {
            visible: u.usage.sessionLimited === true || u.usage.lowPriority === true
            Layout.fillWidth: true
            spacing: Theme.s2
            Text {
                Layout.fillWidth: true
                text: u.usage.lowPriority ? "Lower priority until " + u.usage.lowPriorityUntil
                                          : "5-hour limit reached · resets " + u.usage.limitResets
                color: u.usage.lowPriority ? Theme.accent : Theme.warning
                font.pixelSize: Theme.fsSmall
                wrapMode: Text.Wrap
            }
            Btn {
                compact: true
                variant: "outlined"
                text: u.usage.lowPriority ? "Stop" : "Lower priority"
                onClicked: Store.setClaudeLowPriority(!u.usage.lowPriority)
            }
        }
        UsageLine { Layout.fillWidth: true; visible: u.usage.hasCmd !== false; label: "Command Code · month"; used: u.usage.cmd.used; tint: Theme.cmd; detail: u.usage.cmd.renewsIn + " days left" }
        Text {
            Layout.fillWidth: true
            visible: u.usage.hasClaude === false && u.usage.hasCmd === false
            text: "No usage reported yet: it shows up once an agent has run."
            color: Theme.textMuted
            font.pixelSize: Theme.fsSmall
            wrapMode: Text.Wrap
        }
    }
}
