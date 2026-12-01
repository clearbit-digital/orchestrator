import QtQuick
import QtQuick.Layouts
import Orchestrator

// Command Code plan usage (App.cmdUsage): monthly allowance, 5-hour and weekly limits.
// Read from Command Code's own /usage panel in a hidden terminal; refreshes every 30 min.
ColumnLayout {
    id: cs
    readonly property var u: App.cmdUsage ? (App.cmdUsage.usage || ({})) : ({})
    readonly property bool hasData: u.usedPercent !== undefined
    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: 14
        Layout.bottomMargin: 10
        spacing: 8
        EngineMark { engine: "cmd"; size: 22 }
        Text {
            Layout.fillWidth: true
            text: "Command Code"
            color: Theme.text
            font.pixelSize: 14
            font.weight: Font.DemiBold
        }
        Badge {
            visible: (cs.u.plan || "") !== ""
            text: (cs.u.plan || "") + (cs.u.planStatus && cs.u.planStatus !== "active" ? " · " + cs.u.planStatus : "")
            tint: Theme.cmd
        }
        Item {
            implicitWidth: 24
            implicitHeight: 24
            Spinner {
                anchors.centerIn: parent
                visible: App.cmdUsage && App.cmdUsage.refreshing
                size: 14
            }
            IconBtn {
                anchors.centerIn: parent
                visible: !(App.cmdUsage && App.cmdUsage.refreshing)
                boxSize: 24
                iconSize: 14
                iconName: "refresh"
                tip: "Refresh Command Code usage"
                onClicked: App.cmdUsage.refresh()
            }
        }
    }

    Text {
        visible: !cs.hasData
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 12
        text: App.cmdUsage && App.cmdUsage.refreshing ? "Reading usage from Command Code…"
              : App.cmdAvailable ? "Not read yet. Refresh to check your plan."
              : "Command Code isn't installed."
        color: Theme.textMuted
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    Repeater {
        model: !cs.hasData ? [] : [
            { label: "Monthly plan", percent: cs.u.usedPercent,
              note: (cs.u.requestsThisMonth !== undefined ? Number(cs.u.requestsThisMonth).toLocaleString(Qt.locale(), "f", 0) + " requests this month" : ""),
              right: cs.u.daysToRenew !== undefined ? "renews in " + Fmt.plural(cs.u.daysToRenew, "day") : "" },
            { label: "5-hour limit", percent: cs.u.fiveHour ? cs.u.fiveHour.percent : undefined,
              note: "", right: cs.u.fiveHour ? Store.resetCountdown(cs.u.fiveHour.resetsAt) : "" },
            { label: "Weekly limit", percent: cs.u.weekly ? cs.u.weekly.percent : undefined,
              note: "", right: cs.u.weekly ? Store.resetCountdown(cs.u.weekly.resetsAt) : "" }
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
                    color: row.f > 0.9 ? Theme.danger : row.f > 0.7 ? Theme.warning : Theme.cmd
                }
            }
            RowLayout {
                visible: row.modelData.note !== "" || row.modelData.right !== ""
                Layout.fillWidth: true
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: row.modelData.note; color: Theme.textMuted; font.pixelSize: 12 }
                Text { text: row.modelData.right; color: Theme.textFaint; font.pixelSize: 12 }
            }
        }
    }

    Text {
        visible: (cs.u.error || "") !== ""
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 10
        text: "Couldn't refresh: " + (cs.u.error || "")
        color: Theme.warning
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }
    Text {
        elide: Text.ElideRight
        visible: cs.hasData && Fmt.valid(cs.u.updatedAt)
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 10
        text: "From Command Code's /usage · updated " + Fmt.ago(cs.u.updatedAt)
        color: Theme.textFaint
        font.pixelSize: 11
    }
}
