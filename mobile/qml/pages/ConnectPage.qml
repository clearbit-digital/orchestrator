import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Pair with the computer that runs Orchestrator: pick it from the local network (or type its
// address), enter the 6-digit PIN it shows, connect. The PIN is only needed the first time: the app
// remembers it and finds the computer again on the network by itself. Also where you switch to
// another computer or try the app on sample data.
Item {
    id: page
    property bool back: false              // pushed from Settings (else it's the first screen)
    property bool repairing: false         // paired, but pairing with another computer
    readonly property bool pairing: !Link.paired || page.repairing
    readonly property bool busy: Link.state === "connecting" || (Link.state === "reconnecting" && Link.app === null)

    function connectTo() {
        if (!page.pairing) { Qt.inputMethod.hide(); Link.reconnect(); return }
        const host = hostField.text.trim()
        if (host === "" || codeField.text.trim().length !== 6) return
        Qt.inputMethod.hide()
        Link.pair(host, parseInt(portField.text) || 7420, codeField.text)
    }
    // connected from a pushed page: back to where we came from
    Connections {
        target: Link
        function onStateChanged() {
            if (page.back && Link.state === "connected") Nav.back()
            else if (Link.state === "connected") page.repairing = false
        }
    }
    Component.onCompleted: {
        hostField.text = Link.host
        portField.text = Link.port > 0 ? String(Link.port) : "7420"
        Link.discover()
    }

    component Field: Rectangle {
        id: fld
        property alias text: input.text
        property alias placeholder: input.placeholderText
        property alias hints: input.inputMethodHints
        property alias maximumLength: input.maximumLength
        property alias validator: input.validator
        property alias field: input
        signal accepted()
        implicitHeight: 52
        radius: Theme.r3
        color: Theme.surfaceRaised
        border.width: 1
        border.color: input.activeFocus ? Theme.alpha(Theme.accent, 0.7) : Theme.border
        TextField {
            id: input
            anchors.fill: parent
            leftPadding: Theme.s4
            rightPadding: Theme.s4
            placeholderTextColor: Theme.textFaint
            color: Theme.text
            font.pixelSize: Theme.fsBody
            background: null
            onAccepted: fld.accepted()
        }
    }
    component Label: Text {
        color: Theme.textMuted
        font.pixelSize: Theme.fsSmall
        font.weight: Font.DemiBold
    }

    Rectangle { anchors.fill: parent; color: Theme.bg }
    MouseArea { anchors.fill: parent }    // shown over the app: touches stop here
    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TopBar {
            Layout.fillWidth: true
            title: page.back ? "Connection" : ""
            back: page.back
            divider: !flick.atYBeginning
            onBackClicked: Nav.back()
        }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentHeight: col.implicitHeight + Theme.s6 + Math.max(Nav.safeBottom, Nav.keyboardInset)
            boundsBehavior: Theme.flickBounds
            flickDeceleration: Theme.flickDeceleration
            maximumFlickVelocity: Theme.maximumFlickVelocity
            synchronousDrag: true
            clip: true

            ColumnLayout {
                id: col
                x: (flick.width - width) / 2
                width: Math.min(flick.width, Theme.contentMax) - 2 * Theme.s5
                spacing: Theme.s3

                // ---- intro -------------------------------------------------------------
                ColumnLayout {
                    visible: !page.back
                    Layout.topMargin: Theme.s4
                    spacing: Theme.s2
                    Rectangle {
                        implicitWidth: 56; implicitHeight: 56; radius: 16
                        color: Theme.alpha(Theme.accent, 0.15)
                        Icon { anchors.centerIn: parent; name: "monitor"; size: 28; color: Theme.accent }
                    }
                    Text {
                        Layout.topMargin: Theme.s2
                        text: page.pairing ? "Connect to your computer" : "Connected to your computer"
                        color: Theme.text
                        font.pixelSize: Theme.fsHeadline
                        font.weight: Font.DemiBold
                    }
                }

                // ---- already paired: the PIN was entered once, that's enough -----------------
                ColumnLayout {
                    visible: !page.pairing
                    Layout.fillWidth: true
                    Layout.topMargin: page.back ? Theme.s4 : Theme.s3
                    spacing: Theme.s3
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.s3
                        Rectangle {
                            implicitWidth: 44; implicitHeight: 44; radius: Theme.r3
                            color: Theme.alpha(Link.connected ? Theme.success : Theme.warning, 0.15)
                            Icon {
                                anchors.centerIn: parent; name: Link.connected ? "check-circle" : "server"
                                size: 22; color: Link.connected ? Theme.success : Theme.warning
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Text {
                                Layout.fillWidth: true; elide: Text.ElideRight
                                text: Link.serverName || "Your computer"
                                color: Theme.text; font.pixelSize: Theme.fsBody; font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.fillWidth: true; elide: Text.ElideRight
                                text: Link.host + (Link.port !== 7420 ? ":" + Link.port : "")
                                      + (Link.latencyMs > 0 && Link.connected ? " · " + Link.latencyMs + " ms" : "")
                                color: Theme.textMuted; font.pixelSize: Theme.fsSmall
                            }
                        }
                    }
                }

                // ---- pairing: first time, or switching to another computer -------------------
                ColumnLayout {
                    id: pairCol
                    visible: page.pairing
                    Layout.fillWidth: true
                    spacing: Theme.s3

                    Text {
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        text: "Your agents keep running on the computer; this app shows them and lets you answer them. "
                              + "On the computer, turn on Settings › Phone › Remote access, or run:"
                        color: Theme.textMuted
                        font.pixelSize: Theme.fsLabel
                        wrapMode: Text.Wrap
                        lineHeight: 1.2
                    }
                    CodeBox {
                        Layout.fillWidth: true
                        text: "orchestrator-server --remote-access on"
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "(then restart Orchestrator). Both show the computer's address and a 6-digit PIN. "
                              + "You only type the PIN now — the app remembers it and finds the computer again by itself. "
                              + "Use a network you trust (or a VPN such as Tailscale): the connection isn't encrypted."
                        color: Theme.textFaint
                        font.pixelSize: Theme.fsSmall
                        wrapMode: Text.Wrap
                        lineHeight: 1.2
                    }

                    // ---- found on the network -----------------------------------------------
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.s3
                        spacing: Theme.s2
                        Label { text: "On this network"; Layout.fillWidth: true }
                        Spinner { visible: Link.discovering; size: 14 }
                        Text {
                            visible: !Link.discovering
                            text: "Search again"
                            color: Theme.accent
                            font.pixelSize: Theme.fsSmall
                            font.weight: Font.DemiBold
                            Pressable { anchors.fill: parent; anchors.margins: -12; showState: false; onClicked: Link.discover() }
                        }
                    }
                    Repeater {
                        model: Link.servers
                        Item {
                            id: srv
                            required property var modelData
                            readonly property bool picked: hostField.text.trim() === modelData.host
                            Layout.fillWidth: true
                            implicitHeight: 60
                            Rectangle {
                                anchors.fill: parent
                                radius: Theme.r3
                                color: srv.picked ? Theme.alpha(Theme.accent, 0.1) : Theme.surface
                                border.width: 1
                                border.color: srv.picked ? Theme.alpha(Theme.accent, 0.5) : Theme.border
                            }
                            Pressable {
                                anchors.fill: parent
                                radius: Theme.r3
                                onClicked: {
                                    hostField.text = srv.modelData.host
                                    portField.text = String(srv.modelData.port)
                                    codeField.field.forceActiveFocus()
                                }
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Theme.s4
                                anchors.rightMargin: Theme.s4
                                spacing: Theme.s3
                                Icon { name: "server"; size: 20; color: srv.modelData.compatible ? Theme.success : Theme.warning }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: srv.modelData.name; color: Theme.text; font.pixelSize: Theme.fsBody; font.weight: Font.DemiBold }
                                    Text {
                                        Layout.fillWidth: true
                                        text: srv.modelData.host + (srv.modelData.port !== 7420 ? ":" + srv.modelData.port : "")
                                              + (srv.modelData.compatible ? "" : " · different version of Orchestrator")
                                        color: srv.modelData.compatible ? Theme.textMuted : Theme.warning
                                        font.pixelSize: Theme.fsSmall
                                        elide: Text.ElideRight
                                    }
                                }
                                Icon { visible: srv.picked; name: "check"; size: 18; color: Theme.accent }
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: !Link.discovering && Link.servers.length === 0
                        text: "None found. Is remote access on and the phone on the same Wi-Fi? You can also type the address below."
                        color: Theme.textFaint
                        font.pixelSize: Theme.fsSmall
                        wrapMode: Text.Wrap
                    }

                    // ---- address and PIN -----------------------------------------------------
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.s3
                        spacing: Theme.s2
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Label { text: "Computer" }
                            Field {
                                id: hostField
                                Layout.fillWidth: true
                                placeholder: "192.168.1.20 or my-pc.local"
                                hints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                                onAccepted: codeField.field.forceActiveFocus()
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: false     // its field fills only this column
                            Layout.preferredWidth: 96
                            spacing: 6
                            Label { text: "Port" }
                            Field {
                                id: portField
                                Layout.fillWidth: true
                                placeholder: "7420"
                                hints: Qt.ImhDigitsOnly
                            }
                        }
                    }
                    Label { text: "6-digit PIN" }
                    Field {
                        id: codeField
                        Layout.fillWidth: true
                        placeholder: "000000"
                        hints: Qt.ImhDigitsOnly | Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
                        maximumLength: 6
                        validator: IntValidator { bottom: 0; top: 999999 }
                        onAccepted: page.connectTo()
                    }
                }

                // ---- status ---------------------------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    visible: page.busy || Link.state === "failed" || (Link.message !== "" && Link.state !== "connected")
                    spacing: Theme.s2
                    Spinner { visible: page.busy }
                    Icon { visible: !page.busy; name: "alert-circle"; size: 16; color: Theme.danger }
                    Text {
                        Layout.fillWidth: true
                        text: !page.busy ? Link.message
                              : Link.state === "reconnecting" && Link.message !== "" ? Link.message + " · trying again…"
                              : "Connecting to " + Link.host + "…"
                        color: page.busy ? Theme.textMuted : Theme.danger
                        font.pixelSize: Theme.fsSmall
                        wrapMode: Text.Wrap
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: Link.state === "connected" && page.back
                    spacing: Theme.s2
                    Icon { name: "check-circle"; size: 16; color: Theme.success }
                    Text {
                        Layout.fillWidth: true
                        text: "Connected to " + Link.serverName + (Link.latencyMs > 0 ? " · " + Link.latencyMs + " ms" : "")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fsSmall
                    }
                }

                Btn {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.s2
                    text: page.busy ? "Connecting…" : page.pairing ? "Connect" : "Reconnect"
                    icon: "plug"
                    enabled: !page.busy && (page.pairing
                                            ? hostField.text.trim() !== "" && codeField.text.trim().length === 6
                                            : true)
                    onClicked: page.connectTo()
                }
                Btn {
                    Layout.fillWidth: true
                    visible: Link.paired && !page.repairing
                    text: "Pair a different computer"
                    variant: "text"
                    tint: Theme.textSecondary
                    onClicked: { page.repairing = true; codeField.text = ""; codeField.field.forceActiveFocus() }
                }
                Btn {
                    Layout.fillWidth: true
                    visible: page.repairing
                    text: "Cancel"
                    variant: "text"
                    tint: Theme.textSecondary
                    onClicked: page.repairing = false
                }
                Btn {
                    Layout.fillWidth: true
                    visible: page.back && Link.paired && !page.repairing
                    text: "Forget " + (Link.serverName || "this computer")
                    variant: "text"
                    tint: Theme.danger
                    onClicked: { Link.unpair(); Nav.snack("Forgot the computer") }
                }
                Btn {
                    Layout.fillWidth: true
                    visible: !Link.demo
                    text: "Try it with sample data"
                    variant: "text"
                    tint: Theme.textSecondary
                    onClicked: { Link.demo = true; if (page.back) Nav.back() }
                }
                Btn {
                    Layout.fillWidth: true
                    visible: Link.demo && page.back
                    text: "Leave the sample data"
                    variant: "text"
                    tint: Theme.textSecondary
                    onClicked: Link.demo = false
                }
            }
        }
    }
}
