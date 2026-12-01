import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Templates as T
import Orchestrator

// Styled ComboBox over a string array. labelFn/hintFn map values to display text.
ComboBox {
    id: c
    property var labelFn: null
    property var hintFn: null
    property var tintFn: null
    property string iconName: ""
    property bool mono: false
    property string placeholder: ""
    property int popupWidth: width
    // Type to filter the list (for long model lists): an editable combo filters by what is typed in
    // its field and opens the list as you type.
    property bool searchable: false
    property string query: ""
    property int kbIndex: -1          // keyboard-chosen row while filtering (-1: none)

    function matches(v) {
        if (query === "") return true
        const hay = (String(v) + " " + labelOf(v) + " " + (hintFn ? hintFn(v) : "")).toLowerCase()
        for (const t of query.toLowerCase().split(/\s+/))
            if (t !== "" && hay.indexOf(t) < 0) return false
        return true
    }
    readonly property int matchCount: {
        if (query === "") return count
        let n = 0
        for (let i = 0; i < count; ++i)
            if (matches(textAt(i))) ++n
        return n
    }
    // Next/previous row that passes the filter, from `from` (wraps).
    function stepMatch(from, dir) {
        for (let k = 1; k <= count; ++k) {
            const i = ((from + dir * k) % count + count) % count
            if (matches(textAt(i))) return i
        }
        return -1
    }
    function choose(i) {
        if (i < 0 || i >= count) return
        if (editable) editText = textAt(i)
        currentIndex = i
        activated(i)
        popup.close()
    }
    function syncEditField() {
        if (!editable || !field || field.text === editText) return
        field.text = editText
    }
    onEditTextChanged: syncEditField()
    property int focusPulls: 0
    function restoreTypingFocus() {
        if (!editable || !searchable || !popup.visible || focusPulls > 4) return
        focusPulls++
        Qt.callLater(() => {
            if (!editable || !searchable || !popup.visible || field.activeFocus) return
            const w = field.Window.window
            const next = w ? w.activeFocusItem : null
            if (next && (next instanceof TextInput || next instanceof TextEdit)) return
            field.forceActiveFocus()
        })
    }
    // Arrow keys / Enter while the filter is on. Returns true when the key was used.
    function filterKey(key) {
        if (!searchable || !popup.visible) return false
        if (key === Qt.Key_Down || key === Qt.Key_Up) {
            kbIndex = stepMatch(kbIndex < 0 ? (key === Qt.Key_Down ? -1 : 0) : kbIndex, key === Qt.Key_Down ? 1 : -1)
            return true
        }
        if ((key === Qt.Key_Return || key === Qt.Key_Enter) && kbIndex >= 0 && matches(textAt(kbIndex))) {
            choose(kbIndex)
            return true
        }
        return false
    }
    onQueryChanged: kbIndex = -1

    function labelOf(v) {
        if (labelFn) return labelFn(v)
        return (v === "" || v === undefined || v === null) ? "Default" : String(v)
    }

    implicitHeight: Theme.controlHeight
    implicitWidth: 200
    hoverEnabled: true
    font.pixelSize: 13
    font.family: mono ? Theme.fontMono : Theme.fontSans
    leftPadding: iconName !== "" ? 32 : 10
    rightPadding: 30
    displayText: labelOf(currentText)

    // The field lives inside a FocusScope so the ComboBox doesn't see a text input and never
    // inline-autocompletes what you type (it would fill in the rest of a model name and swallow keys).
    // editText is kept in step by hand.
    contentItem: editable ? editWrap : labelItem
    readonly property Item editField: field
    property Item editWrap: FocusScope {
        implicitWidth: field.implicitWidth
        implicitHeight: field.implicitHeight
        TextField {
            id: field
            focus: true
            anchors.fill: parent
            background: null
            leftPadding: 0
            rightPadding: 0
            topPadding: 0
            bottomPadding: 0
            autoScroll: true
            readOnly: !c.searchable && c.down
            inputMethodHints: c.inputMethodHints
            validator: c.validator
            selectByMouse: true
            color: Theme.text
            selectionColor: Theme.alpha(Theme.accent, 0.45)
            selectedTextColor: Theme.text
            placeholderText: c.placeholder
            placeholderTextColor: Theme.textFaint
            font: c.font
            verticalAlignment: Text.AlignVCenter
            Component.onCompleted: c.syncEditField()
            onTextEdited: {
                if (c.editText !== text) c.editText = text
                if (!c.searchable) return
                c.focusPulls = 0
                c.query = text.trim()
                if (!c.popup.visible) c.popup.open()
                if (!activeFocus) forceActiveFocus()
            }
            onActiveFocusChanged: if (!activeFocus) c.restoreTypingFocus()
            onAccepted: c.accepted()
            Keys.onPressed: (e) => { if (c.filterKey(e.key)) e.accepted = true }
        }
    }
    property Item labelItem: Text {
        text: c.displayText
        color: Theme.text
        font: c.font
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }

    indicator: Icon {
        x: c.width - width - 10
        y: (c.height - height) / 2
        name: "chevron-down"
        size: 14
        color: c.hovered ? Theme.textSecondary : Theme.textFaint
        rotation: c.popup.visible ? 180 : 0
        Behavior on rotation { NumberAnimation { duration: Theme.dur } }
    }

    background: Rectangle {
        radius: Theme.r2
        color: c.down || c.popup.visible ? Theme.fieldFocus : Theme.field
        border.color: c.activeFocus || (c.editable && field.activeFocus) || c.popup.visible ? Theme.alpha(Theme.accent, 0.8)
                    : c.hovered ? Theme.borderStrong : Theme.border
        Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
        Icon {
            visible: c.iconName !== ""
            name: c.iconName
            size: 15
            color: Theme.textFaint
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    delegate: ItemDelegate {
        id: dlg
        required property var modelData
        required property int index
        readonly property string hint: c.hintFn ? c.hintFn(modelData) : ""
        readonly property bool shown: c.matches(modelData)
        width: ListView.view ? ListView.view.width : c.width
        height: !shown ? 0 : hint !== "" ? 44 : 30
        visible: shown
        highlighted: c.kbIndex >= 0 ? c.kbIndex === index : c.highlightedIndex === index
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        leftPadding: 10
        rightPadding: 10
        contentItem: Item {
            Column {
                id: optCol
                anchors.left: parent.left
                anchors.right: check.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Row {
                    spacing: 7
                    Rectangle {
                        visible: c.tintFn !== null
                        width: 7; height: 7; radius: Theme.rad(3.5)
                        color: c.tintFn ? c.tintFn(dlg.modelData) : "transparent"
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        width: Math.min(implicitWidth, optCol.width - (c.tintFn !== null ? 14 : 0))
                        text: c.labelOf(dlg.modelData)
                        color: Theme.text
                        font.pixelSize: 13
                        font.family: c.mono && dlg.modelData !== "" ? Theme.fontMono : Theme.fontSans
                        elide: Text.ElideRight
                    }
                }
                Text {
                    visible: dlg.hint !== ""
                    text: dlg.hint
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                    width: parent.width
                }
            }
            Icon {
                id: check
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                name: "check"
                size: 14
                color: Theme.accent
                visible: c.currentIndex === dlg.index
            }
        }
        background: Rectangle {
            radius: Theme.rad(5)
            color: dlg.highlighted || dlg.hovered ? Theme.selected : "transparent"
        }
    }

    popup: Popup {
        y: c.height + 4
        width: c.popupWidth
        focus: false
        popupType: Popup.Item
        scale: Store.uiScale
        transformOrigin: Popup.TopLeft
        implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, 340)
        padding: 4
        enter: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 110 }
                NumberAnimation { property: "scale"; from: Store.uiScale * 0.98; to: Store.uiScale; duration: 130; easing.type: Easing.OutCubic }
            }
        }
        exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }
        onAboutToShow: if (c.searchable) field.forceActiveFocus()
        onClosed: { c.query = ""; c.kbIndex = -1 }
        contentItem: ColumnLayout {
            spacing: 4
            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, 300)
                clip: true
                model: c.popup.visible ? c.delegateModel : null
                currentIndex: c.highlightedIndex
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                onContentHeightChanged: if (c.kbIndex >= 0) positionViewAtIndex(c.kbIndex, ListView.Contain)
            }
            Text {
                visible: c.searchable && c.query !== "" && c.matchCount === 0
                Layout.fillWidth: true
                Layout.margins: 6
                text: c.editable ? "No matches — Enter uses what you typed" : "No matches"
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
        background: Rectangle {
            color: Theme.surfaceRaised
            radius: Theme.r3
            border.color: Theme.borderStrong
            Shadow { radius: Theme.r3; layers: 5 }
        }
    }
}
