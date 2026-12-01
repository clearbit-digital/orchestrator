pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Model picker popup grouped by quality tier (used by SpawnConfirmPanel).
//   models: [{engine, model, tier, rank, allowed?}] — e.g. App.workerModelMenu(orchestrator, true)
// Entries with allowed === false sit in a trailing "Outside the allowed workers" section: the
// orchestrator's worker whitelist doesn't limit what the user may pick.
Popup {
    id: tm
    property var models: []
    property string title: "Choose a model"
    property string currentEngine: ""
    property string currentModel: ""
    property string proposedEngine: ""
    property string proposedModel: ""
    property string query: ""
    signal chosen(string engine, string model)

    function matches(m) {
        if (query === "") return true
        const hay = (m.model + " " + m.engine + " " + (m.tier || "")).toLowerCase()
        for (const t of query.toLowerCase().split(/\s+/))
            if (t !== "" && hay.indexOf(t) < 0) return false
        return true
    }
    // Enter in the search box: pick the first model the filter leaves.
    function chooseFirst() {
        for (const r of rows)
            if (r.type === "model") { chosen(r.engine, r.model); close(); return }
    }

    function openUnder(item, alignRight) {
        parent = item
        query = ""
        search.clear()
        x = alignRight ? item.width - width : 0
        y = item.height + 4
        open()
    }

    readonly property bool hasOutside: {
        for (const m of models)
            if (m.allowed === false)
                return true
        return false
    }

    readonly property var rows: {
        const out = []
        const sorted = models.filter(matches)
                           .map((m, i) => ({ m: m, i: i }))
                           .sort((a, b) => {
                               const ra = a.m.rank === undefined ? 5 : a.m.rank, rb = b.m.rank === undefined ? 5 : b.m.rank
                               if (ra !== rb) return ra - rb
                               const oa = a.m.allowed === false ? 1 : 0, ob = b.m.allowed === false ? 1 : 0
                               if (oa !== ob) return oa - ob
                               return a.i - b.i
                           })
        const inside = sorted.filter(x => x.m.allowed !== false)
        const outside = sorted.filter(x => x.m.allowed === false)
        let lastTier = null
        for (const x of inside) {
            const t = x.m.tier || ""
            if (t !== lastTier) {
                out.push({ type: "tier", tier: t, count: inside.filter(y => (y.m.tier || "") === t).length })
                lastTier = t
            }
            out.push({ type: "model", engine: x.m.engine, model: x.m.model, tier: t, allowed: true })
        }
        if (outside.length > 0) {
            out.push({ type: "outside", count: outside.length })
            for (const x of outside)
                out.push({ type: "model", engine: x.m.engine, model: x.m.model, tier: x.m.tier || "", allowed: false })
        }
        return out
    }

    width: 310
    padding: 6
    margins: 8
    focus: true
    onOpened: search.forceActiveFocus()
    scale: Store.uiScale
    transformOrigin: Popup.TopLeft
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
        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.topMargin: 4
            Layout.bottomMargin: 2
            text: tm.title.toUpperCase()
            color: Theme.textFaint
            font.pixelSize: 10
            font.weight: Font.DemiBold
            font.letterSpacing: 0.9
        }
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
            onTextChanged: tm.query = text.trim()
            onAccepted: tm.chooseFirst()
        }
        ListView {
            id: lv
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 380)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            model: tm.rows
            delegate: Loader {
                id: ld
                required property var modelData
                required property int index
                width: lv.width
                sourceComponent: modelData.type === "tier" ? tierRow : modelData.type === "outside" ? outsideRow : modelRow
                Component {
                    id: tierRow
                    Item {
                        height: ld.index === 0 ? 26 : 32
                        RowLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 4
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6
                            TierBadge { tier: ld.modelData.tier }
                            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSoft }
                            Text { text: ld.modelData.count; color: Theme.textFaint; font.pixelSize: 11 }
                        }
                    }
                }
                Component {
                    id: outsideRow
                    Item {
                        height: 34
                        RowLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 5
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6
                            Icon { name: "shield-alert"; size: 13; color: Theme.warning }
                            Text {
                                text: "Outside the allowed workers"
                                color: Theme.textMuted
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                                font.letterSpacing: 0.6
                            }
                            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSoft }
                            Text { text: ld.modelData.count; color: Theme.textFaint; font.pixelSize: 11 }
                        }
                    }
                }
                Component {
                    id: modelRow
                    MouseArea {
                        id: mr
                        readonly property bool allowed: ld.modelData.allowed !== false
                        readonly property bool isCurrent: ld.modelData.engine === tm.currentEngine && ld.modelData.model === tm.currentModel
                        readonly property bool isProposed: ld.modelData.engine === tm.proposedEngine && ld.modelData.model === tm.proposedModel
                        height: 30
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            tm.chosen(ld.modelData.engine, ld.modelData.model)
                            tm.close()
                        }
                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.rad(5)
                            color: mr.containsMouse ? Theme.selected : "transparent"
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 8
                            Icon {
                                name: Icons.engineGlyph(ld.modelData.engine, "")
                                size: 14
                                color: Theme.engineColor(ld.modelData.engine)
                            }
                            Text {
                                Layout.fillWidth: true
                                text: ld.modelData.model
                                color: Theme.text
                                font.pixelSize: 12
                                font.family: Theme.fontMono
                                elide: Text.ElideMiddle
                            }
                            Badge {
                                visible: App.isFreeModel(ld.modelData.engine, ld.modelData.model)
                                text: "Free"
                                tint: Theme.success
                            }
                            TierBadge {
                                visible: !mr.allowed
                                tier: ld.modelData.tier || ""
                                showUnrated: false
                            }
                            Text {
                                visible: mr.isProposed && !mr.isCurrent
                                text: "proposed"
                                color: Theme.textFaint
                                font.pixelSize: 11
                                font.italic: true
                            }
                            Icon {
                                visible: mr.isCurrent
                                name: "check"
                                size: 14
                                color: Theme.accent
                            }
                        }
                        Tip {
                            visible: mr.containsMouse && !mr.allowed
                            text: "Not in the orchestrator's allowed workers — your pick is still spawned."
                        }
                    }
                }
            }
        }
        Text {
            visible: tm.rows.length === 0
            Layout.fillWidth: true
            Layout.margins: 8
            text: tm.query !== "" ? "No models match “" + tm.query + "”."
                : "No models available. Check the orchestrator's allowed workers, or add favourites in Settings → Models."
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
        Text {
            visible: tm.hasOutside
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.bottomMargin: 6
            text: "The whitelist limits the orchestrator's own picks, not yours."
            color: Theme.textFaint
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }
    }
}
