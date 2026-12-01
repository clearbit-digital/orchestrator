pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Screenshot gallery: project chips, agent filter and caption search; thumbnails grouped by day
// (virtualised rows, async thumbnails); lightbox; "Ask an agent for screenshots…".
//   ScreenshotsPage { onOpenAgentRequested: (id) => Store.openAgentId(id) }
Rectangle {
    id: page
    color: Theme.paneBg

    signal openAgentRequested(string agentId)
    signal closeRequested()
    property bool showClose: false

    property string project: ""               // "" = all projects
    property string agentKey: ""              // "" = all agents (agentId, or "name:<agentName>")
    property int density: 1                   // 0 small · 1 medium · 2 large
    property var shots: []
    readonly property int gap: 12
    readonly property string query: searchField.text.trim().toLowerCase()

    function reload() { shots = App.workspace.screenshots("") }
    function keyOf(s) { return s.agentId ? s.agentId : "name:" + (s.agentName || "") }
    function selectProject(p) { project = p; agentKey = "" }
    function openLightbox(i) { lightbox.openAt(i) }
    function askForScreenshots(agentId) { askDialog.openFor(project, agentId || "") }

    readonly property var projectChips: {
        const counts = {}
        for (const s of shots) counts[s.projectPath] = (counts[s.projectPath] || 0) + 1
        const paths = App.workspace.projects.map(p => p.path)
        for (const p in counts) if (paths.indexOf(p) < 0) paths.push(p)
        return paths.map(p => ({ path: p, name: Ui.fileName(p) || p, count: counts[p] || 0 }))
                    .sort((a, b) => b.count - a.count || a.name.localeCompare(b.name))
    }
    readonly property var inProject: project === "" ? shots : shots.filter(s => s.projectPath === project)
    readonly property var agentNames: {
        const seen = {}
        for (const s of inProject) {
            const k = keyOf(s)
            if (!seen[k]) seen[k] = s.agentName || "Unknown agent"
        }
        return seen
    }
    readonly property var agentChoices: [""].concat(Object.keys(agentNames))
    readonly property var filtered: inProject.filter(s =>
        (agentKey === "" || keyOf(s) === agentKey)
        && (query === "" || ((s.caption || "") + " " + s.fileName + " " + (s.agentName || "")).toLowerCase().indexOf(query) >= 0))

    readonly property int minCard: [190, 250, 340][density]
    readonly property int columns: Math.max(1, Math.floor((list.width + gap) / (minCard + gap)))
    readonly property real cardWidth: (list.width - (columns - 1) * gap) / columns
    readonly property var rows: {
        const out = []
        let day = "", bucket = []
        const flush = () => {
            for (let i = 0; i < bucket.length; i += columns) out.push({ type: "row", items: bucket.slice(i, i + columns) })
            bucket = []
        }
        for (let i = 0; i < filtered.length; ++i) {
            const s = filtered[i]
            const d = Fmt.valid(s.createdAt) ? new Date(s.createdAt) : new Date(0)
            const k = Qt.formatDate(d, "yyyy-MM-dd")
            if (k !== day) {
                flush()
                day = k
                out.push({ type: "day", label: dayLabel(d), date: d, count: 0 })
            }
            bucket.push({ shot: s, index: i })
        }
        flush()
        // per-day counts
        let header = null
        for (const r of out) {
            if (r.type === "day") { header = r; header.count = 0 }
            else header.count += r.items.length
        }
        return out
    }

    function dayLabel(d) {
        const now = Fmt.now
        const start = new Date(now.getFullYear(), now.getMonth(), now.getDate())
        const diff = Math.round((start - new Date(d.getFullYear(), d.getMonth(), d.getDate())) / 86400000)
        if (diff <= 0) return "Today"
        if (diff === 1) return "Yesterday"
        if (diff < 7) return Qt.formatDate(d, "dddd")
        return Qt.formatDate(d, d.getFullYear() === now.getFullYear() ? "MMMM d" : "MMMM d, yyyy")
    }

    Component.onCompleted: reload()
    onVisibleChanged: if (visible) reload()
    Timer {
        id: reloadTimer
        interval: 200
        onTriggered: page.reload()
    }
    Connections {
        target: App.workspace
        function onScreenshotsChanged(projectPath) { reloadTimer.restart() }
        function onProjectsChanged() { reloadTimer.restart() }
    }

    ScreenshotLightbox {
        id: lightbox
        shots: page.filtered
        onOpenAgentRequested: (id) => page.openAgentRequested(id)
        onDeleteRequested: (s) => page.confirmDelete(s)
    }
    RequestScreenshotsDialog { id: askDialog }
    property var pendingDelete: null
    function confirmDelete(s) {
        pendingDelete = s
        deleteDialog.open()
    }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete screenshot?"
        message: "The image file is removed from the gallery folder."
        detail: page.pendingDelete ? page.pendingDelete.fileName : ""
        confirmText: "Delete"
        confirmIcon: "trash"
        onConfirmed: {
            const s = page.pendingDelete
            close()
            if (!s) return
            App.workspace.deleteScreenshot(s.path)   // emits screenshotsChanged → reload
            page.pendingDelete = null
            Store.toast("Screenshot deleted", s.caption || s.fileName, "", "info")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- page header ---------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 67
            Layout.leftMargin: 20
            Layout.rightMargin: 14
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                radius: Theme.rad(9)
                color: Theme.alpha(Theme.info, 0.14)
                border.color: Theme.alpha(Theme.info, 0.3)
                Icon { anchors.centerIn: parent; name: "images"; size: 17; color: Theme.info }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Screenshots"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: page.shots.length > 0
                          ? Fmt.plural(page.shots.length, "screenshot") + " saved by your agents across " + Fmt.plural(page.projectChips.filter(p => p.count > 0).length, "project")
                          : "Captured by your agents while they work, one folder per project"
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Segmented {
                visible: page.shots.length > 0
                stretch: false
                segmentHeight: 24
                options: [{ value: 0, label: "S" }, { value: 1, label: "M" }, { value: 2, label: "L" }]
                value: page.density
                onActivated: (v) => { page.density = v; value = Qt.binding(() => page.density) }
            }
            IconBtn {
                boxSize: 32
                iconName: "folder-open"
                tip: page.project !== "" ? "Open " + Ui.fileName(page.project) + "'s screenshot folder" : "Open the screenshots folder"
                onClicked: Qt.openUrlExternally(Ui.fileUrl(page.project !== "" ? App.workspace.screenshotDir(page.project)
                                                                                 : Ui.dirName(App.workspace.screenshotDir(App.defaultCwd))))
            }
            Btn {
                variant: "primary"
                iconName: "camera"
                text: "Ask an agent…"
                tipText: "Ask an agent to take screenshots of something"
                onClicked: page.askForScreenshots("")
            }
            IconBtn {
                visible: page.showClose
                iconName: "x"
                tip: "Close"
                onClicked: page.closeRequested()
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        // ---- filters -------------------------------------------------------------------------
        RowLayout {
            visible: page.shots.length > 0
            Layout.fillWidth: true
            Layout.leftMargin: 20
            Layout.rightMargin: 16
            Layout.topMargin: 12
            Layout.bottomMargin: 4
            spacing: 10

            Flickable {
                Layout.fillWidth: true
                Layout.preferredHeight: 30
                contentWidth: chips.implicitWidth
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: contentWidth > width
                Row {
                    id: chips
                    spacing: 6
                    Repeater {
                        model: [{ path: "", name: "All projects", count: page.shots.length }].concat(page.projectChips)
                        delegate: AbstractButton {
                            id: chip
                            required property var modelData
                            readonly property bool on: page.project === modelData.path
                            implicitHeight: 28
                            implicitWidth: chipRow.implicitWidth + 22
                            hoverEnabled: true
                            onClicked: page.selectProject(modelData.path)
                            background: Rectangle {
                                radius: Theme.rad(14)
                                color: chip.on ? Theme.alpha(Theme.info, 0.14) : chip.hovered ? Theme.hover : "transparent"
                                border.color: chip.on ? Theme.alpha(Theme.info, 0.42) : chip.hovered ? Theme.borderStrong : Theme.border
                                Behavior on color { ColorAnimation { duration: Theme.durFast } }
                            }
                            contentItem: Item {
                                Row {
                                    id: chipRow
                                    anchors.centerIn: parent
                                    spacing: 6
                                    Icon {
                                        name: chip.modelData.path === "" ? "layout-grid" : "folder"
                                        size: 12
                                        color: chip.on ? Theme.info : Theme.textFaint
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                    Text {
                                        width: Math.min(implicitWidth, 200)
                                        elide: Text.ElideRight
                                        text: chip.modelData.name
                                        color: chip.on ? Theme.text : chip.modelData.count > 0 ? Theme.textSecondary : Theme.textFaint
                                        font.pixelSize: 12
                                        font.weight: chip.on ? Font.DemiBold : Font.Medium
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                    Text {
                                        text: chip.modelData.count
                                        color: chip.on ? Theme.info : Theme.textFaint
                                        font.pixelSize: 11
                                        font.family: Theme.fontMono
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Combo {
                id: agentCombo
                Layout.preferredWidth: 190
                iconName: "bot"
                model: page.agentChoices
                popupWidth: 240
                labelFn: (v) => v === "" ? "All agents" : (page.agentNames[v] || "Unknown agent")
                hintFn: (v) => {
                    if (v === "") return ""
                    const n = page.inProject.filter(s => page.keyOf(s) === v).length
                    return Fmt.plural(n, "screenshot")
                }
                currentIndex: Math.max(0, page.agentChoices.indexOf(page.agentKey))
                onActivated: (i) => {
                    page.agentKey = page.agentChoices[i]
                    currentIndex = Qt.binding(() => Math.max(0, page.agentChoices.indexOf(page.agentKey)))
                }
            }
            Field {
                id: searchField
                Layout.preferredWidth: 220
                iconName: "search"
                placeholderText: "Search captions"
                Keys.onEscapePressed: text = ""
            }
        }

        // ---- grid ----------------------------------------------------------------------------
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: list
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 16
                visible: page.filtered.length > 0
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                cacheBuffer: 600
                bottomMargin: 24
                model: page.rows
                delegate: Loader {
                    id: rowLd
                    required property var modelData
                    required property int index
                    width: list.width - 4
                    sourceComponent: modelData.type === "day" ? dayC : rowC
                    Component {
                        id: dayC
                        Item {
                            height: rowLd.index === 0 ? 34 : 50
                            RowLayout {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                anchors.bottomMargin: 10
                                spacing: 8
                                Text {
                                    text: rowLd.modelData.label
                                    color: Theme.text
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    text: rowLd.modelData.label === "Today" || rowLd.modelData.label === "Yesterday"
                                          ? Qt.formatDate(rowLd.modelData.date, "MMM d") : ""
                                    color: Theme.textFaint
                                    font.pixelSize: 12
                                }
                                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSoft }
                                Text {
                                    text: rowLd.modelData.count
                                    color: Theme.textFaint
                                    font.pixelSize: 11
                                    font.family: Theme.fontMono
                                }
                            }
                        }
                    }
                    Component {
                        id: rowC
                        Item {
                            height: thumbs.height + page.gap
                            Row {
                                id: thumbs
                                spacing: page.gap
                                Repeater {
                                    model: rowLd.modelData.items
                                    delegate: ScreenshotThumb {
                                        required property var modelData
                                        width: page.cardWidth
                                        shot: modelData.shot
                                        showProject: page.project === ""
                                        onOpenRequested: lightbox.openAt(modelData.index)
                                        onDeleteRequested: page.confirmDelete(modelData.shot)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // no matches
            ColumnLayout {
                visible: page.shots.length > 0 && page.filtered.length === 0
                anchors.horizontalCenter: parent.horizontalCenter
                y: Math.max(24, parent.height * 0.2)
                width: Math.min(400, parent.width - 48)
                spacing: 8
                EmptyState {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: parent.width
                    iconName: page.inProject.length === 0 ? "camera" : "search"
                    title: page.inProject.length === 0 ? "No screenshots in " + Ui.fileName(page.project) + " yet" : "No screenshots match"
                    body: page.inProject.length === 0
                          ? "Agents working in this project save them to " + App.shortenPath(App.workspace.screenshotDir(page.project)) + "."
                          : "Try another agent or search term."
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 8
                    spacing: 8
                    Btn {
                        visible: page.inProject.length > 0
                        text: "Clear filters"
                        onClicked: { page.agentKey = ""; searchField.text = "" }
                    }
                    Btn {
                        visible: page.inProject.length === 0
                        variant: "primary"
                        iconName: "camera"
                        text: "Ask an agent…"
                        onClicked: page.askForScreenshots("")
                    }
                }
            }

            ScreenshotsIntro {
                anchors.fill: parent
                visible: page.shots.length === 0
                folder: App.shortenPath(Ui.dirName(App.workspace.screenshotDir(App.defaultCwd)))
                onAskRequested: page.askForScreenshots("")
                onOpenFolderRequested: Qt.openUrlExternally(Ui.fileUrl(Ui.dirName(App.workspace.screenshotDir(App.defaultCwd))))
            }
        }
    }
}
