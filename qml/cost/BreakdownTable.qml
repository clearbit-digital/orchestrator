import QtQuick
import QtQuick.Layouts
import Orchestrator

// One breakdown of the Cost page: rows with a share bar. Engines that report no USD say "tokens only".
//   BreakdownTable { title: "BY ENGINE"; kind: "engine"; rows: summary.engines }
ColumnLayout {
    id: bt
    property string title
    property var rows: []
    property string kind: "project"     // project | engine | model: how a row is named and coloured
    spacing: 6

    Text {
        text: bt.title
        color: Theme.textMuted
        font.pixelSize: 11
        font.weight: Font.DemiBold
        font.letterSpacing: 0.9
    }
    Repeater {
        model: bt.rows
        delegate: Item {
            id: r
            required property var modelData
            readonly property bool tokensOnly: modelData.tokensOnly === true
            readonly property real share: tokensOnly ? modelData.tokenShare : modelData.costShare
            readonly property color tint: bt.kind !== "project" ? Theme.engineColor(modelData.engine) : Theme.accent
            Layout.fillWidth: true
            implicitHeight: 28

            Text {
                id: nm
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(120, parent.width * 0.3)
                text: bt.kind === "engine" ? Theme.engineName(r.modelData.name)
                      : bt.kind === "project" ? Store.projectName(r.modelData.name)
                      : (r.modelData.name === "" ? "default model" : r.modelData.name)
                color: Theme.text
                font.pixelSize: 12
                elide: Text.ElideRight
            }
            Rectangle {
                id: track
                anchors.left: nm.right
                anchors.leftMargin: 10
                anchors.right: val.left
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                height: 8
                radius: Theme.rad(4)
                color: Theme.surfaceRaised
                Rectangle {
                    width: Math.max(r.share > 0 ? 3 : 0, parent.width * Math.min(1, r.share))
                    height: parent.height
                    radius: Theme.rad(4)
                    color: r.tokensOnly ? Theme.alpha(r.tint, 0.4) : r.tint
                }
            }
            Text {
                id: val
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: 150
                horizontalAlignment: Text.AlignRight
                text: r.tokensOnly ? "tokens only · " + Fmt.tokens(r.modelData.inTokens + r.modelData.outTokens)
                                   : Fmt.cost(r.modelData.costUsd) + " · " + Fmt.tokens(r.modelData.inTokens + r.modelData.outTokens)
                color: r.tokensOnly ? Theme.textFaint : Theme.textSecondary
                font.pixelSize: 11
                font.family: Theme.fontMono
            }
        }
    }
}
