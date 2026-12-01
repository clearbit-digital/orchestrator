import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

SubPage {
    id: page
    title: "Settings"

    property string tab: "server"

    component ToggleRow: Item {
        id: tr
        property string title
        property string subtitle
        property bool checked: true
        signal toggled(bool checked)
        Layout.fillWidth: true
        implicitHeight: subtitle !== "" ? 68 : 56
        Pressable { anchors.fill: parent; onClicked: tog.toggle() }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.s4
            anchors.rightMargin: Theme.s4
            spacing: Theme.s4
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text { elide: Text.ElideRight; text: tr.title; color: Theme.text; font.pixelSize: Theme.fsBody; Layout.fillWidth: true }
                Text { visible: tr.subtitle !== ""; text: tr.subtitle; color: Theme.textMuted; font.pixelSize: Theme.fsSmall; Layout.fillWidth: true; wrapMode: Text.Wrap }
            }
            Toggle { id: tog; checked: tr.checked; onToggled: (c) => tr.toggled(c) }
        }
    }
    // A switch for a setting kept on the computer (the same one as in the desktop's Settings).
    component SettingToggle: ToggleRow {
        property string key
        property bool def: true
        checked: (Store.settingsRev, !!Store.setting(key, def))
        onToggled: (c) => Store.setSetting(key, c)
    }

    Segmented {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s4
        Layout.rightMargin: Theme.s4
        Layout.topMargin: Theme.s2
        model: [
            { value: "server", label: "Server" },
            { value: "computer", label: "On the computer" },
            { value: "about", label: "About" }
        ]
        value: page.tab
        onPicked: (v) => page.tab = v
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: page.tab === "server"
        ListRow {
            icon: "server"
            iconColor: Link.demo ? Theme.textMuted : Link.connected ? Theme.success : Theme.warning
            title: Link.demo ? "Sample data" : Link.paired ? Link.serverName : "Not paired"
            subtitle: Link.demo ? "Not connected to a computer"
                    : Link.connected ? "Connected" + (Link.latencyMs > 0 ? " · " + Link.latencyMs + " ms" : "")
                    : Link.message !== "" ? Link.message : "Not connected"
            onClicked: Nav.openPage("connect")
        }
        ListRow { icon: "plus"; iconColor: Theme.accent; title: "Connect to another computer"; subtitle: "Address and 6-digit PIN"; onClicked: Nav.openPage("connect") }
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: page.tab === "computer"
        SettingToggle { title: "Lower priority at the 5-hour limit"; subtitle: "Keep Claude agents going at lower priority when the limit is reached"; key: "claude/autoLowPriority"; def: true }
        SettingToggle { title: "Resume agents on start"; subtitle: "When the app opens, pick up the agents from last time"; key: "session/autoResume"; def: false }
        SettingToggle { title: "Clean up after merging"; subtitle: "Remove an agent's branch and worktree once merged"; key: "worktrees/autoCleanup"; def: true }
        SettingToggle { title: "Desktop notifications"; subtitle: "System notifications on the computer when the app is in the background"; key: "notifications/desktop"; def: true }
        ListRow { icon: "shield-check"; iconColor: Theme.info; title: "Approvals"; subtitle: "What agents may change without asking"; onClicked: Nav.openPage("approvals") }
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: page.tab === "about"
        ListRow { icon: "info"; title: "Orchestrator for Android"; subtitle: Link.demo ? "Showing sample data · nothing is sent" : "Mirrors Orchestrator on your computer"; chevron: false }
    }
}
