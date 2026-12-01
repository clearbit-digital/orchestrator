import QtQuick
import Orchestrator

// Markdown prose + highlighted code blocks.
Column {
    id: mv
    property string markdown
    property color textColor: Theme.text
    property bool streaming: false
    readonly property var segments: { Ui.colors; return Ui.markdown(mv.markdown) }
    spacing: 10

    Repeater {
        model: mv.segments
        delegate: Item {
            id: seg
            required property var modelData
            width: mv.width
            height: loader.height
            Loader {
                id: loader
                width: parent.width
                sourceComponent: seg.modelData.type === "code" ? codeC : mdC
                Component {
                    id: mdC
                    TextEdit {
                        width: loader.width
                        textFormat: TextEdit.RichText
                        text: seg.modelData.html
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        color: mv.textColor
                        font.pixelSize: 13
                        selectionColor: Theme.alpha(Theme.accent, 0.45)
                        selectedTextColor: Theme.text
                        onLinkActivated: (link) => Store.openLink(link)
                        HoverHandler { cursorShape: parent.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor }
                    }
                }
                Component {
                    id: codeC
                    CodeBlock {
                        width: loader.width
                        code: seg.modelData.code
                        lang: seg.modelData.lang
                    }
                }
            }
        }
    }
}
