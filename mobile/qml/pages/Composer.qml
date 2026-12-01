import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OrchestratorMobile

// Message box pinned to the bottom of a chat: mode / model chips, attach, text, send.
Rectangle {
    id: c
    property var agent: null
    // demo mode: agent objects are plain sample data, re-read when it changes (Store.rev)
    readonly property bool busy: (Store.rev, agent ? agent.status === "busy" : false)
    readonly property string mode: (Store.rev, agent ? agent.permissionMode : "")
    readonly property string model: (Store.rev, agent ? agent.model : "")
    readonly property string effort: (Store.rev, agent ? agent.effort : "")
    readonly property string engine: agent ? agent.engine : ""
    property alias text: input.text
    signal sent(string text)
    // Files for the next message, already on the computer: [{path, name, url, image}] (url: where it is on the phone).
    property var attachments: []

    function insert(t) {
        input.insert(input.cursorPosition, t)
        input.forceActiveFocus()
    }
    function attach(url) {
        url = String(url)
        if (Store.live && !Link.connected) { Nav.snack("Not connected to " + Link.serverName); return }
        const path = Store.uploadAttachment(url)
        if (path === "") { Nav.snack("Couldn't attach " + Attach.fileName(url)); return }
        const name = Attach.fileName(url)
        c.attachments = c.attachments.concat([{ path: path, name: name, url: url, image: Attach.isImageName(name) }])
    }
    function send() {
        const t = input.text.trim()
        if ((t === "" && attachments.length === 0) || !agent) return
        if (Store.live && !Link.connected) { Nav.snack("Not connected to " + Link.serverName + " — your message is still here"); return }
        Store.send(agent.id, t, attachments.map(a => a.path))
        input.text = ""
        attachments = []
        c.sent(t)
    }

    // ---- @ file mentions ---------------------------------------------------------------
    // The "@word" before the cursor: {query, start}, or null.
    readonly property var mentionToken: {
        const m = /(?:^|\s)@([^\s@"]*)$/.exec(input.text.substring(0, input.cursorPosition))
        return m ? { query: m[1], start: input.cursorPosition - m[1].length - 1 } : null
    }
    readonly property var mentionMatches: agent && mentionToken ? Store.mentionFiles(agent.id, mentionToken.query) : []
    function completeMention(f) {
        if (!mentionToken) return
        const start = mentionToken.start
        input.remove(start, input.cursorPosition)
        input.insert(start, (/\s/.test(f) ? '@"' + f + '"' : "@" + f) + " ")
    }

    FileDialog {
        id: imageDialog
        title: "Photo or screenshot"
        nameFilters: ["Images (*.png *.jpg *.jpeg *.webp *.gif *.heic)"]
        fileMode: FileDialog.OpenFiles
        onAccepted: selectedFiles.forEach(u => c.attach(u))
    }
    FileDialog {
        id: fileDialog
        title: "Attach a file"
        fileMode: FileDialog.OpenFiles
        onAccepted: selectedFiles.forEach(u => c.attach(u))
    }

    color: Theme.bgBar
    implicitHeight: col.implicitHeight + 2 * Theme.s2 + Math.max(Nav.safeBottom, Nav.keyboardInset)

    Rectangle { width: parent.width; height: 1; color: Theme.border }

    ColumnLayout {
        id: col
        x: Theme.s2
        y: Theme.s2
        width: parent.width - 2 * Theme.s2
        spacing: 4

        // @ file suggestions
        Column {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            Layout.rightMargin: 4
            visible: c.mentionMatches.length > 0
            Repeater {
                model: c.mentionMatches
                delegate: Item {
                    id: mr
                    required property string modelData
                    width: parent.width
                    height: 40
                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        x: Theme.s2
                        spacing: Theme.s2
                        Icon { anchors.verticalCenter: parent.verticalCenter; name: Attach.isImageName(mr.modelData) ? "image" : "file-text"; size: 18; color: Theme.textMuted }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: mr.width - 3 * Theme.s2 - 18
                            text: mr.modelData
                            color: Theme.text
                            font.pixelSize: Theme.fsSmall
                            elide: Text.ElideMiddle
                        }
                    }
                    Pressable { anchors.fill: parent; onClicked: c.completeMention(mr.modelData) }
                }
            }
        }

        // files for this message
        Flickable {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            visible: c.attachments.length > 0
            implicitHeight: visible ? 56 : 0
            contentWidth: files.implicitWidth
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Theme.flickBounds
            clip: true
            Row {
                id: files
                spacing: Theme.s2
                anchors.verticalCenter: parent.verticalCenter
                Repeater {
                    model: c.attachments
                    delegate: Rectangle {
                        id: fc
                        required property var modelData
                        height: 48
                        width: Math.min(200, fcRow.implicitWidth + 12)
                        radius: 10
                        color: Theme.surfaceRaised
                        border.width: 1
                        border.color: Theme.border
                        Row {
                            id: fcRow
                            x: 6
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.s2
                            Item {
                                width: 36
                                height: 36
                                anchors.verticalCenter: parent.verticalCenter
                                Image {
                                    anchors.fill: parent
                                    visible: fc.modelData.image && status === Image.Ready
                                    source: fc.modelData.image ? fc.modelData.url : ""
                                    sourceSize.width: 96
                                    sourceSize.height: 96
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                }
                                Icon { anchors.centerIn: parent; visible: !fc.modelData.image; name: "file-text"; size: 22; color: Theme.textMuted }
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(implicitWidth, 100)
                                text: fc.modelData.name
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fsSmall
                                elide: Text.ElideMiddle
                            }
                            IconButton {
                                anchors.verticalCenter: parent.verticalCenter
                                icon: "x"
                                label: "Remove " + fc.modelData.name
                                onClicked: c.attachments = c.attachments.filter(a => a.path !== fc.modelData.path)
                            }
                        }
                    }
                }
            }
        }

        // chips: permission mode, model, effort
        Flickable {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            implicitHeight: 40
            contentWidth: chips.implicitWidth
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Theme.flickBounds
            flickDeceleration: Theme.flickDeceleration
            maximumFlickVelocity: Theme.maximumFlickVelocity
            synchronousDrag: true
            clip: true
            Row {
                id: chips
                spacing: Theme.s2
                Chip {
                    icon: "shield"
                    iconColor: Theme.permissionModeColor(c.mode)
                    text: Theme.permissionModeLabel(c.mode)
                    chevron: true
                    onClicked: Nav.openSheet("mode", { agentId: c.agent.id })
                }
                Chip {
                    icon: Icons.engine(c.engine)
                    iconColor: Theme.engineColor(c.engine)
                    text: Fmt.shortModel(c.model)
                    chevron: true
                    onClicked: Nav.openSheet("model", { agentId: c.agent.id })
                }
                Chip {
                    icon: "gauge"
                    text: Theme.effortLabel(c.effort)
                    chevron: true
                    onClicked: Nav.openSheet("effort", { agentId: c.agent.id })
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 4
            IconButton {
                Layout.alignment: Qt.AlignBottom
                icon: "plus"
                label: "Add"
                onClicked: Nav.openSheet("attach", { agentId: c.agent ? c.agent.id : "", insert: c.insert, pickImage: imageDialog.open, pickFile: fileDialog.open })
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignBottom
                implicitHeight: Math.min(Math.max(48, input.implicitHeight + 4), 150)
                radius: 24
                color: Theme.surfaceRaised
                border.width: 1
                border.color: input.activeFocus ? Theme.alpha(Theme.accent, 0.6) : Theme.border
                ScrollView {
                    id: scroll
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    TextArea {
                        id: input
                        placeholderText: !c.agent ? "" : c.busy ? "Steer " + c.agent.name + " mid-turn…" : "Message " + c.agent.name + "…"
                        placeholderTextColor: Theme.textFaint
                        color: Theme.text
                        font.pixelSize: Theme.fsBody
                        wrapMode: TextEdit.Wrap
                        background: null
                        topPadding: 13
                        bottomPadding: 13
                        leftPadding: 10
                        rightPadding: 10
                        selectionColor: Theme.alpha(Theme.accent, 0.5)
                    }
                }
            }
            Item {
                id: sendBtn
                Layout.alignment: Qt.AlignBottom
                implicitWidth: 52
                implicitHeight: 48
                readonly property bool ready: input.text.trim() !== "" || c.attachments.length > 0
                Rectangle {
                    anchors.centerIn: parent
                    width: 44; height: 44; radius: 22
                    color: sendBtn.ready ? (c.busy ? Theme.warning : Theme.accent) : Theme.surfaceActive
                    Behavior on color { ColorAnimation { duration: Theme.durFast } }
                    Icon {
                        anchors.centerIn: parent
                        name: c.busy ? "zap" : "arrow-up"
                        size: 22
                        color: sendBtn.ready ? (c.busy ? "#1a1b20" : Theme.accentText) : Theme.textDisabled
                    }
                    Pressable { anchors.fill: parent; radius: 22; stateColor: "#26000000"; onClicked: c.send() }
                }
                Accessible.role: Accessible.Button
                Accessible.name: c.busy ? "Inject message" : "Send"
            }
        }
    }
}
