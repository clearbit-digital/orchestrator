import QtQuick
import QtQuick.Layouts
import Orchestrator

// Asked when the window is closed: keep the server (and the agents) running in the background, or
// quit Orchestrator altogether. "Don't ask again" stores the answer in ui/closeAction (Settings › General).
ModalDialog {
    id: dlg
    signal keepRunning()
    signal quitAll()

    readonly property int working: App.busyCount + App.waitingCount
    property bool remember: false

    title: "Keep agents running?"
    subtitle: "Orchestrator's server runs your agents. It can carry on in the background after this window closes — open the app again to come back to them."
    iconName: "power"
    width: 460

    onAboutToShow: remember = false

    function choose(keep) {
        if (remember)
            App.setSetting("ui/closeAction", keep ? "keep" : "quit")
        close()
        if (keep) keepRunning()
        else quitAll()
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: infoRow.implicitHeight + 20
        radius: Theme.r4
        color: Theme.surfaceRaised
        border.color: Theme.border
        RowLayout {
            id: infoRow
            x: 12
            y: 10
            width: parent.width - 24
            spacing: 10
            StatusDot { Layout.alignment: Qt.AlignTop; Layout.topMargin: 4; status: dlg.working > 0 ? "busy" : "idle" }
            Text {
                Layout.fillWidth: true
                text: dlg.working > 0
                      ? Fmt.plural(dlg.working, "agent") + (dlg.working === 1 ? " is" : " are") + " working right now. Quitting stops "
                        + (dlg.working === 1 ? "it" : "them") + " — \"Resume all\" picks up where they left off next time."
                      : "No agent is working right now. Quitting stops the server; \"Resume all\" brings your agents back next time."
                color: Theme.textSecondary
                font.pixelSize: 13
                wrapMode: Text.Wrap
                lineHeight: 1.2
            }
        }
    }

    AppCheck {
        text: "Don't ask again (change it in Settings › General)"
        checked: dlg.remember
        onToggled: dlg.remember = checked
    }

    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            iconName: "power"
            text: "Quit Orchestrator"
            tipText: "Stop every agent and the server"
            onClicked: dlg.choose(false)
        },
        Btn {
            id: keepBtn
            variant: "primary"
            iconName: "check"
            text: "Keep running"
            tipText: "Close the window; the agents carry on"
            onClicked: dlg.choose(true)
        }
    ]

    Shortcut {
        enabled: dlg.opened
        sequences: ["Return", "Enter"]
        onActivated: dlg.choose(true)
    }
}
