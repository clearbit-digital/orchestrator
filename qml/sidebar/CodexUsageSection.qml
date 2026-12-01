import QtQuick
import QtQuick.Layouts
import Orchestrator

ColumnLayout {
    id: cs
    readonly property var u: App.codexUsage || ({})
    readonly property bool hasData: u.primary !== undefined || u.secondary !== undefined
    spacing: 0

    function windowLabel(mins, fallback) {
        const m = Number(mins) || 0
        if (m <= 0) return fallback
        if (m % 1440 === 0) return m === 10080 ? "Weekly limit" : (m / 1440) + "-day limit"
        if (m % 60 === 0) return (m / 60) + "-hour limit"
        return m + "-minute limit"
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: 14
        Layout.bottomMargin: 10
        spacing: 8
        EngineMark { engine: "codex"; size: 22 }
        Text {
            Layout.fillWidth: true
            text: "Codex"
            color: Theme.text
            font.pixelSize: 14
            font.weight: Font.DemiBold
        }
        Badge {
            visible: (cs.u.plan || "") !== ""
            text: String(cs.u.plan || "").charAt(0).toUpperCase() + String(cs.u.plan || "").slice(1)
            tint: Theme.codex
        }
    }

    Text {
        visible: cs.u.limited === true
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 12
        text: "A Codex limit is reached"
        color: Theme.warning
        font.pixelSize: 13
        font.weight: Font.DemiBold
        wrapMode: Text.Wrap
    }

    Text {
        visible: !cs.hasData
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 12
        text: "Shown once a Codex agent has started."
        color: Theme.textMuted
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    Repeater {
        model: !cs.hasData ? [] : [
            { label: cs.windowLabel(cs.u.primaryMins, "5-hour limit"), percent: cs.u.primary, resets: cs.u.primaryResetsAt },
            { label: cs.windowLabel(cs.u.secondaryMins, "Weekly limit"), percent: cs.u.secondary, resets: cs.u.secondaryResetsAt }
        ].filter(x => x.percent !== undefined)
        delegate: ColumnLayout {
            id: row
            required property var modelData
            readonly property real f: Math.max(0, Math.min(1, (Number(modelData.percent) || 0) / 100))
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 10
            spacing: 5
            RowLayout {
                Layout.fillWidth: true
                Text { text: row.modelData.label; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                Item { Layout.fillWidth: true }
                Text {
                    text: Math.round(row.f * 100) + "% used"
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.family: Theme.fontMono
                }
            }
            Item {
                Layout.fillWidth: true
                implicitHeight: 8
                Rectangle { anchors.fill: parent; radius: Theme.rad(4); color: Theme.surfaceActive }
                Rectangle {
                    width: Math.max(4, parent.width * row.f)
                    height: parent.height
                    radius: Theme.rad(4)
                    color: row.f > 0.9 ? Theme.danger : row.f > 0.7 ? Theme.warning : Theme.codex
                }
            }
            Text {
                visible: Fmt.valid(row.modelData.resets)
                text: "Resets " + Fmt.dateTime(row.modelData.resets)
                color: Theme.textFaint
                font.pixelSize: 12
            }
        }
    }

    Text {
        elide: Text.ElideRight
        visible: cs.hasData && Fmt.valid(cs.u.updatedAt)
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 10
        text: "From Codex · updated " + Fmt.ago(cs.u.updatedAt)
        color: Theme.textFaint
        font.pixelSize: 11
    }
}
