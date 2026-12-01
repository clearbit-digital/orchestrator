import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// Settings → Appearance: theme cards, accent, window effects and a live preview.
// Everything applies at once and is remembered (ui/* settings).
RowLayout {
    id: tab
    spacing: 0

    function save(key, v) { App.setSetting("ui/" + key, v) }
    function pickTheme(id) {
        Theme.accentOverride = ""
        save("accent", "")
        Theme.apply(id)
        save("theme", id)
        setCorners(id === "mocha" ? "square" : "soft")
    }
    function setCorners(c) { Theme.corners = c; save("corners", c) }
    function pickAccent(hex) { Theme.setAccent(hex); save("accent", hex) }
    function reset() {
        pickTheme(Theme.name)
        Theme.panelOpacity = 0.7; save("opacity", 70)
        Theme.glass = true; save("glass", true)
        Theme.compact = false; save("compact", false)
    }
    function tomlText() {
        return "# Orchestrator appearance preset\n"
            + 'theme = "' + Theme.name + '"\n'
            + 'accent = "' + Theme.accent.toString() + '"\n'
            + "opacity = " + Math.round(Theme.panelOpacity * 100) + "\n"
            + "transparency = " + Theme.glass + "\n"
            + 'corners = "' + Theme.corners + '"\n'
            + "compact = " + Theme.compact + "\n"
    }
    readonly property string configPath: App.homePath() + "/.config/orchestrator/theme.toml"
    property int dirty: 0

    readonly property var presets: [
        { id: "dark", label: "Dark", win: "#0d0e11", side: "#111216", edge: "#30323b", line: "#22242b" },
        { id: "daylight", label: "Daylight", win: "#f8fafb", side: "#e5efff", edge: "#b9c6dc", line: "#d4deed" },
        { id: "mocha", label: "Mocha", win: "#1e1e2e", side: "#181825", edge: "#45475a", line: "#313244" }
    ]
    readonly property var swatchesDark: [["Blue", "#89b4fa"], ["Lavender", "#b4befe"], ["Mauve", "#cba6f7"], ["Teal", "#94e2d5"],
                                          ["Green", "#a6e3a1"], ["Peach", "#fab387"], ["Maroon", "#eba0ac"], ["Pink", "#f5c2e7"]]
    readonly property var swatchesLight: [["Blue", "#1e66f5"], ["Lavender", "#7287fd"], ["Mauve", "#8839ef"], ["Teal", "#179299"],
                                           ["Green", "#40a02b"], ["Peach", "#fe640b"], ["Maroon", "#e64553"], ["Pink", "#ea76cb"]]
    readonly property var swatches: Theme.name === "daylight" ? swatchesLight : swatchesDark
    readonly property string accentHex: Theme.accent.toString().toUpperCase()
    readonly property string accentName: {
        for (const s of swatches) if (s[1].toLowerCase() === Theme.accent.toString().toLowerCase()) return s[0]
        return Theme.accentOverride === "" ? "Default" : "Custom"
    }
    readonly property string themeLabel: { for (const p of presets) if (p.id === Theme.name) return p.label; return "" }

    component Hdr: Rectangle {
        property string label
        property string value
        Layout.fillWidth: true
        implicitHeight: 30
        color: "transparent"
        Rectangle { width: parent.width; height: 1; color: Theme.border }
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
        Text {
            x: 21; anchors.verticalCenter: parent.verticalCenter
            text: parent.label.toUpperCase()
            color: Theme.textMuted
            font.pixelSize: 11; font.weight: Font.Medium; font.letterSpacing: 0.66
        }
        Text {
            anchors.right: parent.right; anchors.rightMargin: 21; anchors.verticalCenter: parent.verticalCenter
            text: parent.value
            color: Theme.textMuted
            font.family: Theme.fontMono; font.pixelSize: 11
        }
    }
    component Mono: Text {
        color: Theme.textMuted
        font.family: Theme.fontMono
        font.pixelSize: 12
    }
    component Row40: Item {
        id: r40
        property string label
        property bool dim: false
        default property alias controls: holder.data
        Layout.fillWidth: true
        implicitHeight: 40
        opacity: dim ? 0.4 : 1
        Rectangle { visible: r40.Layout.row > 0 || true; width: parent.width; height: 1; color: Theme.border }
        Text { x: 20; anchors.verticalCenter: parent.verticalCenter; text: r40.label; color: Theme.text; font.pixelSize: 13 }
        Row { id: holder; anchors.right: parent.right; anchors.rightMargin: 20; anchors.verticalCenter: parent.verticalCenter; spacing: 16 }
    }
    component Rail: Slider {
        id: sl
        implicitWidth: 150
        implicitHeight: 18
        padding: 0
        background: Item {
            Rectangle { y: 7.5; width: parent.width; height: 3; color: Theme.track }
            Rectangle { y: 7.5; width: sl.visualPosition * parent.width; height: 3; color: Theme.accent }
        }
        handle: Rectangle {
            x: sl.visualPosition * (sl.availableWidth - width)
            width: 8; height: 18
            color: Theme.accent
        }
    }

    ColorDialog {
        id: colorDialog
        title: "Accent colour"
        selectedColor: Theme.accent
        onAccepted: { tab.pickAccent(selectedColor.toString()); tab.dirty++ }
    }

    // ---- main column ----------------------------------------------------------------------
    Flickable {
        id: main
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentHeight: col.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: col
            width: main.width
            spacing: 0

            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                Row {
                    x: 20; anchors.bottom: parent.bottom; anchors.bottomMargin: 12
                    spacing: 12
                    Text { text: "Appearance"; color: Theme.text; font.pixelSize: 20; font.weight: Font.DemiBold; font.letterSpacing: -0.2 }
                    Mono { text: "6 settings"; anchors.baseline: parent.children[0].baseline }
                }
                Mono { anchors.right: parent.right; anchors.rightMargin: 20; anchors.bottom: parent.bottom; anchors.bottomMargin: 12; text: "applies instantly"; font.pixelSize: 11 }
            }

            // ---- theme ----
            Hdr { label: "Theme"; value: tab.themeLabel }
            GridLayout {
                Layout.fillWidth: true
                Layout.margins: 20
                Layout.topMargin: 16
                Layout.bottomMargin: 16
                columns: 3
                columnSpacing: 12
                rowSpacing: 12
                Repeater {
                    model: tab.presets
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        readonly property bool on: Theme.name === modelData.id
                        Layout.fillWidth: true
                        Layout.preferredHeight: 103
                        color: on ? Theme.selected : cardHit.containsMouse ? Theme.hover : Theme.surface
                        border.width: 1
                        border.color: on ? Theme.selBorder : Theme.border
                        clip: true
                        Item {
                            width: parent.width - 2; height: 72; x: 1; y: 1
                            clip: true
                            Rectangle { anchors.fill: parent; color: card.modelData.win }
                            Rectangle { width: 40; height: parent.height; color: card.modelData.side }
                            Rectangle { x: 40; width: 1; height: parent.height; color: card.modelData.line }
                            Rectangle { x: 40; width: parent.width - 40; height: 12; color: "transparent"
                                        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: card.modelData.line } }
                            Rectangle { x: 4; y: 18; width: 32; height: 7; color: Theme.alpha(Theme.accent, 0.35) }
                            Rectangle { x: 4; y: 30; width: 24; height: 4; color: card.modelData.line }
                            Rectangle { x: 4; y: 38; width: 28; height: 4; color: card.modelData.line }
                            Rectangle { x: 52; y: 22; width: 64; height: 5; color: Theme.accent }
                            Rectangle { x: 52; y: 33; width: 100; height: 4; color: card.modelData.line }
                            Rectangle { x: 52; y: 42; width: 84; height: 4; color: card.modelData.line }
                            Rectangle { x: 52; y: 54; width: 40; height: 10; color: Theme.accent }
                        }
                        Rectangle { x: 1; y: 73; width: parent.width - 2; height: 1; color: Theme.border }
                        Text { x: 10; y: 74; height: 28; verticalAlignment: Text.AlignVCenter; text: card.modelData.label; color: Theme.text; font.pixelSize: 12 }
                        Icon { visible: card.on; anchors.right: parent.right; anchors.rightMargin: 10; y: 81; name: "check"; size: 14; color: Theme.accent }
                        MouseArea { id: cardHit; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: { tab.pickTheme(card.modelData.id); tab.dirty++ } }
                    }
                }
            }

            // ---- accent ----
            Hdr { label: "Accent"; value: tab.accentHex }
            Flow {
                Layout.fillWidth: true
                Layout.margins: 20
                Layout.topMargin: 14
                Layout.bottomMargin: 14
                spacing: 8
                Repeater {
                    model: tab.swatches
                    delegate: Rectangle {
                        id: sw
                        required property var modelData
                        readonly property bool on: modelData[1].toLowerCase() === Theme.accent.toString().toLowerCase()
                        width: 28; height: 28
                        color: modelData[1]
                        border.width: 1; border.color: Theme.border
                        Rectangle { visible: sw.on; anchors.fill: parent; anchors.margins: -3; color: "transparent"; border.width: 1; border.color: Theme.accent }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { tab.pickAccent(sw.modelData[1]); tab.dirty++ } }
                        Tip { visible: swHover.hovered; text: sw.modelData[0] }
                        HoverHandler { id: swHover }
                    }
                }
                Rectangle {
                    width: 28; height: 28
                    color: customHit.containsMouse ? Theme.hover : "transparent"
                    border.width: 1; border.color: Theme.borderStrong
                    Icon { anchors.centerIn: parent; name: "plus"; size: 12; color: Theme.textMuted }
                    MouseArea { id: customHit; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: colorDialog.open() }
                }
            }

            // ---- window & effects ----
            Hdr { label: "Window & effects"; value: "4" }
            Row40 {
                label: "Transparency"
                dim: !Theme.framed
                Toggle { checked: Theme.glass; enabled: Theme.framed; onToggled: { Theme.glass = checked; tab.save("glass", checked); tab.dirty++ } }
            }
            Row40 {
                label: "Panel opacity"
                dim: !Theme.framed || !Theme.glass
                Mono { width: 42; horizontalAlignment: Text.AlignRight; text: Math.round(Theme.panelOpacity * 100) + "%"; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                Rail { from: 20; to: 100; stepSize: 2; value: Theme.panelOpacity * 100; enabled: Theme.framed && Theme.glass
                       onMoved: { Theme.panelOpacity = value / 100; tab.save("opacity", Math.round(value)); tab.dirty++ } }
            }
            Row40 {
                label: "Window corners"
                Segmented {
                    stretch: false
                    options: [{ value: "square", label: "Square" }, { value: "soft", label: "Soft" }, { value: "round", label: "Round" }]
                    value: Theme.corners
                    onActivated: (v) => { tab.setCorners(v); tab.dirty++ }
                }
            }
            Row40 {
                label: "Compact layout"
                Toggle { checked: Theme.compact; onToggled: { Theme.compact = checked; tab.save("compact", checked); tab.dirty++ } }
            }
            Item { Layout.preferredHeight: 12 }
        }
    }

    // ---- details aside --------------------------------------------------------------------
    Rectangle {
        Layout.preferredWidth: 252
        Layout.fillHeight: true
        color: Theme.flat ? Theme.sideBg : "transparent"
        Rectangle { width: 1; height: parent.height; color: Theme.border }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 20
            spacing: 18

            // live preview of the window
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 130
                color: Theme.alpha(Theme.win, Theme.winAlpha)
                border.width: 1; border.color: Theme.edge
                clip: true
                Rectangle { width: 54; height: parent.height; color: Theme.sideBg }
                Rectangle { x: 54; width: 1; height: parent.height; color: Theme.border }
                Rectangle { x: 54; width: parent.width - 54; height: 16; color: "transparent"
                            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border } }
                Rectangle { x: 6; y: 24; width: 42; height: 9; color: Theme.selected }
                Rectangle { x: 6; y: 40; width: 30; height: 4; color: Theme.track }
                Rectangle { x: 6; y: 50; width: 36; height: 4; color: Theme.track }
                Column {
                    x: 66; y: 30; spacing: 8
                    Rectangle { width: 70; height: 5; color: Theme.track }
                    Rectangle { width: 52; height: 5; color: Theme.accent }
                    Rectangle { width: 86; height: 5; color: Theme.track }
                }
                Rectangle { x: parent.width - 52; y: parent.height - 24; width: 40; height: 14; color: Theme.accent }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Text { text: tab.themeLabel + " · " + tab.accentName; color: Theme.text; font.pixelSize: 15; font.weight: Font.DemiBold }
                Text { text: "Colour theme preset"; color: Theme.textMuted; font.pixelSize: 12 }
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 8
                rowSpacing: 10
                Repeater {
                    model: [
                        ["Accent", tab.accentHex],
                        ["Opacity", Math.round(Theme.panelOpacity * 100) + "%"],
                        ["Corners", Theme.corners.charAt(0).toUpperCase() + Theme.corners.slice(1)]
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        Text { Layout.preferredWidth: 84; text: parent.modelData[0]; color: Theme.textMuted; font.pixelSize: 12 }
                        Mono { Layout.fillWidth: true; text: parent.modelData[1]; color: Theme.text }
                    }
                }
                RowLayout {
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    Text { Layout.preferredWidth: 84; Layout.alignment: Qt.AlignTop; text: "Config"; color: Theme.textMuted; font.pixelSize: 12 }
                    Mono { Layout.fillWidth: true; text: App.shortenPath(tab.configPath); color: Theme.text; wrapMode: Text.WrapAnywhere }
                }
            }
            Item { Layout.fillHeight: true }
            Mono {
                visible: Theme.fontPending
                Layout.fillWidth: true
                text: "typeface changes after a restart"
                color: Theme.warning
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Btn {
                    Layout.fillWidth: true
                    variant: "primary"
                    text: "Save preset"
                    onClicked: {
                        const p = App.saveTextFile(tab.configPath, tab.tomlText())
                        if (p !== "") { tab.dirty = 0; Store.toast("Preset saved", App.shortenPath(p), "", "info") }
                    }
                }
                Btn { Layout.fillWidth: true; text: "Reset"; onClicked: { tab.reset(); tab.dirty = 0 } }
            }
        }
    }
}
