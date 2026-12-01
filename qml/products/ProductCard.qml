pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Product card: name, description, subprojects with platform icons / paths / agent counts,
// dispatch defaults. Click to edit.
//   ProductCard { product: modelData; onEditRequested: editor.openEdit(modelData.id) }
MouseArea {
    id: card
    property var product: ({})
    property int agentsRev: 0
    signal editRequested()
    signal deleteRequested()

    readonly property var subs: product.subprojects || []
    // agents currently working in each subproject: {name: count}
    readonly property var agentCounts: {
        agentsRev
        const out = {}
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            const pf = App.workspace.productFor(a.cwd)
            if (pf.product && pf.product.id === product.id) {
                const n = pf.subproject.name
                out[n] = (out[n] || 0) + 1
            }
        }
        return out
    }
    readonly property int agentTotal: Object.keys(agentCounts).reduce((s, k) => s + agentCounts[k], 0)

    implicitHeight: col.implicitHeight + 32
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    onClicked: editRequested()

    PlatformTile { id: pt; visible: false }
    AppMenu {
        id: menu
        AppMenuItem { text: "Edit…"; iconName: "pencil"; onTriggered: card.editRequested() }
        AppMenuSeparator {}
        AppMenuItem { text: "Delete product"; iconName: "trash"; danger: true; onTriggered: card.deleteRequested() }
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.r5
        color: card.containsMouse ? Theme.surfaceHover : Theme.surface
        border.color: card.containsMouse ? Theme.borderStrong : Theme.border
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }

    ColumnLayout {
        id: col
        x: 16
        y: 16
        width: parent.width - 32
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            // stacked platform glyphs
            Item {
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: 34 + Math.max(0, Math.min(card.subs.length, 4) - 1) * 22
                Layout.preferredHeight: 34
                Repeater {
                    model: card.subs.slice(0, 4)
                    delegate: Rectangle {
                        required property var modelData
                        required property int index
                        x: index * 22
                        z: 10 - index
                        width: 34
                        height: 34
                        radius: Theme.rad(11)
                        color: card.containsMouse ? Theme.surfaceHover : Theme.surface
                        PlatformTile {
                            anchors.fill: parent
                            anchors.margins: 2
                            size: 30
                            platform: parent.modelData.platform || "other"
                        }
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    Layout.fillWidth: true
                    text: card.product.name || ""
                    color: Theme.text
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    text: card.product.description || Fmt.plural(card.subs.length, "subproject")
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            IconBtn {
                Layout.alignment: Qt.AlignTop
                iconName: "more"
                tip: "More"
                onClicked: menu.popup(this, width - menu.implicitWidth, height + 4)
            }
        }

        // subprojects
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: subCol.implicitHeight
            radius: Theme.r3
            color: Theme.bgInset
            border.color: Theme.borderSoft
            Column {
                id: subCol
                width: parent.width
                Repeater {
                    model: card.subs
                    delegate: Item {
                        id: sr
                        required property var modelData
                        required property int index
                        readonly property bool exists: App.directoryExists(modelData.path)
                        readonly property int agents: card.agentCounts[modelData.name] || 0
                        width: subCol.width
                        height: 40
                        Rectangle {
                            visible: sr.index > 0
                            x: 10
                            width: parent.width - 20
                            height: 1
                            color: Theme.borderSoft
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 10
                            PlatformTile { platform: sr.modelData.platform || "other"; size: 24 }
                            Text {
                                Layout.fillWidth: true
                                Layout.maximumWidth: Math.ceil(implicitWidth)
                                elide: Text.ElideRight
                                text: sr.modelData.name
                                color: Theme.text
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Text {
                                text: pt.labelOf(sr.modelData.platform)
                                color: Theme.textFaint
                                font.pixelSize: 11
                            }
                            Text {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignRight
                                text: App.shortenPath(sr.modelData.path)
                                color: sr.exists ? Theme.textFaint : Theme.warning
                                font.pixelSize: 11
                                font.family: Theme.fontMono
                                elide: Text.ElideMiddle
                            }
                            Icon {
                                visible: !sr.exists
                                name: "alert-triangle"
                                size: 12
                                color: Theme.warning
                                HoverHandler { id: missHov }
                                Tip { visible: missHov.hovered; text: "Folder not found on this machine" }
                            }
                            Rectangle {
                                visible: sr.agents > 0
                                implicitWidth: agRow.implicitWidth + 12
                                implicitHeight: 18
                                radius: Theme.rad(9)
                                color: Theme.alpha(Theme.busy, 0.12)
                                border.color: Theme.alpha(Theme.busy, 0.28)
                                Row {
                                    id: agRow
                                    anchors.centerIn: parent
                                    spacing: 4
                                    Icon { name: "bot"; size: 10; color: Theme.busy; anchors.verticalCenter: parent.verticalCenter }
                                    Text {
                                        text: sr.agents
                                        color: Theme.busy
                                        font.pixelSize: 10
                                        font.weight: Font.Bold
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                            }
                        }
                    }
                }
                Text {
                    visible: card.subs.length === 0
                    x: 12
                    height: 36
                    verticalAlignment: Text.AlignVCenter
                    text: "No subprojects yet"
                    color: Theme.textFaint
                    font.pixelSize: 12
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Icon { name: "split"; size: 13; color: Theme.textFaint }
            Text {
                Layout.fillWidth: true
                text: "Dispatch workers: " + (card.product.dispatchEngine
                      ? Theme.engineName(card.product.dispatchEngine) + " · " + Fmt.shortModel(card.product.dispatchModel)
                      : "same engine & model as the agent")
                color: Theme.textFaint
                font.pixelSize: 12
                elide: Text.ElideRight
            }
            Text {
                visible: card.agentTotal > 0
                text: Fmt.plural(card.agentTotal, "agent") + " working"
                color: Theme.textMuted
                font.pixelSize: 12
            }
        }
    }
}
