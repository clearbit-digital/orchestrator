pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// "Dispatch change to siblings…": propose porting a change an agent made in one subproject to the
// product's other subprojects (App.workspace.dispatchChange). Each target becomes a worker proposal
// in App.spawnQueue for approval; the workers' reports flow back to the agent.
//   DispatchDialog { id: dd }   …   dd.openFor(agent)
ModalDialog {
    id: dlg
    property var agent: null
    property string error: ""
    property var product: ({})
    property var source: ({})
    property var checked: ({})                 // subproject name -> bool
    signal dispatched(var targets)

    readonly property var siblings: (product.subprojects || []).filter(s => s.name !== source.name)
    readonly property var targets: siblings.filter(s => checked[s.name] === true && App.directoryExists(s.path)).map(s => s.name)
    readonly property bool canSend: agent !== null && targets.length > 0 && summaryArea.text.trim() !== ""
    readonly property string engineLabel: product.dispatchEngine ? Theme.engineShort(product.dispatchEngine) : (agent ? Theme.engineShort(agent.engine) : "")
    readonly property string modelLabel: Fmt.shortModel(product.dispatchEngine ? product.dispatchModel : (agent ? agent.model : ""))

    function openFor(a) {
        agent = a
        const pf = a ? App.workspace.productFor(a.cwd) : ({})
        product = pf.product || ({})
        source = pf.subproject || ({})
        const c = {}
        for (const s of siblings) c[s.name] = App.directoryExists(s.path)
        checked = c
        summaryArea.text = a && a.title ? a.title : ""
        error = ""
        open()
    }
    function setAll(on) {
        const c = {}
        for (const s of siblings) c[s.name] = on && App.directoryExists(s.path)
        checked = c
    }
    function toggle(name) {
        const c = Object.assign({}, checked)
        c[name] = !c[name]
        checked = c
    }
    function send() {
        if (!canSend) return
        const err = App.workspace.dispatchChange(agent.id, targets, summaryArea.text.trim(), "")
        if (err !== "") {
            dlg.error = err
            Store.toast("Couldn't dispatch the change", err, agent.id, "error")
            return
        }
        dlg.error = ""
        Store.toast("Dispatch proposed", Fmt.plural(targets.length, "port") + " waiting for your approval in the spawn queue", agent.id, "success")
        close()
        dispatched(targets)
    }

    title: "Dispatch change to siblings"
    subtitle: (agent ? agent.name : "This agent") + " works in " + (product.name || "this product") + " · " + (source.name || "a subproject")
              + ". Propose porting its change to the other subprojects."
    iconName: "split"
    iconTint: Theme.success
    width: 600
    onOpened: summaryArea.area.forceActiveFocus()

    PlatformTile { id: pt; visible: false }
    Shortcut {
        enabled: dlg.opened
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.send()
    }

    // from → to
    FormRow {
        label: "Port to"
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                Layout.alignment: Qt.AlignTop
                implicitWidth: fromRow.implicitWidth + 20
                implicitHeight: 40
                radius: Theme.r3
                color: Theme.alpha(pt.tintOf(dlg.source.platform), 0.07)
                border.color: Theme.alpha(pt.tintOf(dlg.source.platform), 0.28)
                Row {
                    id: fromRow
                    anchors.centerIn: parent
                    spacing: 8
                    PlatformTile { platform: dlg.source.platform || "other"; size: 22; anchors.verticalCenter: parent.verticalCenter }
                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        Text { width: Math.min(implicitWidth, 180); elide: Text.ElideRight; text: dlg.source.name || ""; color: Theme.text; font.pixelSize: 12; font.weight: Font.DemiBold }
                        Text { text: "source"; color: Theme.textFaint; font.pixelSize: 10 }
                    }
                }
            }
            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 12; name: "arrow-right"; size: 16; color: Theme.textFaint }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: dlg.siblings
                    delegate: MouseArea {
                        id: tr
                        required property var modelData
                        readonly property bool exists: App.directoryExists(modelData.path)
                        readonly property bool on: dlg.checked[modelData.name] === true && exists
                        Layout.fillWidth: true
                        implicitHeight: 40
                        enabled: exists
                        hoverEnabled: true
                        cursorShape: exists ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: dlg.toggle(modelData.name)
                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.r3
                            color: tr.on ? Theme.alpha(Theme.success, 0.06) : tr.containsMouse ? Theme.hover : Theme.surfaceRaised
                            border.color: tr.on ? Theme.alpha(Theme.success, 0.35) : Theme.border
                            Behavior on color { ColorAnimation { duration: Theme.durFast } }
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 10
                            opacity: tr.exists ? 1 : 0.55
                            // checkbox
                            Rectangle {
                                Layout.preferredWidth: 16
                                Layout.preferredHeight: 16
                                radius: Theme.rad(4)
                                color: tr.on ? Theme.success : "transparent"
                                border.color: tr.on ? Theme.success : Theme.borderStrong
                                Icon { anchors.centerIn: parent; visible: tr.on; name: "check"; size: 12; color: "#0d0e11" }
                            }
                            PlatformTile { platform: tr.modelData.platform || "other"; size: 22 }
                            Text {
                                Layout.maximumWidth: 240
                                elide: Text.ElideRight
                                text: tr.modelData.name
                                color: Theme.text
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Text {
                                Layout.fillWidth: true
                                text: tr.exists ? App.shortenPath(tr.modelData.path) : "folder not found · " + App.shortenPath(tr.modelData.path)
                                color: tr.exists ? Theme.textFaint : Theme.warning
                                font.pixelSize: 11
                                font.family: Theme.fontMono
                                elide: Text.ElideMiddle
                            }
                        }
                    }
                }
                Text {
                    visible: dlg.siblings.length === 0
                    text: "This product has no other subprojects yet."
                    color: Theme.textFaint
                    font.pixelSize: 12
                }
                RowLayout {
                    visible: dlg.siblings.length > 1
                    spacing: 4
                    ChipButton { text: "All"; pixelSize: 11; onClicked: dlg.setAll(true) }
                    ChipButton { text: "None"; pixelSize: 11; onClicked: dlg.setAll(false) }
                }
            }
        }
    }

    Rectangle {
        visible: dlg.error !== ""
        Layout.fillWidth: true
        implicitHeight: errRow.implicitHeight + 18
        radius: Theme.r2
        color: Theme.alpha(Theme.danger, 0.08)
        border.color: Theme.alpha(Theme.danger, 0.3)
        RowLayout {
            id: errRow
            x: 10
            y: 9
            width: parent.width - 20
            spacing: 8
            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "alert-circle"; size: 14; color: Theme.danger }
            Text {
                Layout.fillWidth: true
                text: dlg.error
                color: "#f3b9b9"
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
    }

    FormRow {
        label: "What changed"
        hint: "workers also read the diff in " + (dlg.source.name || "the source")
        AreaField {
            id: summaryArea
            Layout.fillWidth: true
            minHeight: 96
            maxHeight: 200
            placeholderText: "e.g. Login now returns a refresh token in an httpOnly cookie; clients must stop storing it and call POST /auth/refresh on 401"
            onSubmitted: dlg.send()
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: infoRow.implicitHeight + 18
        radius: Theme.r2
        color: Theme.alpha(Theme.info, 0.06)
        border.color: Theme.alpha(Theme.info, 0.2)
        RowLayout {
            id: infoRow
            x: 10
            y: 9
            width: parent.width - 20
            spacing: 8
            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "info"; size: 14; color: Theme.info }
            Text {
                Layout.fillWidth: true
                textFormat: Text.StyledText
                text: "One worker per target (" + dlg.engineLabel + " · " + dlg.modelLabel + ") is proposed in the spawn queue — "
                      + "you approve or change each one first. Their reports go back to <b>" + (dlg.agent ? Ui.escapeHtml(dlg.agent.name) : "the agent") + "</b>."
                color: Theme.textSecondary
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
    }

    footerLeft: [
        Row {
            spacing: 6
            Kbd { keys: "Ctrl+Enter"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to propose"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "split"
            text: dlg.targets.length > 0 ? "Propose " + Fmt.plural(dlg.targets.length, "port") : "Propose ports"
            enabled: dlg.canSend
            onClicked: dlg.send()
        }
    ]
}
