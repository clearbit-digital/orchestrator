pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// "Power off when finished": choose what happens (power off / hibernate / suspend / quit the app)
// and arm it; once armed, shows what it's still waiting for, with Cancel.   App.power
Popup {
    id: pp
    width: 320
    padding: 0
    focus: true
    scale: Store.uiScale
    transformOrigin: Popup.BottomLeft
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    readonly property var pw: App.power
    readonly property var caps: pw.capabilities || ({})
    property string action: "poweroff"
    property bool ignoreWaiting: false

    readonly property var actions: [
        { value: "poweroff", label: "Power off", ok: caps.poweroff === true },
        { value: "hibernate", label: "Hibernate", ok: caps.hibernate === true },
        { value: "suspend", label: "Suspend", ok: caps.suspend === true },
        { value: "quit", label: "Quit app", ok: true }
    ].filter(a => a.ok)

    function actionLabel(a) {
        return a === "poweroff" ? "Power off" : a === "hibernate" ? "Hibernate" : a === "suspend" ? "Suspend" : "Quit the app"
    }
    function phaseText() {
        switch (pw.phase) {
        case "watching": {
            const n = (pw.blockers || []).length
            return n === 0 ? "Checking…" : "Waiting for " + Fmt.plural(n, "thing") + " to finish"
        }
        case "settling": return "Everything is finished — making sure it stays that way…"
        case "countdown": return actionLabel(pw.action) + " in " + pw.secondsLeft + " s"
        case "executing": return actionLabel(pw.action) + "…"
        default: return ""
        }
    }

    onAboutToShow: {
        const o = pw.lastOptions()
        action = actions.some(a => a.value === o.action) ? o.action : (actions.length > 0 ? actions[0].value : "quit")
        ignoreWaiting = o.ignoreWaiting === true
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.98; to: Store.uiScale; duration: 130; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }

    background: Rectangle {
        color: Theme.surfaceRaised
        radius: Theme.r4
        border.color: Theme.borderStrong
        Shadow { radius: Theme.r4; layers: 6; strength: 0.07; offsetY: 6 }
    }

    contentItem: ColumnLayout {
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.topMargin: 14
            spacing: 8
            Icon { name: "power"; size: 16; color: pp.pw.armed ? Theme.warning : Theme.textMuted }
            Text {
                Layout.fillWidth: true
                text: pp.pw.armed ? (pp.pw.scopeAgentId !== "" ? pp.actionLabel(pp.pw.action) + " when " + pp.pw.scopeName + " finishes"
                                                               : pp.actionLabel(pp.pw.action) + " when finished")
                                  : "Power off when finished"
                color: Theme.text
                font.pixelSize: 14
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
        }

        // ---- not armed: options -------------------------------------------------------
        Text {
            visible: !pp.pw.armed
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            text: "When no agent is working any more (no active goals or running backlogs either), a " + pp.pw.countdownSeconds
                  + "-second countdown starts that you can cancel. Everything is saved first, so \"Resume all\" picks up next time."
            color: Theme.textSecondary
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.15
        }
        Segmented {
            visible: !pp.pw.armed
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            options: pp.actions.map(a => ({ value: a.value, label: a.label }))
            value: pp.action
            onActivated: (v) => pp.action = v
        }
        AppCheck {
            visible: !pp.pw.armed
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            text: "Don't wait for agents that need me"
            checked: pp.ignoreWaiting
            onToggled: pp.ignoreWaiting = checked
        }
        Btn {
            visible: !pp.pw.armed
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 14
            variant: "primary"
            iconName: "power"
            text: pp.actionLabel(pp.action) + " when finished"
            onClicked: {
                App.power.arm({ action: pp.action, ignoreWaiting: pp.ignoreWaiting })
                Store.toast(pp.actionLabel(pp.action) + " when finished", "You'll get a " + pp.pw.countdownSeconds + " s countdown first.", "", "info")
            }
        }

        // ---- armed: status ----------------------------------------------------------------
        Text {
            visible: pp.pw.armed
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            text: pp.phaseText()
            color: pp.pw.phase === "countdown" ? Theme.warning : Theme.textSecondary
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
        ColumnLayout {
            visible: pp.pw.armed && (pp.pw.blockers || []).length > 0
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            spacing: 3
            Repeater {
                model: (pp.pw.blockers || []).slice(0, 8)
                delegate: RowLayout {
                    id: br
                    required property var modelData
                    readonly property bool waiting: modelData.kind === "waiting"
                    readonly property bool ignored: waiting && pp.pw.ignoreWaiting
                    Layout.fillWidth: true
                    spacing: 6
                    StatusDot { status: br.waiting ? "waiting" : br.modelData.kind === "queued" ? "queued" : "busy"; size: 6 }
                    Text {
                        Layout.fillWidth: true
                        text: br.modelData.name
                        color: br.ignored ? Theme.textFaint : Theme.text
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Text {
                        text: br.ignored ? "needs you · not waiting" : br.waiting ? "needs you" : br.modelData.kind === "queued" ? "queued" : "working"
                        color: br.waiting && !br.ignored ? Theme.warning : Theme.textFaint
                        font.pixelSize: 11
                    }
                }
            }
            Text {
                visible: (pp.pw.blockers || []).length > 8
                text: "+" + ((pp.pw.blockers || []).length - 8) + " more"
                color: Theme.textFaint
                font.pixelSize: 11
            }
        }
        RowLayout {
            visible: pp.pw.armed
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 14
            spacing: 8
            Btn {
                Layout.fillWidth: true
                text: "Cancel"
                iconName: "x"
                onClicked: { App.power.disarm(); Store.toast("Power off cancelled", "", "", "info") }
            }
            Btn {
                Layout.fillWidth: true
                variant: "danger"
                iconName: "power"
                text: pp.actionLabel(pp.pw.action) + " now"
                onClicked: App.power.executeNow()
            }
        }
    }
}
