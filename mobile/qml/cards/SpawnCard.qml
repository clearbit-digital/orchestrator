import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// An orchestrator's proposed workers: tick the ones to start, change a model, accept.
Card {
    id: card
    property var agent: null
    property var workers: []
    property date when: new Date()
    property int rev: 0
    readonly property int acceptedCount: { rev; return workers.filter(w => w.accepted).length }
    signal act(string action)

    accentColor: Theme.orch
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s2

        CardHeader {
            agent: card.agent
            action: "Proposes " + Fmt.plural(card.workers.length, "worker") + " — nothing starts until you accept"
            actionColor: Theme.orch
            when: card.when
        }
        Repeater {
            model: card.workers
            Rectangle {
                id: wrow
                required property var modelData
                required property int index
                property bool open: false
                readonly property bool on: (card.rev, modelData.accepted)
                Layout.fillWidth: true
                implicitHeight: wcol.implicitHeight + 20
                radius: Theme.r3
                color: on ? Theme.surfaceRaised : "transparent"
                border.width: 1
                border.color: on ? Theme.border : Theme.borderSoft
                opacity: on ? 1 : 0.6

                Pressable { anchors.fill: parent; radius: parent.radius; onClicked: wrow.open = !wrow.open }
                ColumnLayout {
                    id: wcol
                    x: 12; y: 10
                    width: parent.width - 24
                    spacing: 6
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.s2
                        Rectangle {
                            implicitWidth: 22; implicitHeight: 22; radius: 6
                            color: wrow.on ? Theme.orch : "transparent"
                            border.width: wrow.on ? 0 : 1.5
                            border.color: Theme.textFaint
                            Icon { anchors.centerIn: parent; visible: wrow.on; name: "check"; size: 16; color: "#15161b" }
                            Pressable {
                                anchors.fill: parent; anchors.margins: -12; showState: false
                                onClicked: { Store.toggleWorker(wrow.modelData); card.rev++ }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            elide: Text.ElideRight
                            text: wrow.modelData.name
                            color: Theme.text
                            font.pixelSize: Theme.fsLabel
                            font.weight: Font.DemiBold
                        }
                        Badge { visible: wrow.modelData.tier !== ""; text: wrow.modelData.tier; tint: Theme.tierColor(wrow.modelData.tier) }
                        Item { Layout.fillWidth: true }
                        Icon { name: Icons.engine(wrow.modelData.engine); size: 14; color: Theme.engineColor(wrow.modelData.engine) }
                        Text {
                            text: Fmt.shortModel(wrow.modelData.model)
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fsSmall
                            Layout.maximumWidth: 120
                            elide: Text.ElideRight
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: wrow.modelData.task
                        color: Theme.textMuted
                        font.pixelSize: Theme.fsSmall
                        wrapMode: Text.Wrap
                        maximumLineCount: wrow.open ? 20 : 2
                        elide: Text.ElideRight
                    }
                    ColumnLayout {
                        visible: wrow.open
                        Layout.fillWidth: true
                        spacing: Theme.s2
                        Text {
                            Layout.fillWidth: true
                            text: wrow.modelData.reason
                            color: Theme.textFaint
                            font.pixelSize: Theme.fsSmall
                            font.italic: true
                            wrapMode: Text.Wrap
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Theme.s2
                            Chip {
                                icon: Icons.engine(wrow.modelData.engine)
                                iconColor: Theme.engineColor(wrow.modelData.engine)
                                text: Fmt.shortModel(wrow.modelData.model); chevron: true
                                onClicked: Nav.openSheet("model", { engine: wrow.modelData.engine, value: wrow.modelData.model,
                                                                     onPicked: (v) => { Store.setWorkerModel(wrow.modelData, v); card.rev++ } })
                            }
                            Chip {
                                icon: "gauge"; text: Theme.effortLabel(wrow.modelData.effort); chevron: true
                                onClicked: Nav.openSheet("effort", { engine: wrow.modelData.engine, model: wrow.modelData.model, value: wrow.modelData.effort,
                                                                      onPicked: (v) => { Store.setWorkerEffort(wrow.modelData, v); card.rev++ } })
                            }
                            Chip { visible: wrow.modelData.mode !== ""; icon: "shield"; text: Theme.permissionModeLabel(wrow.modelData.mode); iconColor: Theme.permissionModeColor(wrow.modelData.mode) }
                            Chip { visible: wrow.modelData.worktree; icon: "git-branch"; text: "Worktree" }
                        }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            spacing: Theme.s2
            Item { Layout.fillWidth: true }
            Btn { text: "Decline all"; variant: "text"; tint: Theme.textMuted; onClicked: card.act("decline") }
            Btn {
                text: card.acceptedCount === card.workers.length ? "Accept all " + card.acceptedCount : "Accept " + card.acceptedCount
                icon: "check"
                tint: Theme.orch
                enabled: card.acceptedCount > 0
                onClicked: card.act("accept")
            }
        }
    }
}
