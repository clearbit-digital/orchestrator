import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// Ctrl+P: pick the project the sidebar shows (pinned first), "All projects", or add one.
Popup {
    id: pp
    width: 340
    padding: 0
    focus: true
    scale: Store.uiScale
    transformOrigin: Popup.TopLeft
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    property int current: 0
    property var rows: []

    function refilter() {
        const q = search.text.trim()
        const out = []
        if (q === "" || Ui.fuzzyScore(q, "all projects") >= 0)
            out.push({ kind: "all", group: "", path: "", name: "All projects", pinned: false })
        let projs = Store.projects.map(g => ({ kind: "project", group: g.pinned ? "Pinned" : "Projects",
                                              path: g.path, name: g.name, pinned: g.pinned, count: g.agents.length }))
        if (q !== "") {
            projs = projs.map(r => ({ r: r, score: Math.max(Ui.fuzzyScore(q, r.name) + 40, Ui.fuzzyScore(q, r.name + " " + r.path)) }))
                         .filter(x => x.score >= 0)
                         .sort((a, b) => (b.r.pinned - a.r.pinned) || (b.score - a.score))
                         .map(x => x.r)
        }
        // basebox: every box with a project folder is a project, added or not (choosing one adds it)
        let boxes = []
        if (App.boxes.enabled) {
            boxes = (App.boxes.boxes || []).filter(b => b.path !== "" && !Store.projects.some(g => g.path === b.path))
                .map(b => ({ kind: "box", group: "Boxes", path: b.path, name: b.id, pinned: false, count: 0, box: b.id }))
            if (q !== "")
                boxes = boxes.filter(r => Ui.fuzzyScore(q, r.name + " " + r.path) >= 0)
        }
        rows = out.concat(projs).concat(boxes)
        let idx = rows.findIndex(r => Store.allProjects ? r.kind === "all" : r.path === Store.currentProject)
        if (q !== "") idx = rows.length > 1 && rows[0].kind === "all" ? 1 : 0
        current = Math.max(0, idx)
        list.positionViewAtIndex(current, ListView.Contain)
    }
    function choose(i) {
        const r = rows[i]
        if (!r) return
        close()
        if (r.kind === "all") {
            Store.showAllProjects()
        } else if (r.kind === "box") {
            App.boxes.useBox(r.path, r.box)
            App.workspace.pinProject(r.path)
            Store.selectProject(r.path)
        } else {
            Store.selectProject(r.path)
        }
    }

    Connections {
        target: Store
        function onProjectsChanged() { if (pp.visible) pp.refilter() }
    }
    onAboutToShow: { search.text = ""; refilter() }
    onOpened: search.forceActiveFocus()

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.98; to: Store.uiScale; duration: 130; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }

    FolderDialog {
        id: addDialog
        title: "Add a project folder"
        currentFolder: Ui.fileUrl(App.homePath())
        onAccepted: {
            const p = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
            const root = App.workspace.projectFor(p) || p
            App.workspace.pinProject(root)
            Store.selectProject(root)
            Store.toast("Project added", App.shortenPath(root) + " is pinned to the switcher", "", "success")
        }
    }

    background: Rectangle {
        color: Theme.surfaceRaised
        radius: Theme.r4
        border.color: Theme.borderStrong
        Shadow { radius: Theme.r4; layers: 6; strength: 0.07; offsetY: 6 }
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 42
            Layout.leftMargin: 12
            Layout.rightMargin: 10
            spacing: 8
            Icon { name: "search"; size: 15; color: Theme.textMuted }
            TextField {
                id: search
                Layout.fillWidth: true
                background: null
                leftPadding: 0
                color: Theme.text
                font.pixelSize: 13
                placeholderText: "Switch project…"
                placeholderTextColor: Theme.textFaint
                selectionColor: Theme.alpha(Theme.accent, 0.45)
                onTextChanged: pp.refilter()
                Keys.onPressed: (e) => {
                    if (e.key === Qt.Key_Down) { pp.current = Math.min(pp.rows.length - 1, pp.current + 1); list.positionViewAtIndex(pp.current, ListView.Contain); e.accepted = true }
                    else if (e.key === Qt.Key_Up) { pp.current = Math.max(0, pp.current - 1); list.positionViewAtIndex(pp.current, ListView.Contain); e.accepted = true }
                    else if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) { pp.choose(pp.current); e.accepted = true }
                    else if (e.key === Qt.Key_P && (e.modifiers & Qt.ControlModifier)) { pp.close(); e.accepted = true }
                }
            }
            Kbd { keys: "Esc" }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 380)
            Layout.topMargin: 4
            Layout.bottomMargin: 4
            clip: true
            model: pp.rows
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            delegate: Item {
                id: row
                required property var modelData
                required property int index
                readonly property bool isAll: modelData.kind === "all"
                readonly property bool isCurrent: index === pp.current
                readonly property bool selectedNow: isAll ? Store.allProjects : (!Store.allProjects && modelData.path === Store.currentProject)
                readonly property bool showHeader: !isAll && (index === 0 || pp.rows[index - 1].group !== modelData.group)
                readonly property int attn: isAll ? 0 : (Store.attention[modelData.path] || 0)
                readonly property int busy: isAll ? 0 : Store.busyIn(modelData.path)
                width: list.width
                height: (isAll ? 40 : 44) + (showHeader ? 24 : 0)

                Text {
                    visible: row.showHeader
                    x: 14
                    y: 8
                    text: row.modelData.group.toUpperCase()
                    color: Theme.textFaint
                    font.pixelSize: 10
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.9
                }
                Rectangle {
                    id: hl
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: 5
                    anchors.rightMargin: 5
                    height: row.isAll ? 40 : 44
                    radius: Theme.r3
                    color: row.isCurrent ? Theme.selected : "transparent"
                }
                MouseArea {
                    anchors.fill: hl
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: pp.current = row.index
                    onClicked: pp.choose(row.index)
                }
                RowLayout {
                    anchors.fill: hl
                    anchors.leftMargin: 9
                    anchors.rightMargin: 10
                    spacing: 10
                    ProjectTile {
                        name: row.modelData.name
                        iconName: row.isAll ? "layers" : row.modelData.kind === "box" ? "package" : ""
                        size: 26
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 5
                            Text {
                                Layout.fillWidth: true
                                Layout.maximumWidth: Math.ceil(implicitWidth)
                                text: row.modelData.name
                                color: Theme.text
                                font.pixelSize: 13
                                font.weight: row.selectedNow ? Font.DemiBold : Font.Medium
                                elide: Text.ElideRight
                            }
                            Icon { visible: row.modelData.pinned; name: "pin"; size: 11; color: Theme.textFaint }
                            Item { Layout.fillWidth: true }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: row.isAll ? "Every project, grouped" : App.shortenPath(row.modelData.path)
                            color: Theme.textFaint
                            font.pixelSize: 11
                            font.family: row.isAll ? Theme.fontSans : Theme.fontMono
                            elide: Text.ElideMiddle
                        }
                    }
                    Row {
                        visible: !row.isAll
                        spacing: 6
                        Layout.alignment: Qt.AlignVCenter
                        Rectangle {
                            visible: row.busy > 0
                            width: 7; height: 7; radius: Theme.rad(3.5)
                            color: Theme.busy
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        CountBadge {
                            count: row.attn
                            tint: Theme.warning
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            text: row.isAll ? "" : row.modelData.kind === "box" ? "add" : String(row.modelData.count)
                            color: Theme.textFaint
                            font.pixelSize: 11
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                    Item {
                        id: unpinBtn
                        visible: row.modelData.kind === "project" && row.modelData.pinned
                        opacity: row.isCurrent || unpinMouse.containsMouse ? 1 : 0
                        implicitWidth: 22
                        implicitHeight: 22
                        Layout.alignment: Qt.AlignVCenter
                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.r3
                            color: unpinMouse.containsMouse ? Theme.selected : "transparent"
                        }
                        Icon { anchors.centerIn: parent; name: "x"; size: 11; color: "white" }
                        MouseArea {
                            id: unpinMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: App.workspace.unpinProject(row.modelData.path)
                        }
                        ToolTip.visible: unpinMouse.containsMouse
                        ToolTip.text: "Unpin project"
                    }
                    Icon {
                        name: "check"
                        size: 14
                        color: Theme.accent
                        opacity: row.selectedNow ? 1 : 0
                    }
                }
            }

            EmptyState {
                visible: list.count === 0
                anchors.centerIn: parent
                width: 260
                iconName: "folder"
                title: "No projects match"
                body: "Add a folder below to pin it here."
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
        MouseArea {
            id: addRow
            Layout.fillWidth: true
            Layout.preferredHeight: 38
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            // with basebox a project is a box: pick or create one (AddProjectDialog), not just a folder
            onClicked: { pp.close(); if (App.boxes.enabled) Store.addProjectRequested(); else addDialog.open() }
            Rectangle {
                anchors.fill: parent
                anchors.margins: 4
                radius: Theme.r2
                color: addRow.containsMouse ? Theme.hover : "transparent"
            }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                spacing: 9
                Icon { name: "plus"; size: 15; color: Theme.textMuted }
                Text { Layout.fillWidth: true; text: "Add project…"; color: Theme.textSecondary; font.pixelSize: 13 }
                Text { text: App.boxes.enabled ? "a box" : "pins a folder"; color: Theme.textFaint; font.pixelSize: 11 }
            }
        }
    }
}
