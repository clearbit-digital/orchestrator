import QtQuick
import Orchestrator

// Compact, expandable tool-call card.
TxRow {
    id: it
    required property string itemId
    required property string toolName
    required property string toolKind
    required property string toolSummary
    required property string toolInput
    required property string toolOutput
    required property string toolStatus
    required property var toolDetail
    required property var timestamp
    required property var meta

    readonly property var d: toolDetail || ({})
    readonly property string key: (agent ? agent.id : "") + ":" + itemId
    // An image file the agent read: shown as a thumbnail (its text output is just "[image]"); click → lightbox.
    readonly property string imagePath: {
        if (toolKind !== "read") return ""
        if (meta && meta.image) return meta.image // the server's copy of what the agent saw
        const p = String(d.file_path || d.path || d.filePath || "")
        if (!/\.(png|jpe?g|gif|webp|bmp)$/i.test(p)) return ""
        return p.startsWith("/") || !agent || agent.box !== "" ? p : agent.cwd + "/" + p
    }
    // A boxed agent names it as its box sees it, which the host may not have: the server reads it out of the box
    // (a relative path is the server's to resolve too).
    readonly property bool boxedImage: imagePath !== "" && !(meta && meta.image) && !!agent && agent.box !== ""
    property string boxedSource: ""
    property bool boxedFailed: false
    function loadBoxedImage() {
        boxedSource = ""
        boxedFailed = false
        if (!boxedImage) return
        App.workspace.agentImage(agent.id, imagePath, 880, url => { boxedSource = url; boxedFailed = url === "" })
    }
    onBoxedImageChanged: loadBoxedImage()
    Component.onCompleted: loadBoxedImage()
    readonly property bool defaultOpen: toolStatus === "error" || toolKind === "edit" || imagePath !== ""
    readonly property bool open: Store.isExpanded(key, defaultOpen)
    readonly property bool failed: toolStatus === "error"
    readonly property var diffRows: toolKind === "edit" && d.old_string !== undefined ? Ui.diff(d.old_string || "", d.new_string || "") : []
    readonly property int added: diffRows.filter(r => r.t === "add").length
    readonly property int removed: diffRows.filter(r => r.t === "del").length

    padTop: 3
    padBottom: 3
    gutterIcon: Icons.tool(toolKind)
    gutterTint: failed ? Theme.danger : Theme.toolColor(toolKind)
    gutterOffset: 5

    Rectangle {
        id: card
        width: parent.width
        height: cardCol.implicitHeight
        radius: Theme.r4
        color: head.containsMouse && !it.open ? Theme.surfaceHover : Theme.surface
        border.color: it.failed ? Theme.alpha(Theme.danger, 0.35) : head.containsMouse ? Theme.borderStrong : Theme.border
        Behavior on color { ColorAnimation { duration: Theme.durFast } }

        Column {
            id: cardCol
            width: parent.width

            MouseArea {
                id: head
                width: parent.width
                height: 34
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: Store.setExpanded(it.key, !it.open)

                Text {
                    id: nameText
                    x: 12
                    width: Math.min(implicitWidth, head.width * 0.45)
                    elide: Text.ElideMiddle
                    anchors.verticalCenter: parent.verticalCenter
                    text: it.toolName
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }
                Text {
                    anchors.left: nameText.right
                    anchors.leftMargin: 10
                    anchors.right: tail.left
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: Fmt.oneLine(it.toolSummary)
                    color: Theme.textMuted
                    font.pixelSize: 12
                    font.family: Theme.fontMono
                    elide: Text.ElideMiddle
                }
                Row {
                    id: tail
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Row {
                        visible: it.diffRows.length > 0 && !it.open
                        spacing: 6
                        anchors.verticalCenter: parent.verticalCenter
                        Text { text: "+" + it.added; color: Theme.success; font.pixelSize: 12; font.family: Theme.fontMono }
                        Text { text: "−" + it.removed; color: Theme.danger; font.pixelSize: 12; font.family: Theme.fontMono }
                    }
                    Spinner {
                        visible: it.toolStatus === "running"
                        size: 14
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Icon {
                        visible: it.toolStatus !== "running"
                        name: it.toolStatus === "error" ? "x-circle" : it.toolStatus === "denied" ? "ban" : "check"
                        size: 14
                        color: it.toolStatus === "error" ? Theme.danger : it.toolStatus === "denied" ? Theme.textFaint : Theme.success
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Icon {
                        name: "chevron-down"
                        size: 14
                        color: head.containsMouse ? Theme.textSecondary : Theme.textFaint
                        rotation: it.open ? 180 : 0
                        anchors.verticalCenter: parent.verticalCenter
                        Behavior on rotation { NumberAnimation { duration: Theme.dur } }
                    }
                }
            }

            Loader {
                id: body
                active: it.open
                visible: active
                width: parent.width
                sourceComponent: {
                    switch (it.toolKind) {
                    case "bash": return bashC
                    case "edit": return it.d.old_string !== undefined ? editC : genericC
                    case "write": return writeC
                    case "read": return it.imagePath !== "" && !it.failed ? imageC : readC
                    case "orchestrate":
                    case "task": return kvC
                    default: return genericC
                    }
                }
            }
        }
    }

    // ---- bodies -------------------------------------------------------------
    Component {
        id: bashC
        Item {
            width: body.width
            height: term.height + 10
            Rectangle {
                id: term
                x: 10
                width: parent.width - 20
                height: termCol.implicitHeight + 20
                radius: Theme.r3
                color: Theme.bgInset
                border.color: Theme.border
                Column {
                    id: termCol
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 6
                    Text {
                        width: parent.width
                        textFormat: Text.StyledText
                        text: "<span style='color:" + Theme.success + "'>$</span> " + Ui.escapeHtml(it.d.command || it.toolSummary)
                        color: Theme.text
                        font.family: Theme.fontMono
                        font.pixelSize: 12
                        wrapMode: Text.WrapAnywhere
                    }
                    Text {
                        visible: it.d.description !== undefined && it.d.description !== ""
                        width: parent.width
                        text: "# " + (it.d.description || "")
                        color: Theme.textFaint
                        font.family: Theme.fontMono
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                    CodeBlock {
                        visible: it.toolOutput !== ""
                        width: parent.width
                        code: it.toolOutput
                        plain: true
                        showHeader: false
                        maxLines: 14
                        color: "transparent"
                        border.width: 0
                        textColor: it.failed ? "#f3b9b9" : Theme.textSecondary
                    }
                    Text {
                        visible: it.toolOutput === "" && it.toolStatus === "running"
                        text: "running…"
                        color: Theme.textFaint
                        font.family: Theme.fontMono
                        font.pixelSize: 12
                    }
                }
            }
        }
    }

    Component {
        id: editC
        Item {
            width: body.width
            height: dv.height + 10
            DiffView {
                id: dv
                x: 10
                width: parent.width - 20
                before: it.d.old_string || ""
                after: it.d.new_string || ""
                path: it.d.file_path || it.toolSummary
            }
        }
    }

    Component {
        id: writeC
        Item {
            width: body.width
            height: cb.height + 10
            CodeBlock {
                id: cb
                x: 10
                width: parent.width - 20
                code: it.d.content || it.toolOutput
                lang: Ui.langForPath(it.d.file_path || "")
                title: App.shortenPath(it.d.file_path || it.toolSummary)
                maxLines: 16
            }
        }
    }

    Component {
        id: readC
        Item {
            width: body.width
            height: cb.height + 10
            CodeBlock {
                id: cb
                x: 10
                width: parent.width - 20
                code: it.toolOutput
                lang: Ui.langForPath(it.d.file_path || "")
                title: App.shortenPath(it.d.file_path || it.toolSummary)
                maxLines: 12
            }
        }
    }

    Component {
        id: imageC
        Item {
            width: body.width
            height: frame.height + 10
            Rectangle {
                id: frame
                x: 10
                readonly property bool missing: thumb.status === Image.Error || it.boxedFailed
                width: thumb.status === Image.Ready ? thumb.width + 2 : missing ? parent.width - 20 : 160
                height: thumb.status === Image.Ready ? thumb.height + 2 : missing ? 40 : 90
                radius: Theme.r3
                color: Theme.bgInset
                border.color: thumbMouse.containsMouse ? Theme.borderStrong : Theme.border
                clip: true
                Image {
                    id: thumb
                    readonly property real maxW: body.width - 22
                    x: 1
                    y: 1
                    source: it.boxedImage ? it.boxedSource : Ui.fileUrl(it.imagePath)
                    sourceSize.height: 440          // decode small; shown at most 220 tall
                    asynchronous: true
                    cache: false                    // agents often overwrite the same screenshot path
                    smooth: true
                    height: implicitHeight > 0 ? Math.min(220, implicitHeight, maxW * implicitHeight / implicitWidth) : 0
                    width: implicitHeight > 0 ? implicitWidth * height / implicitHeight : 0
                }
                Spinner {
                    anchors.centerIn: parent
                    visible: thumb.status === Image.Loading || (it.boxedImage && it.boxedSource === "" && !it.boxedFailed)
                    size: 14
                }
                Row {
                    visible: frame.missing
                    x: 12
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Icon { name: "alert-triangle"; size: 13; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: "Image is no longer available at " + App.shortenPath(it.imagePath)
                        color: Theme.textMuted
                        font.pixelSize: 12
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Rectangle {
                    visible: thumbMouse.containsMouse && thumb.status === Image.Ready
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 6
                    width: 24
                    height: 24
                    radius: Theme.r2
                    color: Qt.rgba(0.08, 0.08, 0.1, 0.85)
                    Icon { anchors.centerIn: parent; name: "maximize"; size: 13; color: "#ffffff" }
                }
                MouseArea {
                    id: thumbMouse
                    anchors.fill: parent
                    enabled: thumb.status === Image.Ready
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: Store.imageViewRequested(it.agent, it.imagePath, it.timestamp, it.boxedImage)
                }
            }
        }
    }

    Component {
        id: kvC
        Item {
            width: body.width
            height: kvCol.implicitHeight + 12
            Column {
                id: kvCol
                x: 12
                width: parent.width - 24
                spacing: 6
                Repeater {
                    model: Object.keys(it.d)
                    delegate: Row {
                        required property string modelData
                        width: kvCol.width
                        spacing: 10
                        Text {
                            width: 84
                            text: modelData
                            color: Theme.textFaint
                            font.pixelSize: 12
                            font.family: Theme.fontMono
                            elide: Text.ElideRight
                        }
                        Text {
                            width: parent.width - 94
                            text: typeof it.d[modelData] === "object" ? JSON.stringify(it.d[modelData], null, 2) : String(it.d[modelData])
                            color: Theme.textSecondary
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }
                Rectangle {
                    visible: it.toolOutput !== ""
                    width: parent.width
                    height: outText.implicitHeight + 14
                    radius: Theme.r2
                    color: Theme.bgInset
                    border.color: Theme.border
                    Row {
                        x: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8
                        Icon { name: "arrow-right"; size: 12; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                        Text {
                            id: outText
                            width: kvCol.width - 40
                            text: it.toolOutput
                            color: Theme.textSecondary
                            font.pixelSize: 12
                            font.family: Theme.fontMono
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
    }

    Component {
        id: genericC
        Item {
            width: body.width
            height: gCol.implicitHeight + 10
            Column {
                id: gCol
                x: 10
                width: parent.width - 20
                spacing: 8
                CodeBlock {
                    visible: it.toolInput !== ""
                    width: parent.width
                    code: it.toolInput
                    lang: "json"
                    title: "input"
                    maxLines: 10
                }
                CodeBlock {
                    visible: it.toolOutput !== ""
                    width: parent.width
                    code: it.toolOutput
                    plain: true
                    title: "output"
                    maxLines: 12
                    textColor: it.failed ? "#f3b9b9" : Theme.textSecondary
                }
            }
        }
    }
}
