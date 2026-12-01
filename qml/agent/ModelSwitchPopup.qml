pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Switch an agent's model: type to search, or browse the favourites and everything else the engine offers.
//   ModelSwitchPopup { id: p; agent: h.agent }   …   p.openUnder(chip)
Popup {
    id: mp
    property var agent: null
    property string query: ""
    property int sel: -1              // keyboard-highlighted row (index into rows), -1 none

    readonly property var favs: agent ? (Store.favRev, App.favouriteModels(agent.engine)) : []
    readonly property var others: agent ? (Store.favRev, App.cursorVersion, App.modelsFor(agent.engine)).filter(m => m !== "" && favs.indexOf(m) < 0) : []
    // What new agents in this agent's project start with (Project context → Defaults for new agents).
    readonly property var pd: agent ? Store.projectDefaultsFor(agent.cwd) : ({})
    readonly property bool hasProject: agent !== null && App.workspace.projectFor(agent.cwd) !== ""
    readonly property bool pdApplies: agent !== null && pd.engine === agent.engine
    readonly property string defModel: pdApplies ? (pd.model || "") : ""

    readonly property var rows: {
        const terms = query.toLowerCase().split(/\s+/).filter(t => t !== "")
        const ok = (text) => terms.every(t => text.toLowerCase().indexOf(t) >= 0)
        const out = []
        if (ok("default model")) out.push({ type: "model", value: "", fav: false })
        const section = (title, list, fav) => {
            const hit = list.filter(m => ok(m))
            if (hit.length === 0) return
            if (terms.length === 0) out.push({ type: "header", title: title })
            for (const m of hit) out.push({ type: "model", value: m, fav: fav })
        }
        section("Favourites", favs, true)
        section("More models", others, false)
        return out
    }
    onRowsChanged: sel = query !== "" ? nextModel(-1, 1) : -1

    function openUnder(item) {
        parent = item
        x = 0
        y = item.height + 4
        query = ""
        search.clear()
        open()
    }
    function nextModel(from, dir) {
        for (let i = from + dir; i >= 0 && i < rows.length; i += dir)
            if (rows[i].type === "model") return i
        return from
    }
    function pick(value) {
        agent.setModel(value)
        close()
    }

    width: 330
    padding: 6
    margins: 8
    focus: true
    scale: Store.uiScale
    transformOrigin: Popup.TopLeft
    onOpened: search.forceActiveFocus()
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.97; to: Store.uiScale; duration: 130; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }

    background: Rectangle {
        color: Theme.surfaceRaised
        radius: Theme.r3
        border.color: Theme.borderStrong
        Shadow { radius: Theme.r3; layers: 5 }
    }

    contentItem: ColumnLayout {
        spacing: 2
        TextField {
            id: search
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            Layout.bottomMargin: 2
            placeholderText: "Search models…"
            placeholderTextColor: Theme.textFaint
            color: Theme.text
            selectionColor: Theme.alpha(Theme.accent, 0.45)
            selectedTextColor: Theme.text
            font.pixelSize: 12
            font.family: Theme.fontMono
            leftPadding: 10
            rightPadding: 10
            verticalAlignment: Text.AlignVCenter
            background: Rectangle {
                radius: Theme.r2
                color: Theme.bgInset
                border.color: search.activeFocus ? Theme.alpha(Theme.accent, 0.8) : Theme.border
            }
            onTextChanged: mp.query = text.trim()
            Keys.onDownPressed: {
                mp.sel = mp.nextModel(mp.sel, 1)
                lv.positionViewAtIndex(mp.sel, ListView.Contain)
            }
            Keys.onUpPressed: {
                mp.sel = mp.nextModel(mp.sel, -1)
                lv.positionViewAtIndex(mp.sel, ListView.Contain)
            }
            onAccepted: {
                const i = mp.sel >= 0 ? mp.sel : mp.nextModel(-1, 1)
                if (i >= 0 && i < mp.rows.length && mp.rows[i].type === "model") mp.pick(mp.rows[i].value)
                else if (mp.query !== "") mp.pick(mp.query)     // not in the list: use it as typed
            }
        }
        ListView {
            id: lv
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 340)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            model: mp.visible ? mp.rows : []
            delegate: Item {
                id: row
                required property var modelData
                required property int index
                readonly property bool isHeader: modelData.type === "header"
                readonly property string value: isHeader ? "" : modelData.value
                readonly property bool isCurrent: !isHeader && mp.agent !== null && mp.agent.model === value
                readonly property bool isDefault: !isHeader && value === mp.defModel
                width: lv.width
                height: isHeader ? 26 : 30

                Text {
                    visible: row.isHeader
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 3
                    text: row.isHeader ? row.modelData.title.toUpperCase() : ""
                    color: Theme.textFaint
                    font.pixelSize: 10
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.9
                }
                MouseArea {
                    id: ma
                    visible: !row.isHeader
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: mp.pick(row.value)
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.rad(5)
                        color: ma.containsMouse || mp.sel === row.index ? Theme.selected : "transparent"
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 8
                        Icon {
                            visible: !row.isHeader && row.modelData.fav === true
                            name: "sparkles"
                            size: 13
                            color: Theme.textMuted
                        }
                        Text {
                            Layout.fillWidth: true
                            text: row.value === "" ? "Default model" : row.value
                            color: Theme.text
                            font.pixelSize: 12
                            font.family: row.value === "" ? Theme.fontSans : Theme.fontMono
                            elide: Text.ElideMiddle
                        }
                        Text {
                            visible: row.isDefault
                            text: "new-agent default"
                            color: Theme.textFaint
                            font.pixelSize: 11
                            font.italic: true
                        }
                        Badge {
                            visible: !row.isHeader && row.value !== "" && mp.agent !== null && App.isFreeModel(mp.agent.engine, row.value)
                            text: "Free"
                            tint: Theme.success
                        }
                        Icon {
                            visible: row.isCurrent
                            name: "check"
                            size: 14
                            color: Theme.accent
                        }
                    }
                }
            }
        }
        Text {
            visible: mp.query !== "" && mp.rows.length === 0
            Layout.fillWidth: true
            Layout.margins: 8
            text: "No models match “" + mp.query + "”. Enter uses it as typed."
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; Layout.topMargin: 4; Layout.bottomMargin: 2; color: Theme.borderSoft }
        MouseArea {
            id: pin
            readonly property bool usable: mp.hasProject && mp.agent !== null && !(mp.pdApplies && mp.agent.model === mp.defModel)
            Layout.fillWidth: true
            Layout.preferredHeight: 42
            enabled: usable
            hoverEnabled: true
            cursorShape: usable ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: {
                Store.makeProjectDefault(mp.agent.cwd, mp.agent.engine, { model: mp.agent.model })
                mp.close()
            }
            Rectangle { anchors.fill: parent; radius: Theme.rad(5); color: pin.usable && pin.containsMouse ? Theme.selected : "transparent" }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 8
                Icon { name: "pin"; size: 14; color: pin.usable ? Theme.textMuted : Theme.textDisabled }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Text {
                        Layout.fillWidth: true
                        text: !mp.agent ? "" : mp.agent.model === "" ? "Make the engine's default model the default" : "Make " + mp.agent.model + " the default"
                        color: pin.usable ? Theme.text : Theme.textDisabled
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: !mp.hasProject ? "No project for this directory"
                              : "New agents in " + Store.projectNameFor(mp.agent.cwd) + " use "
                                + (mp.defModel === "" ? "the engine's default model" : mp.defModel)
                        color: Theme.textFaint
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
            }
        }
        MouseArea {
            id: edit
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: { mp.close(); Store.openSettings("models") }
            Rectangle { anchors.fill: parent; radius: Theme.rad(5); color: edit.containsMouse ? Theme.selected : "transparent" }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                spacing: 8
                Icon { name: "pencil"; size: 14; color: Theme.textMuted }
                Text { Layout.fillWidth: true; text: "Edit favourites…"; color: Theme.text; font.pixelSize: 12 }
            }
        }
    }
}
