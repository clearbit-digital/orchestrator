pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Full-window screenshot viewer: zoom (wheel, +/-, 0 = fit, 1 = 100%), pan, ←/→ to browse,
// caption editing, agent link, copy path, open folder / file, delete.
//   ScreenshotLightbox { id: lb; shots: page.filtered; onOpenAgentRequested: (id) => … }   …   lb.openAt(i)
// With gallery: false it's a plain viewer for any image file (e.g. one an agent read): no caption
// editing or delete.   ScreenshotLightbox { gallery: false }   …   lb.showImage(path, agent, readAt, inBox)
Popup {
    id: lb
    property bool gallery: true
    property var shots: []
    property int index: 0
    property real zoom: 0                    // 0 = fit
    readonly property var shot: index >= 0 && index < shots.length ? shots[index] : ({})
    readonly property var agent: shot.agentId ? (App.agents.count, App.agentById(shot.agentId)) : null
    readonly property real fitScale: img.implicitWidth > 0
        ? Math.min(1, (flick.width - 140) / img.implicitWidth, (flick.height - 24) / img.implicitHeight) : 1
    readonly property real effScale: zoom > 0 ? zoom : fitScale
    signal openAgentRequested(string agentId)
    signal deleteRequested(var shot)

    function openAt(i) {
        index = Math.max(0, Math.min(shots.length - 1, i))
        zoom = 0
        open()
    }
    function showImage(path, agent, when, inBox) {
        shots = [{ path: path, fileName: Ui.fileName(path), createdAt: when, boxed: !!inBox && !!agent,
                   agentId: agent ? agent.id : "", agentName: agent ? agent.name : "", projectPath: agent ? agent.cwd : "" }]
        openAt(0)
    }
    // A boxed agent's image is where its box sees it: the server reads it out of the box (the host may not have that path).
    property string boxedSource: ""
    property bool boxedFailed: false
    onShotChanged: {
        captionField.text = shot.caption || ""
        boxedSource = ""
        boxedFailed = false
        if (!shot.boxed) return
        const path = shot.path
        App.workspace.agentImage(shot.agentId, path, 0, url => {
            if (lb.shot.path !== path) return
            lb.boxedSource = url
            lb.boxedFailed = url === ""
        })
    }
    function step(d) {
        if (shots.length === 0) return
        index = (index + d + shots.length) % shots.length
        zoom = 0
    }
    function setZoom(z) { zoom = Math.max(0.1, Math.min(8, z)) }
    function zoomBy(f) { setZoom(effScale * f) }
    function saveCaption() {
        const c = captionField.text.trim()
        if (!shot.path || c === (shot.caption || "")) return
        App.workspace.setScreenshotCaption(shot.path, c)   // the gallery reloads on screenshotsChanged
        Store.toast("Caption saved", c, "", "success")
    }
    onShotsChanged: if (opened && shots.length === 0) close()

    parent: Overlay.overlay
    x: 0
    y: 0
    width: parent ? parent.width / Store.uiScale : 800
    height: parent ? parent.height / Store.uiScale : 600
    scale: Store.uiScale
    transformOrigin: Popup.TopLeft
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Qt.rgba(0.01, 0.01, 0.02, 0.88) }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 140; easing.type: Easing.OutCubic } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 } }
    background: Rectangle { color: Qt.rgba(0.027, 0.028, 0.035, 0.97) }

    contentItem: FocusScope {
        id: scope
        focus: true
        Keys.onPressed: (e) => {
            if (captionField.activeFocus) return
            switch (e.key) {
            case Qt.Key_Left: lb.step(-1); e.accepted = true; break
            case Qt.Key_Right: lb.step(1); e.accepted = true; break
            case Qt.Key_Plus: case Qt.Key_Equal: lb.zoomBy(1.25); e.accepted = true; break
            case Qt.Key_Minus: lb.zoomBy(0.8); e.accepted = true; break
            case Qt.Key_0: lb.zoom = 0; e.accepted = true; break
            case Qt.Key_1: lb.setZoom(1); e.accepted = true; break
            case Qt.Key_Delete: if (lb.gallery) { lb.deleteRequested(lb.shot); e.accepted = true } break
            }
        }

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // ---- stage ----------------------------------------------------------------------
            Item {
                id: stage
                Layout.fillWidth: true
                Layout.fillHeight: true

                MouseArea {
                    anchors.fill: parent
                    onClicked: lb.close()          // click the backdrop to close
                }
                Flickable {
                    id: flick
                    anchors.fill: parent
                    anchors.topMargin: 52
                    anchors.bottomMargin: 70
                    contentWidth: Math.max(width, img.implicitWidth * lb.effScale + 48)
                    contentHeight: Math.max(height, img.implicitHeight * lb.effScale + 24)
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentWidth > width || contentHeight > height
                    ScrollBar.vertical: AppScrollBar {}
                    ScrollBar.horizontal: AppScrollBar {}
                    onContentWidthChanged: contentX = Math.max(0, (contentWidth - width) / 2)
                    onContentHeightChanged: contentY = Math.max(0, (contentHeight - height) / 2)

                    Image {
                        id: img
                        source: lb.shot.boxed ? lb.boxedSource : lb.shot.path ? Ui.fileUrl(lb.shot.path) : ""
                        asynchronous: true
                        cache: false
                        smooth: true
                        mipmap: lb.effScale < 1
                        width: implicitWidth * lb.effScale
                        height: implicitHeight * lb.effScale
                        x: (flick.contentWidth - width) / 2
                        y: (flick.contentHeight - height) / 2
                        opacity: status === Image.Ready ? 1 : 0
                        Behavior on opacity { NumberAnimation { duration: Theme.dur } }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: -1
                            color: "transparent"
                            border.color: Theme.alpha("#ffffff", 0.08)
                        }
                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton
                            onDoubleClicked: lb.zoom > 0 ? (lb.zoom = 0) : lb.setZoom(1)
                        }
                    }
                }
                WheelHandler {
                    target: null
                    acceptedModifiers: Qt.NoModifier | Qt.ControlModifier
                    onWheel: (ev) => lb.zoomBy(ev.angleDelta.y > 0 ? 1.12 : 1 / 1.12)
                }
                Spinner {
                    anchors.centerIn: parent
                    visible: img.status === Image.Loading || (lb.shot.boxed === true && lb.boxedSource === "" && !lb.boxedFailed)
                    size: 22
                    color: Theme.textMuted
                }
                Column {
                    anchors.centerIn: parent
                    visible: img.status === Image.Error || lb.boxedFailed
                    spacing: 8
                    Icon { anchors.horizontalCenter: parent.horizontalCenter; name: "alert-triangle"; size: 22; color: Theme.textMuted }
                    Text { text: "Couldn't load this image"; color: Theme.textMuted; font.pixelSize: 13 }
                }

                // prev / next
                Repeater {
                    model: [-1, 1]
                    delegate: AbstractButton {
                        id: nav
                        required property int modelData
                        visible: lb.shots.length > 1
                        anchors.verticalCenter: parent.verticalCenter
                        x: modelData < 0 ? 20 : stage.width - width - 20
                        width: 44
                        height: 44
                        hoverEnabled: true
                        onClicked: lb.step(modelData)
                        background: Rectangle {
                            radius: Theme.rad(22)
                            color: Qt.rgba(0.1, 0.1, 0.12, nav.hovered ? 0.92 : 0.7)
                            border.color: Theme.alpha("#ffffff", nav.hovered ? 0.2 : 0.1)
                        }
                        contentItem: Item {
                            Icon {
                                anchors.centerIn: parent
                                name: nav.modelData < 0 ? "arrow-left" : "arrow-right"
                                size: 18
                                color: nav.hovered ? "#ffffff" : Theme.textSecondary
                            }
                        }
                        Tip { visible: nav.hovered; text: nav.modelData < 0 ? "Previous" : "Next"; shortcut: nav.modelData < 0 ? "←" : "→" }
                    }
                }

                // zoom bar
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 20
                    width: zoomRow.implicitWidth + 12
                    height: 38
                    radius: Theme.rad(19)
                    color: Qt.rgba(0.08, 0.08, 0.1, 0.9)
                    border.color: Theme.alpha("#ffffff", 0.1)
                    Row {
                        id: zoomRow
                        anchors.centerIn: parent
                        spacing: 2
                        IconBtn { iconName: "zoom-out"; tip: "Zoom out  (−)"; onClicked: lb.zoomBy(0.8) }
                        AbstractButton {
                            id: pctBtn
                            width: 58
                            height: 28
                            hoverEnabled: true
                            onClicked: lb.zoom > 0 ? (lb.zoom = 0) : lb.setZoom(1)
                            background: Rectangle { radius: Theme.r2; color: pctBtn.hovered ? Theme.hover : "transparent" }
                            contentItem: Text {
                                text: Math.round(lb.effScale * 100) + "%"
                                color: Theme.text
                                font.pixelSize: 12
                                font.family: Theme.fontMono
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            Tip { visible: pctBtn.hovered; text: lb.zoom > 0 ? "Fit to window" : "Actual size"; shortcut: lb.zoom > 0 ? "0" : "1" }
                        }
                        IconBtn { iconName: "zoom-in"; tip: "Zoom in  (+)"; onClicked: lb.zoomBy(1.25) }
                        Rectangle { width: 1; height: 18; color: Theme.border; anchors.verticalCenter: parent.verticalCenter }
                        IconBtn { iconName: "maximize"; tip: "Fit"; shortcut: "0"; active: lb.zoom === 0; onClicked: lb.zoom = 0 }
                    }
                }

                // counter
                Rectangle {
                    visible: lb.shots.length > 1
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.margins: 18
                    width: counter.implicitWidth + 20
                    height: 26
                    radius: Theme.rad(13)
                    color: Qt.rgba(0.08, 0.08, 0.1, 0.9)
                    border.color: Theme.alpha("#ffffff", 0.1)
                    Text {
                        id: counter
                        anchors.centerIn: parent
                        text: (lb.index + 1) + " / " + lb.shots.length
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        font.family: Theme.fontMono
                    }
                }
            }

            // ---- info panel -------------------------------------------------------------------
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 320
                color: Theme.bgSidebar
                border.color: Theme.border
                MouseArea { anchors.fill: parent }   // swallow clicks

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 18
                    spacing: 14

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Icon { name: "image"; size: 15; color: Theme.textMuted }
                        Text {
                            Layout.fillWidth: true
                            text: lb.gallery ? "Screenshot" : "Image"
                            color: Theme.text
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        IconBtn { iconName: "x"; tip: "Close"; shortcut: "Esc"; onClicked: lb.close() }
                    }

                    FormRow {
                        visible: lb.gallery
                        label: "Caption"
                        hint: captionField.activeFocus ? "Enter to save" : ""
                        Field {
                            id: captionField
                            Layout.fillWidth: true
                            placeholderText: "Describe what this shows"
                            onAccepted: { lb.saveCaption(); scope.forceActiveFocus() }
                            onActiveFocusChanged: if (!activeFocus) lb.saveCaption()
                            Keys.onEscapePressed: { text = lb.shot.caption || ""; scope.forceActiveFocus() }
                        }
                    }

                    // agent
                    FormRow {
                        label: lb.gallery ? "Taken by" : "Read by"
                        AbstractButton {
                            id: agentBtn
                            Layout.fillWidth: true
                            implicitHeight: 44
                            enabled: lb.agent !== null
                            hoverEnabled: true
                            onClicked: { lb.openAgentRequested(lb.shot.agentId); lb.close() }
                            background: Rectangle {
                                radius: Theme.r3
                                color: agentBtn.hovered ? Theme.surfaceHover : Theme.surface
                                border.color: agentBtn.hovered ? Theme.borderStrong : Theme.border
                            }
                            contentItem: RowLayout {
                                spacing: 10
                                Item { Layout.preferredWidth: 2 }
                                EngineMark {
                                    visible: lb.agent !== null
                                    engine: lb.agent ? lb.agent.engine : "claude"
                                    role: lb.agent ? lb.agent.role : ""
                                    size: 24
                                }
                                Icon { visible: lb.agent === null; name: "bot"; size: 16; color: Theme.textFaint }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 0
                                    Text {
                                        Layout.fillWidth: true
                                        text: lb.agent ? lb.agent.name : (lb.shot.agentName || "Unknown agent")
                                        color: Theme.text
                                        font.pixelSize: 13
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: lb.agent ? Theme.statusLabel(lb.agent.status) + " · " + Theme.engineName(lb.agent.engine)
                                                       : lb.shot.agentId ? "No longer in the app" : "Added by hand"
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                }
                                Icon { visible: lb.agent !== null; name: "arrow-right"; size: 14; color: agentBtn.hovered ? Theme.text : Theme.textFaint }
                                Item { Layout.preferredWidth: 4 }
                            }
                        }
                    }

                    // details
                    GridLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        columns: 2
                        columnSpacing: 12
                        rowSpacing: 7
                        Repeater {
                            model: [
                                ["Project", Ui.fileName(lb.shot.projectPath || "") || "—"],
                                [lb.gallery ? "Taken" : "Read", Fmt.valid(lb.shot.createdAt) ? Qt.formatDateTime(new Date(lb.shot.createdAt), "ddd MMM d, HH:mm") + "  ·  " + Fmt.ago(lb.shot.createdAt) : "—"],
                                ["Size", [img.implicitWidth > 0 ? img.implicitWidth + " × " + img.implicitHeight : "",
                                          lb.shot.sizeBytes ? Fmt.bytes(lb.shot.sizeBytes) : ""].filter(v => v).join("  ·  ") || "—"],
                                ["File", (lb.gallery ? lb.shot.fileName : lb.shot.path) || ""]
                            ]
                            delegate: Item {
                                id: kv
                                required property var modelData
                                required property int index
                                Layout.columnSpan: 2
                                Layout.fillWidth: true
                                implicitHeight: kvRow.implicitHeight
                                RowLayout {
                                    id: kvRow
                                    width: parent.width
                                    spacing: 12
                                    Text {
                                        Layout.preferredWidth: 56
                                        Layout.alignment: Qt.AlignTop
                                        text: kv.modelData[0]
                                        color: Theme.textFaint
                                        font.pixelSize: 12
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: kv.modelData[1]
                                        color: Theme.textSecondary
                                        font.pixelSize: 12
                                        font.family: kv.index === 3 ? Theme.fontMono : Theme.fontSans
                                        wrapMode: kv.index === 3 ? Text.WrapAnywhere : Text.NoWrap
                                        elide: kv.index === 3 ? Text.ElideNone : Text.ElideRight
                                    }
                                }
                            }
                        }
                    }

                    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Btn {
                            Layout.fillWidth: true
                            iconName: "copy"
                            text: "Copy path"
                            onClicked: { App.copyToClipboard(lb.shot.path); Store.toast("Path copied", lb.shot.fileName, "", "success") }
                        }
                        RowLayout {
                            visible: !lb.shot.boxed // the box's path, not the host's
                            Layout.fillWidth: true
                            spacing: 6
                            Btn {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                iconName: "folder-open"
                                text: "Open folder"
                                onClicked: Qt.openUrlExternally(Ui.fileUrl(Ui.dirName(lb.shot.path)))
                            }
                            Btn {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                iconName: "external-link"
                                text: "Open file"
                                onClicked: Qt.openUrlExternally(Ui.fileUrl(lb.shot.path))
                            }
                        }
                        Btn {
                            visible: lb.gallery
                            Layout.fillWidth: true
                            variant: "danger"
                            iconName: "trash"
                            text: "Delete screenshot"
                            onClicked: lb.deleteRequested(lb.shot)
                        }
                    }

                    Item { Layout.fillHeight: true }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Repeater {
                            model: [
                                { keys: ["←", "→"], label: "browse" },
                                { keys: ["Wheel"], label: "zoom" },
                                { keys: ["0", "1"], label: "fit · 100%" }
                            ]
                            delegate: Row {
                                id: hintRow
                                required property var modelData
                                spacing: 3
                                Repeater {
                                    model: hintRow.modelData.keys
                                    delegate: Kbd {
                                        required property string modelData
                                        keys: modelData
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                                Text {
                                    text: " " + hintRow.modelData.label
                                    color: Theme.textFaint
                                    font.pixelSize: 11
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
