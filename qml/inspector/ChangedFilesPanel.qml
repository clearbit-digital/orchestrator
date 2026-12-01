import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Files the agent has edited or written in this session, newest first.
Flickable {
    id: cf
    property var agent: null

    property var files: []
    // One file's diff is open at a time (the rows are compact; a wall of diffs is unreadable).
    property string openPath: ""
    readonly property int totalAdded: files.reduce((n, f) => n + f.added, 0)
    readonly property int totalRemoved: files.reduce((n, f) => n + f.removed, 0)

    function refresh() { files = agent ? agent.transcript.changedFiles() : [] }
    // "Open diff": toggle the row's diff, then bring it into view if it's off-screen.
    function toggleDiff(path) {
        openPath = openPath === path ? "" : path
        if (openPath !== "")
            Qt.callLater(revealRow, openPath)
    }
    function revealRow(path) {
        for (let i = 0; i < col.children.length; ++i) {
            const r = col.children[i]
            if (r.filePath !== path)
                continue
            const top = r.mapToItem(contentItem, 0, 0).y
            if (top < contentY || top + r.height > contentY + height)
                contentY = Math.max(0, Math.min(Math.max(0, contentHeight - height), top - 8))
            return
        }
    }
    onAgentChanged: refresh()
    Component.onCompleted: refresh()

    // Tool calls stream in and finish in place, so coalesce bursts of changes into one rescan.
    Timer { id: debounce; interval: 250; onTriggered: cf.refresh() }
    Connections {
        target: cf.agent ? cf.agent.transcript : null
        function onCountChanged() { debounce.restart() }
        function onDataChanged() { debounce.restart() }
        function onModelReset() { debounce.restart() }
    }

    contentHeight: col.implicitHeight + 24
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    ColumnLayout {
        id: col
        x: 16
        y: 14
        width: cf.width - 32
        spacing: 6

        SectionHeader {
            Layout.fillWidth: true
            text: "Changed files"
            detail: cf.files.length > 0 ? Fmt.plural(cf.files.length, "file") : ""
        }
        RowLayout {
            visible: cf.files.length > 0
            Layout.fillWidth: true
            spacing: 8
            Text { text: "+" + cf.totalAdded; color: Theme.success; font.pixelSize: 12; font.family: Theme.fontMono }
            Text { text: "−" + cf.totalRemoved; color: Theme.danger; font.pixelSize: 12; font.family: Theme.fontMono }
            Text {
                text: "lines, from the agent's edit and write tools"
                color: Theme.textFaint
                font.pixelSize: 11
            }
        }

        Repeater {
            model: cf.files
            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property string filePath: modelData.path
                readonly property bool open: cf.openPath === filePath
                Layout.fillWidth: true
                implicitHeight: rowCol.implicitHeight + 14
                radius: Theme.r3
                color: hover.hovered ? Theme.surfaceHover : Theme.surface
                border.color: Theme.border

                function copyPath() {
                    App.copyToClipboard(row.modelData.path)
                    Store.toast("Path copied", row.modelData.path, "", "success")
                }

                // The row's whole area shows hover; only the header (the title + path lines) toggles the
                // diff, so the buttons and the diff itself underneath stay clickable.
                HoverHandler { id: hover }
                MouseArea {
                    id: ma
                    anchors.top: parent.top
                    width: parent.width
                    height: header.height
                    cursorShape: Qt.PointingHandCursor
                    onClicked: cf.toggleDiff(row.filePath)
                }
                ColumnLayout {
                    id: rowCol
                    x: 10
                    y: 7
                    width: parent.width - 20
                    spacing: 2
                    RowLayout {
                        id: header
                        Layout.fillWidth: true
                        spacing: 6
                        Icon { name: row.modelData.written ? "file-plus" : "file-pen"; size: 13; color: Theme.textMuted }
                        Text {
                            Layout.fillWidth: true
                            text: row.modelData.path.split("/").pop()
                            color: Theme.text
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            elide: Text.ElideMiddle
                        }
                        Text { visible: row.modelData.added > 0; text: "+" + row.modelData.added; color: Theme.success; font.pixelSize: 12; font.family: Theme.fontMono }
                        Text { visible: row.modelData.removed > 0; text: "−" + row.modelData.removed; color: Theme.danger; font.pixelSize: 12; font.family: Theme.fontMono }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: App.shortenPath(row.modelData.path) + (row.modelData.edits > 1 ? "  ·  " + row.modelData.edits + " edits" : "")
                        color: Theme.textFaint
                        font.pixelSize: 11
                        font.family: Theme.fontMono
                        elide: Text.ElideMiddle
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        spacing: 2
                        visible: row.open || hover.hovered
                        IconBtn {
                            iconName: row.open ? "chevron-up" : "code"
                            tip: row.open ? "Hide diff" : "Show diff"
                            onClicked: cf.toggleDiff(row.filePath)
                        }
                        IconBtn {
                            iconName: "copy"
                            tip: "Copy path"
                            onClicked: row.copyPath()
                        }
                        IconBtn {
                            iconName: "external-link"
                            tip: App.fileExists(row.modelData.path) ? "Open in the system editor" : "File no longer exists"
                            enabled: App.fileExists(row.modelData.path)
                            onClicked: Qt.openUrlExternally(Ui.fileUrl(row.modelData.path))
                        }
                        Item { Layout.fillWidth: true }
                    }
                    DiffView {
                        Layout.fillWidth: true
                        Layout.topMargin: 6
                        visible: row.open
                        before: row.open ? String(row.modelData.before || "") : ""
                        after: row.open ? String(row.modelData.after || "") : ""
                        maxLines: 12
                    }
                }
            }
        }

        Text {
            visible: cf.files.length === 0
            Layout.fillWidth: true
            text: "No files changed yet. Files the agent edits or writes will show up here. Changes made through shell commands aren't tracked."
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
            topPadding: 4
        }
    }
}
