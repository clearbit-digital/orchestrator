pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Edit a project's shared context (markdown injected into every agent working in it)
// and its defaults for new agents (engine, model, effort, permission mode).
//   projectContextDialog.openFor(path)
ModalDialog {
    id: dlg
    property string projectPath: ""
    property string mode: "write"            // write | preview | split
    property string original: ""
    property bool justSaved: false
    readonly property string projectName: Ui.fileName(projectPath) || App.shortenPath(projectPath)
    property var originalDefaults: ({})
    property bool showDefaults: false
    readonly property bool dirty: editor.text !== original || !defaultsEd.same(originalDefaults)
    readonly property bool empty: editor.text.trim() === ""

    signal saved(string path)

    title: "Project context"
    subtitle: "Shared notes for every agent in " + projectName
    iconName: "book-open"
    width: 760
    height: Math.min(680, fitHeight)
    bodySpacing: 12
    closePolicy: dirty ? Popup.CloseOnEscape : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)

    function openFor(path) {
        projectPath = path
        open()
    }
    function save() {
        App.workspace.setProjectContext(projectPath, editor.text)
        App.workspace.setProjectDefaults(projectPath, defaultsEd.value)
        original = editor.text
        originalDefaults = defaultsEd.value
        justSaved = true
        savedTimer.restart()
        saved(projectPath)
    }
    function insertTemplate() {
        editor.text = "## Conventions\n- \n\n## Architecture\n- \n\n## Commands\n- Build: `…`\n- Test: `…`\n\n## Don'ts\n- \n"
        editor.area.forceActiveFocus()
        editor.area.cursorPosition = 18
    }

    onAboutToShow: {
        original = App.workspace.projectContext(projectPath)
        editor.text = original
        originalDefaults = App.workspace.projectDefaults(projectPath) || ({})
        defaultsEd.load(projectPath)
        showDefaults = (originalDefaults.engine || "") !== "" || originalDefaults.capabilities !== undefined
        mode = "write"
        justSaved = false
    }
    onOpened: editor.area.forceActiveFocus()

    Timer { id: savedTimer; interval: 1800; onTriggered: dlg.justSaved = false }

    Shortcut {
        enabled: dlg.opened
        sequences: [StandardKey.Save]
        onActivated: dlg.save()
    }

    // ---- explanation ------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: explain.implicitHeight + 20
        radius: Theme.r3
        color: Theme.alpha(Theme.accent, 0.07)
        border.color: Theme.alpha(Theme.accent, 0.22)
        RowLayout {
            id: explain
            x: 12
            y: 10
            width: parent.width - 24
            spacing: 10
            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "info"; size: 15; color: Theme.accent }
            Text {
                Layout.fillWidth: true
                textFormat: Text.StyledText
                text: "Injected into the system prompt of <b>every agent</b> working in <b>" + Ui.escapeHtml(dlg.projectName)
                      + "</b> — orchestrators, workers and standalone agents — alongside CLAUDE.md / AGENTS.md. "
                      + "Use it for conventions, architecture notes, commands and things to avoid. "
                      + "Applies to agents started or resumed after you save."
                color: Theme.textSecondary
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.2
            }
        }
    }

    // ---- toolbar ---------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Segmented {
            stretch: false
            options: [
                { value: "write", label: "Write", icon: "pencil" },
                { value: "preview", label: "Preview", icon: "eye" },
                { value: "split", label: "Split", icon: "columns-2" }
            ]
            value: dlg.mode
            onActivated: (v) => dlg.mode = v
        }
        Item { Layout.fillWidth: true }
        Btn {
            visible: dlg.empty
            small: true
            variant: "ghost"
            iconName: "file-plus"
            text: "Insert template"
            onClicked: dlg.insertTemplate()
        }
        Text {
            text: Fmt.plural(Ui.lineCount(editor.text), "line") + " · " + editor.text.length + " chars"
            color: Theme.textFaint
            font.pixelSize: 12
        }
    }

    // ---- editor / preview ----------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        spacing: 10

        AreaField {
            id: editor
            visible: dlg.mode !== "preview"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 1
            minHeight: 240
            maxHeight: 4000
            mono: true
            placeholderText: "# Notes for every agent in " + dlg.projectName
                             + "\n\n- We use pnpm, never npm\n- API handlers live in server/routes, one file per resource\n- Run `pnpm test -- --run` before reporting done"
        }

        Rectangle {
            visible: dlg.mode !== "write"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 1
            radius: Theme.r2
            color: Theme.bg
            border.color: Theme.border
            Flickable {
                id: pv
                anchors.fill: parent
                anchors.margins: 1
                clip: true
                contentHeight: md.height + 28
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                MarkdownView {
                    id: md
                    x: 14
                    y: 12
                    width: pv.width - 28
                    markdown: editor.text
                    visible: !dlg.empty
                }
                Text {
                    visible: dlg.empty
                    x: 14
                    y: 12
                    text: "Nothing to preview yet."
                    color: Theme.textFaint
                    font.pixelSize: 12
                }
            }
        }
    }

    // ---- defaults for new agents ----------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: defCol.implicitHeight + 20
        radius: Theme.r3
        color: Theme.surfaceRaised
        border.color: Theme.border
        ColumnLayout {
            id: defCol
            x: 12
            y: 10
            width: parent.width - 24
            spacing: 10
            MouseArea {
                Layout.fillWidth: true
                implicitHeight: defHead.implicitHeight
                cursorShape: Qt.PointingHandCursor
                onClicked: dlg.showDefaults = !dlg.showDefaults
                RowLayout {
                    id: defHead
                    width: parent.width
                    spacing: 8
                    Icon { name: dlg.showDefaults ? "chevron-down" : "chevron-right"; size: 14; color: Theme.textMuted }
                    Text {
                        text: "Defaults for new agents"
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                    Text {
                        Layout.fillWidth: true
                        text: defaultsEd.engine === "" ? "app-wide defaults"
                              : Theme.engineName(defaultsEd.engine) + (defaultsEd.model !== "" ? " · " + defaultsEd.model : "")
                                + (defaultsEd.effort !== "" ? " · " + Theme.effortLabel(defaultsEd.effort).toLowerCase() : "")
                                + (defaultsEd.permissionMode !== "" ? " · " + Theme.permissionModeLabel(defaultsEd.permissionMode) : "")
                        color: Theme.textMuted
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
            }
            ProjectDefaultsEditor {
                id: defaultsEd
                visible: dlg.showDefaults
                Layout.fillWidth: true
            }
        }
    }

    footerLeft: [
        Row {
            spacing: 6
            Kbd { keys: "Ctrl+S"; anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: "to save"
                color: Theme.textFaint
                font.pixelSize: 12
                anchors.verticalCenter: parent.verticalCenter
            }
            Item { width: 8; height: 1 }
            Row {
                spacing: 5
                anchors.verticalCenter: parent.verticalCenter
                visible: dlg.justSaved || dlg.dirty
                Icon {
                    name: dlg.justSaved && !dlg.dirty ? "check" : "dot"
                    size: 13
                    color: dlg.justSaved && !dlg.dirty ? Theme.success : Theme.warning
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: dlg.justSaved && !dlg.dirty ? "Saved" : "Unsaved changes"
                    color: dlg.justSaved && !dlg.dirty ? Theme.success : Theme.textMuted
                    font.pixelSize: 12
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    ]
    footerItems: [
        Btn { text: dlg.dirty ? "Cancel" : "Close"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "save"
            text: "Save"
            enabled: dlg.dirty
            onClicked: { dlg.save(); dlg.close() }
        }
    ]
}
