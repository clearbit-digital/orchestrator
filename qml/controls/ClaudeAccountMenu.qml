import QtQuick
import QtQuick.Controls
import Orchestrator

// Choose a Claude account (Settings → Logins): "Automatic" or one of them, with its usage. `current` is the chosen id
// ("" = automatic); picked(id) when one is chosen.
AppMenu {
    id: m
    property string current: ""
    property string autoHint: "The account in use; moves on when it is limited"
    signal picked(string id)
    implicitWidth: 300

    AppMenuItem {
        text: "Automatic"
        hint: m.autoHint
        checkable: true
        checked: m.current === ""
        onTriggered: m.picked("")
    }
    AppMenuSeparator {}
    Instantiator {
        active: m.showing
        model: App.claudeAccounts.accounts
        delegate: AppMenuItem {
            required property var modelData
            text: modelData.name + (modelData.active ? "  ·  in use" : "")
            hint: Store.claudeAccountUsageText(modelData)
            checkable: true
            checked: m.current === modelData.id
            onTriggered: m.picked(modelData.id)
        }
        onObjectAdded: (i, o) => m.insertItem(i + 2, o)
        onObjectRemoved: (i, o) => m.removeItem(o)
    }
}
