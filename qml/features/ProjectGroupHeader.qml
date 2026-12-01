pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Sidebar group header for a project (an entry of App.workspace.projects):
// chevron · folder · name · branch chip · pin · context indicator · busy/waiting counts · + · ⋯
// Click toggles, right-click or "⋯" opens ProjectContextMenu.
Item {
    id: ph
    // {path, name, isGit, branch, agentCount, busyCount, waitingCount, hasContext, pinned}
    property var project: ({})
    // Collapse state. With a collapseKey it's persisted in Store (same key as the
    // stock ProjectHeader: "proj:<path>"); clear collapseKey to own it locally.
    property string collapseKey: path !== "" ? "proj:" + path : ""
    property bool expanded: collapseKey !== "" ? !Store.isCollapsed(collapseKey) : true
    property bool showAddButton: true

    readonly property string path: project && project.path ? project.path : ""
    readonly property string name: project && project.name ? project.name : (Ui.fileName(path) || App.shortenPath(path) || "~")
    readonly property string branch: project && project.branch ? project.branch : ""
    readonly property int count: project && project.agentCount ? project.agentCount : 0
    readonly property int busy: project && project.busyCount ? project.busyCount : 0
    readonly property int waiting: project && project.waitingCount ? project.waitingCount : 0
    readonly property bool hasContext: project ? project.hasContext === true : false
    readonly property bool pinned: project ? project.pinned === true : false
    readonly property ProjectContextMenu menu: menuLoader.item as ProjectContextMenu
    readonly property bool menuOpen: menu ? menu.visible : false
    readonly property bool hovered: ma.containsMouse || moreBtn.hovered || addBtn.hovered || ctxBtn.hovered

    signal toggled(bool expanded)
    signal newAgentRequested(string path)
    signal editContextRequested(string path)
    signal workflowBuilderRequested(string path)
    signal overviewRequested(string path)
    signal agentStarted(var agent)

    width: parent ? parent.width : 240
    height: 32

    function toggle() {
        if (collapseKey !== "") Store.toggleCollapsed(collapseKey)
        else expanded = !expanded
        toggled(expanded)
    }
    function openMenu(item, x, y) {
        menuLoader.active = true
        if (!ph.menu) return
        if (item) ph.menu.popup(item, x, y)
        else ph.menu.popup()
    }

    Loader {
        id: menuLoader
        active: false
        sourceComponent: ProjectContextMenu {
            project: ph.project
            onNewAgentRequested: (p) => ph.newAgentRequested(p)
            onEditContextRequested: (p) => ph.editContextRequested(p)
            onWorkflowBuilderRequested: (p) => ph.workflowBuilderRequested(p)
            onOverviewRequested: (p) => ph.overviewRequested(p)
            onAgentStarted: (a) => ph.agentStarted(a)
        }
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton) ph.openMenu(null)
            else ph.toggle()
        }
        Rectangle {
            anchors.fill: parent
            radius: Theme.r2
            color: ph.menuOpen ? Theme.selected : ma.containsMouse ? Theme.hover : "transparent"
            Behavior on color { ColorAnimation { duration: Theme.durFast } }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 12
        spacing: 0

        Icon {
            name: "chevron-right"
            size: 12
            color: ph.hovered ? Theme.textMuted : Theme.textFaint
            rotation: ph.expanded ? 90 : 0
            Behavior on rotation { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
        }
        Icon {
            Layout.leftMargin: 6
            name: ph.expanded ? "folder-open" : "folder"
            size: 15
            color: ph.hovered ? Theme.textSecondary : Theme.textMuted
            // pinned projects get a small pin badge on the folder
            Rectangle {
                visible: ph.pinned
                x: parent.width - 6
                y: -3
                width: 11; height: 11; radius: Theme.rad(5.5)
                color: Theme.bgSidebar
                Icon { anchors.centerIn: parent; name: "pin"; size: 9; color: Theme.textSecondary }
            }
        }
        // name + branch chip share whatever the trailing controls leave (it can shrink to 0,
        // so long names/branches never push "+"/"⋯" off the edge). When tight the chip gives
        // way first (down to just its icon) while the name keeps up to 96px; with no room
        // for even that, the chip is dropped.
        Item {
            id: label
            readonly property real nameFull: nameText.implicitWidth
            readonly property real chipFull: Math.min(branchText.implicitWidth + 24, 104)
            readonly property real chipMin: 21   // icon only
            readonly property bool showChip: ph.branch !== "" && width - 7 - chipMin >= Math.min(nameFull, 40)
            readonly property real nameW: showChip
                ? Math.min(nameFull, Math.max(Math.min(nameFull, 96), width - 7 - chipFull), width - 7 - chipMin)
                : Math.min(nameFull, width)
            // icon only rather than a lone "…" when the branch text can't show a few chars
            readonly property real chipW: width - 7 - nameW - 24 >= Math.min(branchText.implicitWidth, 20)
                ? Math.min(chipFull, width - 7 - nameW) : chipMin
            Layout.leftMargin: 8
            Layout.fillWidth: true
            Layout.maximumWidth: Math.ceil(implicitWidth)
            implicitWidth: nameFull + (ph.branch !== "" ? 7 + chipFull : 0)
            implicitHeight: 18

            Text {
                id: nameText
                width: label.nameW
                anchors.verticalCenter: parent.verticalCenter
                text: ph.name
                color: ph.hovered ? Theme.text : Theme.textSecondary
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Rectangle {
                id: branchChip
                visible: label.showChip
                x: label.nameW + 7
                width: label.chipW
                height: 18
                anchors.verticalCenter: parent.verticalCenter
                radius: Theme.rad(5)
                color: Theme.alpha("#ffffff", 0.035)
                border.color: Theme.border
                clip: true
                Row {
                    id: branchRow
                    x: 5
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 3
                    Icon { name: "git-branch"; size: 11; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        id: branchText
                        width: Math.max(0, Math.min(implicitWidth, branchChip.width - 10 - 14))
                        visible: width > 0
                        text: ph.branch
                        color: Theme.textMuted
                        font.pixelSize: 11
                        font.family: Theme.fontMono
                        elide: Text.ElideRight
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }
        }
        Item { Layout.fillWidth: true; Layout.minimumWidth: 6 }

        // context indicator
        IconBtn {
            id: ctxBtn
            visible: ph.hasContext
            boxSize: 20
            iconSize: 12
            iconName: "book-open"
            iconColor: hovered ? Theme.text : Theme.alpha(Theme.accent, 0.85)
            tip: "Project context is set — edit"
            onClicked: ph.editContextRequested(ph.path)
        }

        // counts: live dots while something is happening, plain total otherwise
        Row {
            Layout.leftMargin: 4
            spacing: 8
            visible: !ph.hovered || ph.busy + ph.waiting > 0
            Row {
                visible: ph.waiting > 0
                spacing: 4
                StatusDot { status: "waiting"; size: 6; anchors.verticalCenter: parent.verticalCenter }
                Text { text: ph.waiting; color: Theme.warning; font.pixelSize: 11; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
            }
            Row {
                visible: ph.busy > 0
                spacing: 4
                StatusDot { status: "busy"; size: 6; anchors.verticalCenter: parent.verticalCenter }
                Text { text: ph.busy; color: Theme.busy; font.pixelSize: 11; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
            }
            Text {
                visible: ph.busy + ph.waiting === 0
                text: ph.count > 0 ? String(ph.count) : ""
                color: Theme.textFaint
                font.pixelSize: 11
            }
        }

        IconBtn {
            id: addBtn
            visible: ph.showAddButton && (ph.hovered || ph.menuOpen)
            Layout.leftMargin: 4
            boxSize: 22
            iconSize: 14
            iconName: "plus"
            tip: "New agent in " + ph.name
            onClicked: ph.newAgentRequested(ph.path)
        }
        IconBtn {
            id: moreBtn
            visible: ph.hovered || ph.menuOpen
            boxSize: 22
            iconSize: 14
            iconName: "more"
            active: ph.menuOpen
            tip: "Project actions"
            onClicked: ph.openMenu(moreBtn, 0, moreBtn.height + 4)
        }
    }
}
