import QtQuick
import QtQuick.Controls
import Orchestrator

// Base for transcript delegates: centred reading column with a left gutter tile.
// copyText: when set, hovering shows a button that copies it as plain text (markdown stripped).
// turnActions: adds "Copy turn" (this message and the assistant's reply up to your next one) and
// "Copy from here" (this message to the end) — text selection can't cross transcript messages.
Item {
    id: r
    property int padTop: 6
    property int padBottom: 6
    property bool gutter: true
    property string gutterIcon: ""
    property color gutterTint: Theme.textMuted
    property int gutterOffset: 0
    property string copyText: ""
    property bool turnActions: false
    // The transcript row this delegate shows, for the turn / from-here copies (delegate scope).
    required property int index
    readonly property var view: ListView.view
    default property alias content: col.data
    readonly property var agent: view ? view.agent : null
    readonly property real columnWidth: view ? view.columnWidth : 640
    readonly property real innerWidth: col.width

    width: view ? view.width : 800
    height: padTop + col.implicitHeight + padBottom

    // The row the find bar is currently on (its background would cover a whole bubble, so it's a rail).
    readonly property bool match: view !== null && view.matchRow === r.index
    Rectangle {
        visible: r.match
        width: 3
        radius: Theme.rad(1.5)
        color: Theme.accent
        x: (r.view ? r.view.columnX : 24) - 14
        height: r.height - 10
        y: 5
    }

    HoverHandler { id: rowHover; enabled: r.copyText !== "" || r.turnActions }

    Item {
        id: column
        x: view ? view.columnX : 24
        y: r.padTop
        width: r.columnWidth
        height: col.implicitHeight

        Rectangle {
            visible: r.gutter && r.gutterIcon !== ""
            y: r.gutterOffset
            width: 24
            height: 24
            radius: Theme.rad(7)
            color: Theme.alpha(r.gutterTint, 0.12)
            border.color: Theme.alpha(r.gutterTint, 0.22)
            Icon {
                anchors.centerIn: parent
                name: r.gutterIcon
                size: 14
                color: r.gutterTint
            }
        }
        Column {
            id: col
            x: r.gutter ? 36 : 0
            width: parent.width - x
            spacing: 6
        }

        // Hover actions and the copy menu: built on the first hover, not for every row that scrolls into view.
        Loader {
            id: actions
            active: false
            z: 2
            y: -6
            anchors.right: parent.right
            sourceComponent: actionsC
        }
        Connections {
            target: rowHover
            enabled: !actions.active
            function onHoveredChanged() { if (rowHover.hovered) actions.active = true }
        }
        Component {
            id: actionsC
            Item {
                width: bar.width
                height: bar.height
                Rectangle {
                    id: bar
                    visible: (r.copyText !== "" || r.turnActions) && (rowHover.hovered || copyBtn.hovered || moreBtn.hovered)
                    width: (r.turnActions ? 2 * 24 + 4 : 24) + 4
                    height: 24 + 4
                    radius: Theme.r3
                    color: Theme.surfaceRaised
                    border.color: Theme.border
                    Row {
                        anchors.centerIn: parent
                        spacing: 4
                        IconBtn {
                            id: copyBtn
                            visible: r.copyText !== ""
                            boxSize: 24
                            iconSize: 13
                            iconName: "copy"
                            tip: "Copy message as plain text"
                            onClicked: {
                                App.copyToClipboard(Ui.plainText(r.copyText))
                                Store.toast("Message copied", "", "", "success")
                            }
                        }
                        IconBtn {
                            id: moreBtn
                            visible: r.turnActions
                            boxSize: 24
                            iconSize: 13
                            iconName: "more"
                            tip: "Copy more of the conversation"
                            onClicked: turnMenu.popup(moreBtn, 0, -height - 6)
                        }
                    }
                }

                // Copy whole spans of the conversation (selection can't cross transcript messages).
                AppMenu {
                    id: turnMenu
                    implicitWidth: 240
                    AppMenuItem {
                        text: "Copy turn"
                        iconName: "copy"
                        hint: "This message and the reply up to your next one"
                        onTriggered: Store.copyTurn(r.agent, r.index)
                    }
                    AppMenuItem {
                        text: "Copy from here"
                        iconName: "import"
                        hint: "This message to the end of the conversation"
                        onTriggered: Store.copyFromHere(r.agent, r.index)
                    }
                    AppMenuSeparator {}
                    AppMenuItem {
                        text: "Copy conversation"
                        iconName: "clipboard-list"
                        hint: "Everything, as markdown"
                        onTriggered: Store.copyConversation(r.agent)
                    }
                }
            }
        }
    }
}
