pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// One skill of an expert (becomes skills/<name>/SKILL.md): name, description, markdown body.
// Collapsible card with reorder / remove. Emits edits; the owner stores them.
//   SkillEditor { index: i; count: n; name: …; description: …; body: …; open: …
//                 onEdited: (field, value) => model.setProperty(i, field, value) }
Rectangle {
    id: sk
    property int index: 0
    property int count: 1
    property string name: ""
    property string description: ""
    property string body: ""
    property bool open: true
    property bool preview: false
    readonly property string slug: name.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-+|-+$/g, "").substring(0, 40)
    readonly property bool nameOk: slug !== ""
    signal edited(string field, string value)
    signal moveRequested(int delta)
    signal removeRequested()
    signal toggleRequested()

    function focusName() { nameField.forceActiveFocus() }

    implicitHeight: col.implicitHeight + 2
    radius: Theme.r4
    color: Theme.surface
    border.color: hov.hovered || nameField.activeFocus || descField.activeFocus || bodyArea.area.activeFocus ? Theme.borderStrong : Theme.border
    Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
    HoverHandler { id: hov }

    // keep the fields in sync when the model changes underneath (reorder, reload)
    onNameChanged: if (nameField.text !== name) nameField.text = name
    onDescriptionChanged: if (descField.text !== description) descField.text = description
    onBodyChanged: if (bodyArea.text !== body) bodyArea.text = body
    Component.onCompleted: {
        nameField.text = name
        descField.text = description
        bodyArea.text = body
    }

    ColumnLayout {
        id: col
        x: 1
        y: 1
        width: parent.width - 2
        spacing: 0

        // ---- header -------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 8
            Layout.topMargin: 8
            Layout.bottomMargin: sk.open ? 4 : 8
            spacing: 8

            IconBtn {
                boxSize: 24
                iconSize: 14
                iconName: sk.open ? "chevron-down" : "chevron-right"
                tip: sk.open ? "Collapse" : "Expand"
                onClicked: sk.toggleRequested()
            }
            Rectangle {
                Layout.preferredWidth: 26
                Layout.preferredHeight: 26
                radius: Theme.rad(7)
                color: Theme.alpha("#e879c6", 0.12)
                border.color: Theme.alpha("#e879c6", 0.26)
                Icon { anchors.centerIn: parent; name: "puzzle"; size: 13; color: "#e879c6" }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Field {
                    id: nameField
                    Layout.fillWidth: true
                    implicitHeight: 24
                    flat: true
                    leftPadding: 0
                    mono: true
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    placeholderText: "skill-name"
                    invalid: !sk.nameOk
                    onTextEdited: sk.edited("name", text)
                    Keys.onReturnPressed: descField.forceActiveFocus()
                }
                Text {
                    Layout.fillWidth: true
                    visible: !sk.open
                    text: sk.description || "No description"
                    color: Theme.textFaint
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Text {
                visible: sk.nameOk && sk.slug !== sk.name
                text: "→ " + sk.slug
                color: Theme.textFaint
                font.pixelSize: 11
                font.family: Theme.fontMono
            }
            Text {
                visible: !sk.open && sk.body !== ""
                text: Ui.lineCount(sk.body) + " lines"
                color: Theme.textFaint
                font.pixelSize: 11
            }
            Row {
                spacing: 0
                opacity: hov.hovered || sk.open ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
                IconBtn {
                    boxSize: 26
                    iconSize: 14
                    iconName: "arrow-up"
                    tip: "Move up"
                    enabled: sk.index > 0
                    onClicked: sk.moveRequested(-1)
                }
                IconBtn {
                    boxSize: 26
                    iconSize: 14
                    iconName: "arrow-down"
                    tip: "Move down"
                    enabled: sk.index < sk.count - 1
                    onClicked: sk.moveRequested(1)
                }
                IconBtn {
                    boxSize: 26
                    iconSize: 14
                    iconName: "trash"
                    tip: "Remove skill"
                    hoverColor: Theme.alpha(Theme.danger, 0.14)
                    iconColor: hovered ? Theme.danger : Theme.textMuted
                    onClicked: sk.removeRequested()
                }
            }
        }

        // ---- body ----------------------------------------------------------------------
        ColumnLayout {
            visible: sk.open
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 14
            spacing: 8

            FormRow {
                label: "When to use"
                hint: "the agent reads this to decide when the skill applies"
                Field {
                    id: descField
                    Layout.fillWidth: true
                    placeholderText: "e.g. Use when modelling or exporting a 3D prop with Blender"
                    onTextEdited: sk.edited("description", text)
                    Keys.onReturnPressed: bodyArea.area.forceActiveFocus()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                spacing: 8
                Text {
                    text: "Instructions"
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.weight: Font.Medium
                }
                Text {
                    Layout.fillWidth: true
                    text: "SKILL.md · markdown"
                    color: Theme.textFaint
                    font.pixelSize: 12
                }
                Segmented {
                    stretch: false
                    segmentHeight: 22
                    options: [{ value: false, label: "Write" }, { value: true, label: "Preview" }]
                    value: sk.preview
                    onActivated: (v) => { sk.preview = v; value = Qt.binding(() => sk.preview) }
                }
            }
            AreaField {
                id: bodyArea
                visible: !sk.preview
                Layout.fillWidth: true
                minHeight: 120
                maxHeight: 340
                mono: true
                placeholderText: "Step-by-step instructions, commands, conventions, examples…"
                area.onTextChanged: if (bodyArea.text !== sk.body) sk.edited("body", bodyArea.text)
            }
            Rectangle {
                visible: sk.preview
                Layout.fillWidth: true
                implicitHeight: Math.min(340, Math.max(120, md.implicitHeight + 28))
                radius: Theme.r2
                color: Theme.bgInset
                border.color: Theme.border
                clip: true
                Flickable {
                    id: pvf
                    anchors.fill: parent
                    anchors.margins: 1
                    contentHeight: md.implicitHeight + 26
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true
                    MarkdownView {
                        id: md
                        x: 14
                        y: 12
                        width: pvf.width - 28
                        markdown: sk.body || "_Nothing written yet._"
                    }
                }
            }
        }
    }
}
