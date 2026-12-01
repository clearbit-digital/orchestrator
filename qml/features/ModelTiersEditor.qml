pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Settings section: quality tier per model (App.modelTier / setModelTier), one table per
// engine. Orchestrators see these tiers and pick a model per task; you confirm in
// SpawnConfirmPanel.
ColumnLayout {
    id: ed
    property var engines: ["claude", "cmd", "cursor", "codex", "opencode", "ollama"].filter(e => (e !== "cursor" || App.cursorAvailable) && (e !== "codex" || App.codexAvailable) && (e !== "opencode" || App.opencodeAvailable) && (e !== "ollama" || App.ollamaAvailable))
    property bool showIntro: true
    property int rev: 0
    signal changed(string engine, string model, string tier)

    spacing: 12
    Layout.fillWidth: true

    // `rev` only makes bindings re-evaluate (tiers / favourites aren't notifiable)
    function tieredOf(engine, rev) { return App.tieredModels(engine) }
    function favsOf(engine, rev) { return App.favouriteModels(engine) }
    function setTier(engine, model, tier) {
        App.setModelTier(engine, model, tier)
        rev++
        changed(engine, model, tier)
    }

    RowLayout {
        visible: ed.showIntro
        Layout.fillWidth: true
        spacing: 10
        Text {
            Layout.fillWidth: true
            text: "Orchestrators see these tiers and pick a model for each worker's job — strong models for hard tasks, cheap ones for routine work. You confirm every choice before a worker starts."
            color: Theme.textMuted
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.2
        }
    }
    Flow {
        visible: ed.showIntro
        Layout.fillWidth: true
        spacing: 6
        Repeater {
            model: App.tiers
            delegate: TierBadge { required property var modelData; tier: modelData.id }
        }
        Text {
            text: "best → worst"
            color: Theme.textFaint
            font.pixelSize: 11
            height: 18
            verticalAlignment: Text.AlignVCenter
            leftPadding: 4
        }
    }

    Repeater {
        model: ed.engines
        delegate: Rectangle {
            id: card
            required property string modelData
            readonly property string engine: modelData
            readonly property var rows: ed.tieredOf(engine, ed.rev + Store.favRev)
            readonly property var favs: ed.favsOf(engine, Store.favRev)
            readonly property var listed: rows.map(r => r.model)
            readonly property var suggestions: (App.cursorVersion, App.modelsFor(engine)).filter(m => m !== "" && listed.indexOf(m) < 0)
            readonly property string candidate: addCombo.editText.trim()
            property string newTier: "medium"

            function add() {
                if (candidate === "") return
                ed.setTier(engine, candidate, newTier)
                addCombo.currentIndex = -1
                addCombo.editText = ""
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
                    Text {
                        Layout.fillWidth: true
                        text: Fmt.plural(card.rows.filter(r => r.tier !== "").length, "rated model")
                        color: Theme.textFaint
                        font.pixelSize: 12
                    }
                }

                // ---- table ------------------------------------------------------------
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: card.rows.length > 0 ? tableCol.implicitHeight + 2 : 44
                    radius: Theme.r3
                    color: Theme.bgInset
                    border.color: Theme.border

                    Text {
                        visible: card.rows.length === 0
                        anchors.centerIn: parent
                        text: "No models yet — add one below"
                        color: Theme.textFaint
                        font.pixelSize: 12
                    }

                    Column {
                        id: tableCol
                        x: 1
                        y: 1
                        width: parent.width - 2

                        // column headings
                        Item {
                            visible: card.rows.length > 0
                            width: parent.width
                            height: 28
                            Text {
                                x: 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: "MODEL"
                                color: Theme.textFaint
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                                font.letterSpacing: 0.9
                            }
                            Text {
                                x: parent.width - 6 - 24 - 6 - 132
                                anchors.verticalCenter: parent.verticalCenter
                                text: "TIER"
                                color: Theme.textFaint
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                                font.letterSpacing: 0.9
                            }
                        }

                        Repeater {
                            model: card.rows
                            delegate: Item {
                                id: tr
                                required property var modelData
                                required property int index
                                readonly property bool isFav: card.favs.indexOf(modelData.model) >= 0
                                width: tableCol.width
                                height: 38
                                HoverHandler { id: trHov }
                                Rectangle { x: 10; width: parent.width - 20; height: 1; color: Theme.borderSoft }
                                Rectangle {
                                    anchors.fill: parent
                                    anchors.topMargin: 1
                                    color: trHov.hovered ? Theme.alpha("#ffffff", 0.02) : "transparent"
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 6
                                    spacing: 8
                                    Text {
                                        Layout.fillWidth: true
                                        text: tr.modelData.model
                                        color: tr.modelData.tier === "" ? Theme.textMuted : Theme.text
                                        font.pixelSize: 12
                                        font.family: Theme.fontMono
                                        elide: Text.ElideMiddle
                                    }
                                    Badge {
                                        visible: tr.isFav
                                        text: "Favourite"
                                        tint: Theme.textMuted
                                    }
                                    Badge {
                                        visible: App.isFreeModel(card.engine, tr.modelData.model)
                                        text: "Free"
                                        tint: Theme.success
                                    }
                                    TierPicker {
                                        Layout.preferredWidth: 132
                                        tier: tr.modelData.tier
                                        onPicked: (t) => ed.setTier(card.engine, tr.modelData.model, t)
                                    }
                                    IconBtn {
                                        boxSize: 24
                                        iconSize: 13
                                        iconName: "x"
                                        opacity: trHov.hovered ? 1 : 0.35
                                        enabled: tr.modelData.tier !== "" || !tr.isFav
                                        tip: tr.isFav ? "Clear tier (stays a favourite)" : "Remove"
                                        hoverColor: Theme.alpha(Theme.danger, 0.14)
                                        iconColor: hovered ? Theme.danger : Theme.textMuted
                                        onClicked: ed.setTier(card.engine, tr.modelData.model, "")
                                    }
                                }
                            }
                        }
                    }
                }

                // ---- add -------------------------------------------------------------------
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
                        currentIndex: -1
                        model: card.suggestions
                        labelFn: (v) => v
                        hintFn: (v) => App.isFreeModel(card.engine, v) ? "Free" : ""
                        placeholder: "Add a model…"
                        onAccepted: card.add()
                    }
                    TierPicker {
                        Layout.preferredWidth: 132
                        tier: card.newTier
                        allowUnrated: false
                        onPicked: (t) => card.newTier = t
                    }
                    Btn {
                        text: "Add"
                        enabled: card.candidate !== ""
                        onClicked: card.add()
                    }
                }
            }
        }
    }
}
