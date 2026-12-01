import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

Sheet {
    id: s
    property var data: ({})
    title: "Usage"
    subtitle: Store.usage.message

    UsageCard {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s4
        Layout.rightMargin: Theme.s4
        tappable: false
    }
    GridLayout {
        Layout.fillWidth: true
        Layout.margins: Theme.s4
        columns: 2
        columnSpacing: Theme.s2
        rowSpacing: Theme.s2
        StatTile { Layout.fillWidth: true; Layout.preferredWidth: 1; icon: "coins"; label: "Spend today"; value: Fmt.money(Store.usage.spendToday) }
        StatTile { Layout.fillWidth: true; Layout.preferredWidth: 1; icon: "cpu"; label: "Tokens today"; value: Fmt.tokens(Store.usage.tokensToday) }
        StatTile { Layout.fillWidth: true; Layout.preferredWidth: 1; icon: "glyph-cmd"; tint: Theme.cmd; label: "CMD requests"; value: Store.usage.cmd.requests }
        StatTile { Layout.fillWidth: true; Layout.preferredWidth: 1; icon: "calendar"; label: "CMD renews in"; value: Store.usage.cmd.renewsIn + " d" }
    }
}
