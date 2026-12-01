import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Screens that exist on the desktop but aren't designed for the phone yet.
SubPage {
    id: page
    property string icon: "layout-grid"
    property string body: "Coming to the phone soon. Use the desktop app for this for now."

    EmptyState {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6 * 2
        Layout.rightMargin: Theme.s6 * 2
        Layout.topMargin: 120
        icon: page.icon
        iconColor: Theme.accent
        title: page.title
        body: page.body
    }
}
