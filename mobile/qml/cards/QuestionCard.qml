import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// A question from an agent (to you, or to another agent you can answer for).
Card {
    id: card
    property var agent: null
    property string fromName
    property string toName
    property string text
    property var suggestions: []
    property date when: new Date()
    signal answered(string text)

    accentColor: Theme.warning
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        CardHeader {
            agent: card.agent
            action: card.toName === "you" ? "Asks you" : "Asks " + card.toName + " — you can answer"
            actionColor: Theme.warning
            when: card.when
        }
        Text {
            Layout.fillWidth: true
            text: card.text
            color: Theme.text
            font.pixelSize: Theme.fsBody
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }
        Flow {
            Layout.fillWidth: true
            visible: card.suggestions.length > 0
            spacing: Theme.s2
            Repeater {
                model: card.suggestions
                Chip {
                    required property string modelData
                    text: modelData
                    onClicked: card.answered(modelData)
                }
            }
        }
        AnswerField {
            Layout.fillWidth: true
            placeholder: card.toName === "you" ? "Answer " + card.fromName + "…" : "Answer " + card.fromName + " as you…"
            onSubmitted: (t) => card.answered(t)
        }
    }
}
