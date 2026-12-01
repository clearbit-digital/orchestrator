import QtQuick
import QtQuick.Layouts
import Orchestrator

ColumnLayout {
    id: cs
    readonly property var u: App.cursorUsage ? (App.cursorUsage.usage || ({})) : ({})
    readonly property bool hasData: u.autoPercent !== undefined || u.apiPercent !== undefined
    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: 14
        Layout.bottomMargin: 10
        spacing: 8
        EngineMark { engine: "cursor"; size: 22 }
        Text {
            Layout.fillWidth: true
            text: "Cursor Agent"
            color: Theme.text
            font.pixelSize: 14
            font.weight: Font.DemiBold
        }
        Badge {
            visible: (cs.u.plan || "") !== ""
            text: (cs.u.plan || "") + (cs.u.planStatus && cs.u.planStatus !== "active" ? " · " + cs.u.planStatus : "")
            tint: Theme.cursor
        }
        Item {
            implicitWidth: 24
            implicitHeight: 24
            Spinner {
                anchors.centerIn: parent
                visible: App.cursorUsage && App.cursorUsage.refreshing
                size: 14
            }
            IconBtn {
                anchors.centerIn: parent
                visible: !(App.cursorUsage && App.cursorUsage.refreshing)
                boxSize: 24
                iconSize: 14
                iconName: "refresh"
                tip: "Refresh Cursor Agent usage"
                onClicked: App.cursorUsage.refresh()
            }
        }
    }

    Text {
        visible: cs.u.limited === true && (cs.u.message || "") !== ""
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 14
        Layout.bottomMargin: 12
        text: cs.u.message || ""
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
        text: App.cursorUsage && App.cursorUsage.refreshing ? "Reading Cursor usage…"
              : App.cursorAvailable ? "Not read yet. Refresh to check your plan."
              : "Cursor Agent isn't installed."
        color: Theme.textMuted
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    Repeater {
        model: !cs.hasData ? [] : [
            { label: "Cursor models", percent: cs.u.autoPercent, note: "Auto and Composer", right: Store.resetCountdown(cs.u.resetsAt) },
            { label: "Other models", percent: cs.u.apiPercent, note: "Claude, GPT, Gemini…", right: "" }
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
                    color: row.f > 0.9 ? Theme.danger : row.f > 0.7 ? Theme.warning : Theme.cursor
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
        text: "From Cursor · updated " + Fmt.ago(cs.u.updatedAt)
        color: Theme.textFaint
        font.pixelSize: 11
    }
}
