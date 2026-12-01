import QtQuick
import QtQuick.Layouts
import Orchestrator

// An agent asks to change something in the app (expert, workflow, backlog items,
// project context, model settings, screen capture…). Approve / Decline, with
// "Don't ask again for <category>" turning Approve into allowAlways.
Rectangle {
    id: ac
    property var agent: null
    property string requestId
    property string permissionState: "pending"
    property string title: ""          // toolSummary
    property string summary: ""        // the agent's reason
    property var detail: ({})          // toolDetail
    property var meta: ({})
    property bool compact: false       // Mission Control: diff behind a toggle
    property bool showAgent: false

    readonly property bool pending: permissionState === "pending"
    readonly property bool approved: permissionState === "allowed"
    readonly property string categoryLabel: detail && detail.categoryLabel ? detail.categoryLabel : (detail && detail.category ? detail.category : "Change")
    readonly property bool hasDiff: detail && (detail.before !== undefined || detail.after !== undefined)
    readonly property var diffRows: hasDiff ? Ui.diff(String(detail.before || ""), String(detail.after || "")) : []
    readonly property int added: diffRows.filter(r => r.t === "add").length
    readonly property int removed: diffRows.filter(r => r.t === "del").length
    readonly property var items: detail && Array.isArray(detail.items) ? detail.items : []
    readonly property var skills: detail && detail.skills ? (Array.isArray(detail.skills) ? detail.skills : [detail.skills]) : []
    readonly property var facts: {
        const skip = ["category", "categoryLabel", "before", "after", "items", "skills"]
        const out = []
        if (!detail) return out
        for (const k of Object.keys(detail)) {
            if (skip.indexOf(k) >= 0) continue
            const v = detail[k]
            if (v === null || v === undefined || typeof v === "object") continue
            const s = String(v)
            if (s === "") continue
            out.push({ key: k, value: (k === "path" || k === "project" || k === "cwd") ? App.shortenPath(s) : s })
        }
        return out
    }

    property bool dontAsk: false
    property bool declining: false
    property bool showDiff: !compact

    function itemText(it) {
        if (typeof it !== "object") return String(it)
        return it.title || it.text || it.name || it.summary || JSON.stringify(it)
    }
    function approve() {
        if (!agent) return
        agent.respondPermission(requestId, dontAsk ? "allowAlways" : "allow", "")
    }
    function decline(reason) {
        if (!agent) return
        agent.respondPermission(requestId, "deny", reason || "")
        declining = false
    }

    implicitHeight: pending ? col.implicitHeight + 28 : resolvedRow.implicitHeight + 14
    radius: Theme.r5
    color: pending ? Theme.alpha(Theme.accent, 0.05) : "transparent"
    border.color: pending ? Theme.alpha(Theme.accent, 0.42) : "transparent"

    // ---- resolved ---------------------------------------------------------------
    RowLayout {
        id: resolvedRow
        visible: !ac.pending
        y: 7
        width: parent.width
        spacing: 8
        Text {
            text: ac.approved ? "Approved" : "Declined"
            color: ac.approved ? Theme.success : Theme.danger
            font.pixelSize: 13
            font.weight: Font.DemiBold
        }
        Text {
            Layout.fillWidth: true
            text: ac.title + (ac.meta && ac.meta.note ? "  —  " + ac.meta.note : "")
            color: Theme.textSecondary
            font.pixelSize: 13
            elide: Text.ElideRight
        }
        Badge { text: ac.categoryLabel; tint: Theme.textMuted }
    }

    // ---- pending ----------------------------------------------------------------
    ColumnLayout {
        id: col
        visible: ac.pending
        x: 14
        y: 14
        width: parent.width - 28
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: "Approval needed"
                color: Theme.textMuted
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
            Badge { text: ac.categoryLabel; tint: Theme.accent; iconName: "shield-check" }
            Item { Layout.fillWidth: true }
            Row {
                visible: ac.showAgent && ac.agent !== null
                spacing: 6
                EngineMark { engine: ac.agent ? ac.agent.engine : "claude"; role: ac.agent ? ac.agent.role : ""; size: 16; anchors.verticalCenter: parent.verticalCenter }
                Text { width: Math.min(implicitWidth, 220); elide: Text.ElideRight; text: ac.agent ? ac.agent.name : ""; color: Theme.textSecondary; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
            }
            Text {
                visible: !ac.showAgent
                Layout.maximumWidth: 260
                text: ac.agent ? ac.agent.name + " is waiting" : ""
                color: Theme.textFaint
                font.pixelSize: 12
                elide: Text.ElideLeft
            }
        }

        Text {
            Layout.fillWidth: true
            text: ac.title
            color: Theme.text
            font.pixelSize: 14
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }

        Text {
            visible: ac.summary !== ""
            Layout.fillWidth: true
            text: ac.summary
            color: Theme.textSecondary
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        // facts: expert, path, region, project…
        Flow {
            id: factsFlow
            visible: ac.facts.length > 0 || ac.skills.length > 0
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: ac.facts
                delegate: Rectangle {
                    required property var modelData
                    height: 22
                    width: Math.min(factRow.implicitWidth + 14, parent.width)
                    radius: Theme.rad(6)
                    color: Theme.surfaceRaised
                    border.color: Theme.border
                    Row {
                        id: factRow
                        anchors.centerIn: parent
                        spacing: 5
                        Text { id: factKey; text: modelData.key; color: Theme.textFaint; font.pixelSize: 11 }
                        Text { id: factValue; width: Math.min(implicitWidth, factsFlow.width - factKey.implicitWidth - 24); elide: Text.ElideMiddle; text: modelData.value; color: Theme.textSecondary; font.pixelSize: 11; font.family: Theme.fontMono }
                    }
                }
            }
            Repeater {
                model: ac.skills
                delegate: Badge {
                    required property var modelData
                    text: String(modelData)
                    iconName: "graduation-cap"
                    tint: Theme.cmd
                    implicitHeight: 22
                }
            }
        }

        // backlog items
        Rectangle {
            visible: ac.items.length > 0
            Layout.fillWidth: true
            implicitHeight: itemsCol.implicitHeight + 16
            radius: Theme.r3
            color: Theme.bgInset
            border.color: Theme.border
            Column {
                id: itemsCol
                x: 12
                y: 8
                width: parent.width - 24
                spacing: 4
                Repeater {
                    model: ac.items.slice(0, 12)
                    delegate: Row {
                        required property var modelData
                        width: itemsCol.width
                        spacing: 8
                        Icon { name: "plus"; size: 12; color: Theme.success; anchors.top: parent.top; anchors.topMargin: 2 }
                        Text {
                            width: parent.width - 20
                            text: ac.itemText(modelData)
                            color: Theme.textSecondary
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }
                Text {
                    visible: ac.items.length > 12
                    text: "+ " + (ac.items.length - 12) + " more"
                    color: Theme.textFaint
                    font.pixelSize: 11
                }
            }
        }

        // before → after
        ChipButton {
            visible: ac.hasDiff && ac.compact
            Layout.leftMargin: -6
            iconName: ac.showDiff ? "chevron-up" : "chevron-down"
            text: (ac.showDiff ? "Hide changes" : "Show changes") + "  +" + ac.added + " −" + ac.removed
            onClicked: ac.showDiff = !ac.showDiff
        }
        DiffView {
            visible: ac.hasDiff && ac.showDiff
            Layout.fillWidth: true
            before: ac.hasDiff ? String(ac.detail.before || "") : ""
            after: ac.hasDiff ? String(ac.detail.after || "") : ""
            path: ac.detail && (ac.detail.path || ac.detail.expert || ac.detail.workflow || ac.detail.name) ? String(ac.detail.path || ac.detail.expert || ac.detail.workflow || ac.detail.name) : ac.categoryLabel
            maxLines: ac.compact ? 14 : 24
        }

        // actions
        RowLayout {
            visible: !ac.declining
            Layout.fillWidth: true
            Layout.topMargin: 2
            spacing: 8
            Btn {
                variant: "primary"
                iconName: "check"
                text: ac.dontAsk ? "Always approve" : "Approve"
                onClicked: ac.approve()
            }
            Btn {
                variant: "danger"
                iconName: "x"
                text: "Decline"
                onClicked: ac.decline("")
            }
            Btn {
                variant: "ghost"
                text: "Decline with reason…"
                onClicked: { ac.declining = true; reason.forceActiveFocus() }
            }
            Item { Layout.fillWidth: true }
        }
        AppCheck {
            visible: !ac.declining && (ac.meta ? ac.meta.canAlways !== false : true)
            text: "Don't ask again for \u201c" + ac.categoryLabel + "\u201d"
            checked: ac.dontAsk
            onToggled: ac.dontAsk = checked
        }
        RowLayout {
            visible: ac.declining
            Layout.fillWidth: true
            spacing: 8
            Field {
                id: reason
                Layout.fillWidth: true
                placeholderText: "Why not? " + (ac.agent ? ac.agent.name : "The agent") + " sees this."
                onAccepted: ac.decline(text)
                Keys.onEscapePressed: ac.declining = false
            }
            Btn { variant: "danger"; text: "Decline"; onClicked: ac.decline(reason.text) }
            Btn { variant: "ghost"; text: "Cancel"; onClicked: ac.declining = false }
        }
    }
}
