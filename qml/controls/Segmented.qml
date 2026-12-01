import QtQuick
import Orchestrator

// Segmented control. options: [{value, label, icon?, enabled?, tint?}]
Rectangle {
    id: s
    property var options: []
    property var value
    property bool stretch: true
    property int segmentHeight: Theme.smallControlHeight
    property int segmentPadding: 24   // horizontal space around each segment's icon and label
    signal activated(var value)

    // A click shows at once, without assigning `value`: that would replace the caller's binding
    // (value: dlg.role) and the control would stop following it. Any change of `value` drops the pick.
    property var picked
    property bool hasPicked: false
    onValueChanged: hasPicked = false
    readonly property var shown: hasPicked ? picked : value

    readonly property int currentIndex: {
        for (let i = 0; i < options.length; ++i)
            if (options[i].value === shown) return i
        return -1
    }

    readonly property int pad: Theme.flat ? 0 : 3
    implicitHeight: segmentHeight + 2 * pad
    implicitWidth: row.implicitWidth + 2 * pad
    radius: Theme.r2 + 1
    color: Theme.flat ? "transparent" : Theme.bgInset
    border.color: Theme.border

    Rectangle {
        id: thumb
        readonly property Item cur: rep.count > 0 && s.currentIndex >= 0 ? rep.itemAt(s.currentIndex) : null
        visible: cur !== null
        x: cur ? cur.x + s.pad : 0
        y: s.pad
        width: cur ? cur.width : 0
        height: s.segmentHeight
        radius: Theme.r2 - 1
        color: Theme.flat ? Theme.selected : Theme.surfaceActive
        border.color: Theme.flat ? "transparent" : Theme.borderStrong
        Behavior on x { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
        Behavior on width { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
    }

    Row {
        id: row
        x: s.pad; y: s.pad
        width: s.stretch ? s.width - 2 * s.pad : implicitWidth
        Repeater {
            id: rep
            model: s.options
            delegate: MouseArea {
                id: seg
                required property var modelData
                required property int index
                readonly property bool isOn: s.currentIndex === index
                readonly property bool isEnabled: modelData.enabled === undefined || modelData.enabled
                width: s.stretch ? row.width / Math.max(1, s.options.length) : implicitWidth
                implicitWidth: segRow.implicitWidth + s.segmentPadding
                height: s.segmentHeight
                hoverEnabled: true
                cursorShape: isEnabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                enabled: isEnabled
                onClicked: { s.picked = modelData.value; s.hasPicked = true; s.activated(modelData.value) }
                Row {
                    id: segRow
                    anchors.centerIn: parent
                    spacing: 6
                    opacity: seg.isEnabled ? 1 : 0.4
                    Icon {
                        visible: !!seg.modelData.icon
                        name: seg.modelData.icon || ""
                        size: 14
                        color: seg.isOn ? (seg.modelData.tint || Theme.text) : Theme.textMuted
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: seg.modelData.label
                        color: seg.isOn ? (Theme.flat ? Theme.accent : Theme.text) : seg.containsMouse ? (Theme.flat ? Theme.text : Theme.textSecondary) : Theme.textMuted
                        font.pixelSize: Theme.flat ? 12 : 13
                        font.weight: Theme.flat ? Font.Normal : seg.isOn ? Font.DemiBold : Font.Medium
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }
        }
    }
}
