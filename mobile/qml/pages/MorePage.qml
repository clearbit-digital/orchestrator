import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Everything that isn't a tab: connection, usage, goals, backlogs, library, settings.
Item {
    id: page
    readonly property int activeGoals: (Store.rev, Store.goals.filter(g => g.status === "active").length)
    readonly property color linkColor: Link.demo ? Theme.textMuted : Link.connected ? Theme.success : Theme.warning
    readonly property int runningBacklogs: (Store.rev, Store.backlogs.filter(b => b.status === "running").length)

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        TopBar { Layout.fillWidth: true; title: "More"; divider: !flick.atYBeginning }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentHeight: col.implicitHeight + Theme.s6
            boundsBehavior: Theme.flickBounds
            flickDeceleration: Theme.flickDeceleration
            maximumFlickVelocity: Theme.maximumFlickVelocity
            synchronousDrag: true
            clip: true
            ColumnLayout {
                id: col
                x: (flick.width - width) / 2
                width: Math.min(flick.width, Theme.contentMax)
                spacing: 0

                // server connection
                Card {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4
                    Layout.rightMargin: Theme.s4
                    Layout.topMargin: Theme.s2
                    implicitHeight: 72
                    Pressable { anchors.fill: parent; radius: parent.radius; onClicked: Nav.openPage("connect") }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s4
                        anchors.rightMargin: Theme.s4
                        spacing: Theme.s3
                        Rectangle {
                            implicitWidth: 40; implicitHeight: 40; radius: 12
                            color: Theme.alpha(page.linkColor, 0.14)
                            Icon { anchors.centerIn: parent; name: "server"; size: 20; color: page.linkColor }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                Layout.fillWidth: true
                                text: Link.demo ? "Sample data" : (Link.connected ? "Connected to " : "Not connected to ") + Link.serverName
                                color: Theme.text
                                font.pixelSize: Theme.fsBody
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: Link.demo ? "Tap to connect to your computer"
                                    : Link.connected ? (Link.latencyMs > 0 ? Link.latencyMs + " ms · " : "") + Link.host + ":" + Link.port
                                    : (Link.message || "Reconnecting…")
                                color: Theme.textMuted
                                font.pixelSize: Theme.fsSmall
                                elide: Text.ElideRight
                            }
                        }
                        Icon { name: "chevron-right"; size: 18; color: Theme.textFaint }
                    }
                }

                UsageCard {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4
                    Layout.rightMargin: Theme.s4
                    Layout.topMargin: Theme.s3
                }

                SectionLabel { Layout.fillWidth: true; Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4; Layout.topMargin: Theme.s3; text: "Work" }
                ListRow { icon: "target"; iconColor: Theme.warning; title: "Goals"; subtitle: page.activeGoals + " active"; onClicked: Nav.openPage("goals") }
                ListRow { icon: "list-checks"; iconColor: Theme.info; title: "Backlogs"; subtitle: page.runningBacklogs + " running · " + Store.backlogs.length + " total"; onClicked: Nav.openPage("backlogs") }
                ListRow { icon: "workflow"; iconColor: "#e879c6"; title: "Workflows"; subtitle: Store.workflows.length + " saved · how orchestrators split work"; onClicked: Nav.openPage("workflows") }

                SectionLabel { Layout.fillWidth: true; Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4; Layout.topMargin: Theme.s2; text: "Library" }
                ListRow { icon: "graduation-cap"; iconColor: Theme.cmd; title: "Experts"; subtitle: Store.experts.length + " · preprompts + skills for agents"; onClicked: Nav.openPage("experts") }
                ListRow { icon: "package"; iconColor: Theme.cc; title: "Products"; subtitle: Store.products.length + " · website, backend, apps"; onClicked: Nav.openPage("products") }
                ListRow { icon: "images"; iconColor: Theme.info; title: "Screenshots"; subtitle: "Saved by agents, on the computer"; onClicked: Nav.openPage("screenshots") }

                SectionLabel { Layout.fillWidth: true; Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4; Layout.topMargin: Theme.s2; text: "Sessions" }
                ListRow { icon: "hand"; iconColor: Theme.textSecondary; title: "Grab a terminal session"; subtitle: "Take over or fork a running session"; onClicked: Nav.openPage("grab") }
                ListRow { icon: "history"; iconColor: Theme.textSecondary; title: "Recent sessions"; subtitle: "Resume an earlier conversation"; onClicked: Nav.openPage("recent") }

                SectionLabel { Layout.fillWidth: true; Layout.leftMargin: Theme.s4; Layout.rightMargin: Theme.s4; Layout.topMargin: Theme.s2; text: "App" }
                ListRow { icon: "sparkles"; iconColor: Theme.accent; title: "Ask Orchestrator"; subtitle: "Help with any feature"; onClicked: Nav.openPage("helper") }
                ListRow { icon: "power"; iconColor: Theme.danger; title: "Power off when finished"; subtitle: "Shut the computer down after the agents finish"; onClicked: Nav.openSheet("power") }
                ListRow { icon: "settings"; iconColor: Theme.textSecondary; title: "Settings"; onClicked: Nav.openPage("settings") }
            }
        }
    }
}
