import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

Sheet {
    id: s
    property var data: ({})
    property string action: "poweroff"
    title: "Power off when finished"
    subtitle: "Waits until no agent is working, no goal is active and no backlog runs, then counts down 60 s."

    Repeater {
        // what the computer can do (the server knows)
        model: [{ v: "poweroff", l: "Power off", i: "power" }, { v: "suspend", l: "Suspend", i: "pause" }, { v: "quit", l: "Just quit the app", i: "x-circle" }]
               .filter(o => !Store.app || !Store.app.power || Store.app.power.capabilities[o.v] !== false)
        SheetOption {
            required property var modelData
            icon: modelData.i
            text: modelData.l
            selected: s.action === modelData.v
            onClicked: s.action = modelData.v
        }
    }
    footer: Btn {
        Layout.fillWidth: true
        text: "Arm"
        icon: "power"
        variant: "danger"
        onClicked: {
            s.close()
            const what = s.action === "poweroff" ? "power off" : s.action
            const power = Store.app ? Store.app.power : null
            if (power) power.arm({ action: s.action })
            Nav.snack("Will " + what + " when the agents finish", "Cancel", () => {
                if (power) power.disarm()
                Nav.snack("Cancelled")
            })
        }
    }
}
