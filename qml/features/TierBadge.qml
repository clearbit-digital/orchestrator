pragma ComponentBehavior: Bound
import QtQuick
import Orchestrator

// Model quality tier pill: god (gold→violet glow) · great (green) · medium (blue) ·
// ok (grey) · bad (red-orange) · "" (unrated, outline).
//   TierBadge { tier: App.modelTier("claude", "opus") }
Item {
    id: tb
    property string tier: ""
    property bool dense: false              // single letter, for tight chips
    property bool showUnrated: true
    readonly property color gold: "#f4c860"
    readonly property color violet: "#a48bfa"
    readonly property color tint: {
        switch (tier) {
        case "god": return gold
        case "great": return Theme.success
        case "medium": return Theme.info
        case "ok": return "#9aa0ad"
        case "bad": return "#f27a5e"
        default: return Theme.textFaint
        }
    }
    readonly property string label: {
        const list = App.tiers
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === tier) return list[i].label
        return "Unrated"
    }
    readonly property bool isGod: tier === "god"
    readonly property bool rated: tier !== ""

    visible: rated || showUnrated
    implicitWidth: pill.implicitWidth
    implicitHeight: dense ? 16 : 18

    // glow behind the god tier
    Rectangle {
        visible: tb.isGod
        anchors.fill: pill
        anchors.margins: -2
        radius: pill.radius + 2
        color: "transparent"
        border.width: 2
        border.color: Theme.alpha(tb.violet, 0.28)
    }

    Rectangle {
        id: pill
        width: parent.width
        height: parent.height
        implicitWidth: row.implicitWidth + (tb.dense ? 8 : 12)
        radius: Theme.rad(tb.dense ? 4 : 5)
        color: tb.isGod ? "transparent" : tb.rated ? Theme.alpha(tb.tint, 0.14) : "transparent"
        border.color: tb.isGod ? Theme.alpha(tb.gold, 0.55) : tb.rated ? Theme.alpha(tb.tint, 0.3) : Theme.border
        gradient: tb.isGod ? godGrad : null
        Gradient {
            id: godGrad
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: Theme.alpha(tb.gold, 0.26) }
            GradientStop { position: 1; color: Theme.alpha(tb.violet, 0.3) }
        }
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 3
            Icon {
                visible: tb.isGod && !tb.dense
                name: "sparkles"
                size: 10
                color: tb.gold
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: tb.dense ? (tb.rated ? tb.label.charAt(0) : "–") : tb.label.toUpperCase()
                color: tb.isGod ? "#f8dc95" : tb.tint
                font.pixelSize: tb.dense ? 9 : 10
                font.weight: Font.Bold
                font.letterSpacing: tb.dense ? 0 : 0.6
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
}
