import QtQuick
import OrchestratorMobile

// Agent markdown (bold, italics, inline code, lists, headings, fenced code) as rich text.
Text {
    id: md
    property string markdown
    property int basePx: Theme.fsBody
    text: Fmt.markdown(markdown)
    textFormat: Text.RichText
    wrapMode: Text.Wrap
    color: Theme.text
    linkColor: "#9aa6ff"
    font.pixelSize: basePx
    lineHeight: 1.25
}
