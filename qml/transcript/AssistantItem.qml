import QtQuick
import Orchestrator

TxRow {
    id: it
    required property string itemId
    required property string text
    required property bool streaming
    padTop: 10
    padBottom: 8
    gutterIcon: agent ? Icons.engineGlyph(agent.engine, "") : "sparkles"
    gutterTint: agent ? Theme.engineColor(agent.engine) : Theme.accent
    gutterOffset: -1
    copyText: streaming ? "" : text
    turnActions: !streaming

    MarkdownView {
        width: parent.width
        markdown: it.text
        streaming: it.streaming
    }
    TypingDots {
        visible: it.streaming
        tint: it.gutterTint
        topPadding: 2
    }
}
