import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Agent facts: status, model, permission mode, usage, context, where it works.
Sheet {
    id: s
    property var data: ({})
    readonly property var agent: (Store.rev, Store.agent(data.agentId || ""))
    title: agent ? agent.name : ""
    subtitle: agent ? Theme.roleLabel(agent.role) + " · " + Theme.engineName(agent.engine) : ""

    component Fact: RowLayout {
        property string label
        property string value
        property color valueColor: Theme.text
        property bool mono: false
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6
        Layout.rightMargin: Theme.s6
        Layout.preferredHeight: 40
        spacing: Theme.s3
        Text { text: parent.label; color: Theme.textMuted; font.pixelSize: Theme.fsLabel; Layout.preferredWidth: 110 }
        Text {
            Layout.fillWidth: true
            text: parent.value
            color: parent.valueColor
            font.pixelSize: Theme.fsLabel
            font.family: parent.mono ? Theme.fontMono : Theme.fontSans
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideMiddle
        }
    }

    // context meter
    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6
        Layout.rightMargin: Theme.s6
        Layout.bottomMargin: Theme.s2
        spacing: 6
        visible: s.agent !== null
        RowLayout {
            Layout.fillWidth: true
            Text { text: "Context"; color: Theme.textMuted; font.pixelSize: Theme.fsLabel; Layout.fillWidth: true }
            Text {
                text: s.agent && s.agent.contextWindow > 0 ? Fmt.tokens(s.agent.contextTokens) + " / " + Fmt.tokens(s.agent.contextWindow) + " · " + Fmt.pct(s.agent.contextTokens / s.agent.contextWindow)
                      : s.agent ? Fmt.tokens(s.agent.contextTokens) : ""
                color: Theme.text
                font.pixelSize: Theme.fsLabel
            }
        }
        Bar { Layout.fillWidth: true; value: s.agent && s.agent.contextWindow > 0 ? s.agent.contextTokens / s.agent.contextWindow : 0; color: Theme.accent }
    }
    Fact { label: "Status"; value: s.agent ? s.agent.statusText : ""; valueColor: Theme.statusColor(s.agent ? s.agent.status : "") }
    Fact { label: "Model"; value: s.agent ? Fmt.shortModel(s.agent.model) + " · " + Theme.effortLabel(s.agent.effort) : "" }
    Fact { label: "Permissions"; value: s.agent ? Theme.permissionModeLabel(s.agent.permissionMode) : ""; valueColor: Theme.permissionModeColor(s.agent ? s.agent.permissionMode : "") }
    Fact { label: "Cost"; value: s.agent ? Fmt.money(s.agent.costUsd) : "" }
    Fact { label: "Tokens"; value: s.agent ? Fmt.tokens(s.agent.inputTokens) + " in · " + Fmt.tokens(s.agent.outputTokens) + " out" : "" }
    Fact { label: "Project"; value: s.agent ? Store.shortPath(Store.pathOf(s.agent)) : ""; mono: true }
    Fact { label: "Branch"; visible: s.agent && s.agent.worktreeBranch !== ""; value: s.agent ? s.agent.worktreeBranch : ""; mono: true }
    Fact { label: "Session"; value: s.agent ? s.agent.sessionId : ""; mono: true; valueColor: Theme.textMuted }
    Text {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6
        Layout.rightMargin: Theme.s6
        Layout.topMargin: Theme.s2
        visible: s.agent && s.agent.summary !== ""
        text: s.agent ? s.agent.summary : ""
        color: Theme.textSecondary
        font.pixelSize: Theme.fsLabel
        wrapMode: Text.Wrap
        lineHeight: 1.2
    }
}
