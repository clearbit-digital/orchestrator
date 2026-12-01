import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// The last chance to stop "power off when finished": opens when the countdown starts and closes
// by itself if work starts again (the countdown is postponed) or it's cancelled.
ModalDialog {
    id: dlg
    readonly property var pw: App.power
    readonly property string what: pw.action === "poweroff" ? "Powering off" : pw.action === "hibernate" ? "Hibernating"
                                   : pw.action === "suspend" ? "Suspending" : "Quitting"
    title: what + " in " + pw.secondsLeft + " s"
    subtitle: pw.scopeAgentId !== "" ? pw.scopeName + " has finished." : "All agents have finished."
    iconName: "power"
    iconTint: Theme.warning
    width: 480
    closePolicy: Popup.NoAutoClose

    Connections {
        target: App.power
        function onCountdownStarted() { dlg.open() }
        function onChanged() { if (dlg.opened && App.power.phase !== "countdown") dlg.close() }
    }

    Item {
        Layout.fillWidth: true
        implicitHeight: 8
        Rectangle { anchors.fill: parent; radius: Theme.rad(4); color: Theme.surfaceActive }
        Rectangle {
            width: parent.width * Math.max(0, Math.min(1, dlg.pw.secondsLeft / Math.max(1, dlg.pw.countdownSeconds)))
            height: parent.height
            radius: Theme.rad(4)
            color: Theme.warning
            Behavior on width { NumberAnimation { duration: 900 } }
        }
    }
    Text {
        Layout.fillWidth: true
        text: dlg.pw.action === "poweroff"
              ? "The app saves everything and closes, then the computer powers off. Next time, \"Resume all\" brings every agent back where it was."
              : dlg.pw.action === "quit" ? "The app saves everything and closes. Next time, \"Resume all\" brings every agent back where it was."
              : "Everything is saved first; the app keeps running and agents carry on when the computer wakes."
        color: Theme.textSecondary
        font.pixelSize: 13
        wrapMode: Text.Wrap
        lineHeight: 1.2
    }

    footerItems: [
        Btn {
            text: "Cancel"
            iconName: "x"
            onClicked: { App.power.disarm(); dlg.close(); Store.toast("Power off cancelled", "", "", "info") }
        },
        Btn {
            variant: "danger"
            iconName: "power"
            text: dlg.pw.action === "poweroff" ? "Power off now" : dlg.pw.action === "hibernate" ? "Hibernate now"
                  : dlg.pw.action === "suspend" ? "Suspend now" : "Quit now"
            onClicked: App.power.executeNow()
        }
    ]
}
