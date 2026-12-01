pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Tier dropdown: shows the current TierBadge; the popup lists every tier with a hint.
//   TierPicker { tier: "great"; onPicked: (t) => App.setModelTier(engine, model, t) }
AbstractButton {
    id: tp
    property string tier: ""
    property bool allowUnrated: true
    property string unratedHint: "Not rated — ranked last"
    signal picked(string tier)

    readonly property var hints: ({
        god: "Hardest problems, architecture, subtle bugs",
        great: "Complex features, refactors, reviews",
        medium: "Everyday coding with clear scope",
        ok: "Well-specified, routine tasks",
        bad: "Trivial edits, lookups, summaries"
    })

    implicitHeight: 28
    implicitWidth: Math.max(96, inner.implicitWidth + 16)
    hoverEnabled: true
    onClicked: pop.opened ? pop.close() : pop.open()

    background: Rectangle {
        radius: Theme.r2
        color: pop.visible ? Theme.fieldFocus : tp.hovered ? Theme.controlHover : Theme.field
        border.color: pop.visible ? Theme.alpha(Theme.accent, 0.8) : tp.hovered ? Theme.borderStrong : Theme.border
        Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
    }
    contentItem: Item {
        RowLayout {
            id: inner
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 6
            TierBadge { tier: tp.tier }
            Item { Layout.fillWidth: true }
            Icon { name: "chevron-down"; size: 12; color: Theme.textFaint }
        }
    }

    Popup {
        id: pop
        y: tp.height + 4
        width: 290
        padding: 4
        margins: 8
        scale: Store.uiScale
        transformOrigin: Popup.TopLeft
        enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 } }
        exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }
        background: Rectangle {
            color: Theme.surfaceRaised
            radius: Theme.r3
            border.color: Theme.borderStrong
            Shadow { radius: Theme.r3; layers: 5 }
        }
        contentItem: Column {
            Repeater {
                model: App.tiers.map(t => t.id).concat(tp.allowUnrated ? [""] : [])
                delegate: MouseArea {
                    id: opt
                    required property string modelData
                    width: 282
                    height: 32
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        pop.close()
                        if (opt.modelData !== tp.tier) tp.picked(opt.modelData)
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.rad(5)
                        color: opt.containsMouse ? Theme.selected : "transparent"
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        spacing: 8
                        Item {
                            Layout.preferredWidth: 74
                            Layout.preferredHeight: 18
                            TierBadge { tier: opt.modelData; anchors.verticalCenter: parent.verticalCenter }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: opt.modelData === "" ? tp.unratedHint : (tp.hints[opt.modelData] || "")
                            color: Theme.textMuted
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        Icon {
                            visible: opt.modelData === tp.tier
                            name: "check"
                            size: 14
                            color: Theme.accent
                        }
                    }
                }
            }
        }
    }
}
