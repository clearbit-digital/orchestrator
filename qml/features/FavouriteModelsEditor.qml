pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Settings section: favourite models per engine — add (known models or free text),
// remove and reorder.  Favourites drive the model pickers and the
// "Improvement search" menu; the first one is listed first everywhere.
ColumnLayout {
    id: ed
    property var engines: ["claude", "cmd", "cursor", "codex", "opencode", "ollama"].filter(e => (e !== "cursor" || App.cursorAvailable) && (e !== "codex" || App.codexAvailable) && (e !== "opencode" || App.opencodeAvailable) && (e !== "ollama" || App.ollamaAvailable))
    property bool showIntro: true
    signal changed(string engine, var models)

    // `rev` only makes bindings re-evaluate (favourites aren't notifiable)
    function favsOf(engine, rev) { return App.favouriteModels(engine) }

    spacing: 12
    Layout.fillWidth: true

    Text {
        visible: ed.showIntro
        Layout.fillWidth: true
        text: "Favourite models appear first in model pickers and in a project's Improvement search menu. Order matters — the top one is listed first."
        color: Theme.textMuted
        font.pixelSize: 12
        wrapMode: Text.Wrap
        lineHeight: 1.2
    }

    Repeater {
        model: ed.engines
        delegate: Rectangle {
            id: card
            required property string modelData
            readonly property string engine: modelData
            readonly property color tint: Theme.engineColor(engine)
            readonly property var favs: ed.favsOf(engine, Store.favRev)
            readonly property var addable: (App.cursorVersion, App.modelsFor(engine)).filter(m => m !== "" && favs.indexOf(m) < 0)
            readonly property string candidate: addCombo.editText.trim()
            readonly property bool canAdd: candidate !== "" && favs.indexOf(candidate) < 0

            function save(list) {
                App.setFavouriteModels(engine, list)
                Store.favRev++
                ed.changed(engine, list)
            }
            function move(i, d) {
                const j = i + d
                if (j < 0 || j >= favs.length) return
                const l = favs.slice()
                const t = l[i]; l[i] = l[j]; l[j] = t
                save(l)
            }
            function add() {
                if (!canAdd) return
                save(favs.concat([candidate]))
                addCombo.editText = ""
                addCombo.currentIndex = -1
            }

            Layout.fillWidth: true
            implicitHeight: col.implicitHeight + 28
            radius: Theme.r4
            color: Theme.surfaceRaised
            border.color: Theme.border

            ColumnLayout {
                id: col
                x: 14
                y: 14
                width: parent.width - 28
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    EngineMark { engine: card.engine; size: 22 }
                    Text { text: Theme.engineName(card.engine); color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                    Text { Layout.fillWidth: true; text: Fmt.plural(card.favs.length, "favourite"); color: Theme.textFaint; font.pixelSize: 12 }
                    Btn {
                        visible: card.favs.length > 0
                        small: true
                        variant: "ghost"
                        text: "Clear"
                        onClicked: card.save([])
                    }
                }

                // ---- list ----------------------------------------------------------
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: card.favs.length > 0 ? listCol.implicitHeight + 2 : 44
                    radius: Theme.r3
                    color: Theme.bgInset
                    border.color: Theme.border

                    Text {
                        visible: card.favs.length === 0
                        anchors.centerIn: parent
                        text: "No favourites — pickers fall back to the full model list"
                        color: Theme.textFaint
                        font.pixelSize: 12
                    }

                    Column {
                        id: listCol
                        x: 1
                        y: 1
                        width: parent.width - 2
                        Repeater {
                            model: card.favs
                            delegate: Item {
                                id: rowItem
                                required property string modelData
                                required property int index
                                width: listCol.width
                                height: 34
                                HoverHandler { id: rowHov }
                                Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: 2
                                    radius: Theme.r2
                                    color: rowHov.hovered ? Theme.hover : "transparent"
                                }
                                Rectangle {
                                    visible: rowItem.index > 0
                                    x: 10
                                    width: parent.width - 20
                                    height: 1
                                    color: Theme.borderSoft
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 6
                                    spacing: 10
                                    Text {
                                        Layout.preferredWidth: 14
                                        text: rowItem.index + 1
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                        font.family: Theme.fontMono
                                        horizontalAlignment: Text.AlignRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: rowItem.modelData
                                        color: Theme.text
                                        font.pixelSize: 12
                                        font.family: Theme.fontMono
                                        elide: Text.ElideMiddle
                                    }
                                    Badge {
                                        visible: rowItem.index === 0
                                        text: "First"
                                        tint: card.tint
                                    }
                                    Badge {
                                        visible: App.modelsFor(card.engine).indexOf(rowItem.modelData) < 0
                                        text: "Custom"
                                        tint: Theme.textMuted
                                    }
                                    Badge {
                                        visible: App.isFreeModel(card.engine, rowItem.modelData)
                                        text: "Free"
                                        tint: Theme.success
                                    }
                                    Row {
                                        spacing: 0
                                        opacity: rowHov.hovered ? 1 : 0.35
                                        Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
                                        IconBtn {
                                            boxSize: 24; iconSize: 13
                                            iconName: "arrow-up"
                                            tip: "Move up"
                                            enabled: rowItem.index > 0
                                            onClicked: card.move(rowItem.index, -1)
                                        }
                                        IconBtn {
                                            boxSize: 24; iconSize: 13
                                            iconName: "arrow-down"
                                            tip: "Move down"
                                            enabled: rowItem.index < card.favs.length - 1
                                            onClicked: card.move(rowItem.index, 1)
                                        }
                                        IconBtn {
                                            boxSize: 24; iconSize: 13
                                            iconName: "x"
                                            tip: "Remove"
                                            hoverColor: Theme.alpha(Theme.danger, 0.14)
                                            iconColor: hovered ? Theme.danger : Theme.textMuted
                                            onClicked: card.save(card.favs.filter((m, i) => i !== rowItem.index))
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // ---- add ---------------------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Combo {
                        id: addCombo
                        Layout.fillWidth: true
                        editable: true
                        searchable: true
                        mono: true
                        iconName: "plus"
                        model: card.addable
                        labelFn: (v) => v
                        hintFn: (v) => App.isFreeModel(card.engine, v) ? "Free" : ""
                        currentIndex: -1
                        placeholder: card.engine === "cmd" ? "provider/model, or pick a known one…" : "alias or full model id, or pick one…"
                        onAccepted: card.add()
                        onActivated: (i) => {
                            const picked = card.addable[i]
                            if (picked && card.favs.indexOf(picked) < 0) card.save(card.favs.concat([picked]))
                            Qt.callLater(() => { addCombo.currentIndex = -1; addCombo.editText = "" })
                        }
                    }
                    Btn {
                        text: "Add"
                        enabled: card.canAdd
                        onClicked: card.add()
                    }
                }
            }
        }
    }
}
