pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// "Allowed workers": which harnesses / models an orchestrator's workers may use.
// Policy map {engine: [models]} — key present = allowed, [] = any model, missing = not
// allowed, {} = no restriction. The first model of a list is the default.
//   New agent dialog:  WorkerPolicyEditor { id: wpe }  …  workerPolicy: wpe.policy
//   Live (orchestrator header / inspector):  WorkerPolicyEditor { agent: orch; compact: true }
ColumnLayout {
    id: pe
    property var policy: ({})
    property var agent: null                 // when set, reads/writes agent.workerPolicy directly
    property bool compact: false             // collapsed one-line summary that expands on click
    property bool expanded: !compact
    property var engines: ["claude", "cmd", "cursor", "codex", "opencode", "ollama"].filter(e => (e !== "cursor" || App.cursorAvailable) && (e !== "codex" || App.codexAvailable) && (e !== "opencode" || App.opencodeAvailable) && (e !== "ollama" || App.ollamaAvailable))
    // "Confirm each worker before it starts" (agent.confirmSpawns when `agent` is set;
    // otherwise read this when creating: App.createAgent({…, confirmSpawns: editor.confirmSpawns}))
    property bool confirmSpawns: {
        const v = App.setting("orchestrator/confirmSpawns", true)
        return v === true || v === "true"
    }
    property bool showConfirmSwitch: true
    readonly property bool confirmOn: agent ? agent.confirmSpawns === true : confirmSpawns
    signal edited(var policy)
    signal confirmSpawnsEdited(bool on)

    readonly property var current: agent ? (agent.workerPolicy || {}) : (policy || {})
    readonly property bool unrestricted: Object.keys(current).length === 0
    readonly property string summary: {
        if (unrestricted) return "Any harness, any model"
        const parts = engines.filter(e => current[e] !== undefined).map(e => engineSummary(e))
        return parts.length > 0 ? parts.join("; ") : "Nothing allowed"
    }
    property var specific: ({})              // engine -> true while "Only these" is chosen with no models yet

    spacing: 8
    Layout.fillWidth: true

    // `rev` only makes bindings re-evaluate (favourites aren't notifiable)
    function favsOf(e, rev) { return App.favouriteModels(e) }
    function available(e) { return App.engineAvailable(e) }
    function allowed(e) { return unrestricted || current[e] !== undefined }
    function modelsOf(e) { return unrestricted ? [] : (current[e] || []) }
    function engineSummary(e) {
        const ms = modelsOf(e)
        const name = Theme.engineName(e)
        if (ms.length === 0) return name + " · any model"
        if (ms.length === 1) return name + " · " + Fmt.shortModel(ms[0]) + " only"
        return name + " · " + ms.map(m => Fmt.shortModel(m)).join(", ")
    }
    function explicitMap() {
        const p = {}
        if (unrestricted) { for (const e of engines) p[e] = [] }
        else for (const k in current) p[k] = (current[k] || []).slice()
        return p
    }
    function normalize(p) {
        const keys = Object.keys(p)
        if (keys.length === engines.length && engines.every(e => p[e] !== undefined && p[e].length === 0)) return {}
        return p
    }
    function apply(p) {
        const n = normalize(p)
        if (agent) agent.workerPolicy = n
        else policy = n
        edited(n)
    }
    function setEngine(e, on) {
        const p = explicitMap()
        if (on) { if (p[e] === undefined) p[e] = [] }
        else delete p[e]
        apply(p)
    }
    function setModels(e, list) {
        const p = explicitMap()
        p[e] = list
        apply(p)
    }
    function setConfirm(on) {
        if (agent) agent.confirmSpawns = on
        else confirmSpawns = on
        confirmSpawnsEdited(on)
    }
    function setSpecific(e, on) {
        const s = Object.assign({}, specific)
        s[e] = on
        specific = s
        if (!on) setModels(e, [])
    }

    // ---- toggleable model chip ------------------------------------------------------
    component ModelChip: AbstractButton {
        id: chip
        property bool on: false
        property bool isDefault: false
        property bool canMoveEarlier: false
        property color tint: Theme.accent
        signal moveEarlier()
        implicitHeight: 26
        implicitWidth: chipRow.implicitWidth + 18
        hoverEnabled: true
        background: Rectangle {
            radius: Theme.rad(13)
            color: chip.on ? Theme.alpha(chip.tint, chip.hovered ? 0.2 : 0.14)
                           : chip.hovered ? Theme.hover : "transparent"
            border.color: chip.on ? Theme.alpha(chip.tint, 0.45) : chip.hovered ? Theme.borderStrong : Theme.border
            Behavior on color { ColorAnimation { duration: Theme.durFast } }
        }
        contentItem: Item {
            Row {
                id: chipRow
                anchors.centerIn: parent
                spacing: 5
                Icon {
                    name: chip.on ? "check" : "plus"
                    size: 11
                    color: chip.on ? chip.tint : Theme.textFaint
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: chip.text
                    color: chip.on ? Theme.text : Theme.textMuted
                    font.pixelSize: 12
                    font.family: Theme.fontMono
                    anchors.verticalCenter: parent.verticalCenter
                }
                Rectangle {
                    visible: chip.isDefault
                    width: defText.implicitWidth + 8
                    height: 15
                    radius: Theme.rad(4)
                    color: Theme.alpha(chip.tint, 0.22)
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        id: defText
                        anchors.centerIn: parent
                        text: "default"
                        color: chip.tint
                        font.pixelSize: 9
                        font.weight: Font.Bold
                        font.letterSpacing: 0.3
                    }
                }
                IconBtn {
                    visible: chip.canMoveEarlier && chip.hovered
                    boxSize: 16
                    iconSize: 11
                    iconName: "arrow-left"
                    tip: "Move earlier"
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: chip.moveEarlier()
                }
            }
        }
    }

    // ---- compact summary row ------------------------------------------------------
    AbstractButton {
        id: summaryBtn
        visible: pe.compact
        Layout.fillWidth: true
        implicitHeight: Theme.controlHeight + 2
        hoverEnabled: true
        onClicked: pe.expanded = !pe.expanded
        background: Rectangle {
            radius: Theme.r2
            color: summaryBtn.hovered ? "#1f2027" : Theme.surfaceRaised
            border.color: pe.expanded ? Theme.borderStrong : summaryBtn.hovered ? Theme.borderStrong : Theme.border
            Behavior on color { ColorAnimation { duration: Theme.durFast } }
        }
        contentItem: RowLayout {
            spacing: 8
            Item { Layout.preferredWidth: 2 }
            Icon { name: "users"; size: 15; color: Theme.textFaint }
            Text {
                text: "Allowed workers"
                color: Theme.textSecondary
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Text {
                Layout.fillWidth: true
                text: pe.summary
                color: pe.unrestricted ? Theme.textFaint : Theme.text
                font.pixelSize: 12
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignRight
            }
            Icon {
                visible: pe.showConfirmSwitch && pe.confirmOn
                name: "shield-check"
                size: 13
                color: Theme.textFaint
                HoverHandler { id: confHov }
                Tip { visible: confHov.hovered; text: "You confirm each worker before it starts" }
            }
            Icon {
                name: "chevron-down"
                size: 14
                color: Theme.textFaint
                rotation: pe.expanded ? 180 : 0
                Behavior on rotation { NumberAnimation { duration: Theme.dur } }
            }
            Item { Layout.preferredWidth: 2 }
        }
    }

    // ---- full header (non-compact) ----------------------------------------------------
    RowLayout {
        visible: !pe.compact
        Layout.fillWidth: true
        spacing: 6
        Text {
            text: "Allowed workers"
            color: Theme.textSecondary
            font.pixelSize: 12
            font.weight: Font.Medium
        }
        Text {
            Layout.fillWidth: true
            text: pe.summary
            color: Theme.textFaint
            font.pixelSize: 12
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignRight
        }
    }

    // ---- engines -----------------------------------------------------------------
    Repeater {
        model: pe.expanded ? pe.engines : []
        delegate: Rectangle {
            id: row
            required property string modelData
            readonly property string engine: modelData
            readonly property color tint: Theme.engineColor(engine)
            readonly property bool avail: pe.available(engine)
            readonly property bool on: avail && pe.allowed(engine)
            readonly property var models: pe.modelsOf(engine)
            readonly property bool specificMode: models.length > 0 || pe.specific[engine] === true
            readonly property var favs: pe.favsOf(engine, Store.favRev)
            // Same list the new-agent model picker offers: favourites first, then the rest of the harness's models
            readonly property var offered: (App.cursorVersion, favs.concat(App.modelsFor(engine).filter(m => m !== "" && favs.indexOf(m) < 0)))
            readonly property var otherModels: offered.filter(m => models.indexOf(m) < 0)
            // The first few as chips; the rest sit behind "Other models…"
            readonly property var quickModels: otherModels.slice(0, 4)
            readonly property int allowedCount: pe.engines.filter(e => pe.available(e) && pe.allowed(e)).length
            readonly property bool lastOne: on && allowedCount <= 1

            Layout.fillWidth: true
            implicitHeight: rowCol.implicitHeight + 20
            radius: Theme.r3
            color: on ? Theme.alpha(tint, 0.04) : Theme.surfaceRaised
            border.color: on ? Theme.alpha(tint, 0.28) : Theme.border
            Behavior on border.color { ColorAnimation { duration: Theme.dur } }

            ColumnLayout {
                id: rowCol
                x: 12
                y: 10
                width: parent.width - 24
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    EngineMark { engine: row.engine; size: 22; opacity: row.avail ? 1 : 0.5 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            text: Theme.engineName(row.engine)
                            color: row.avail ? Theme.text : Theme.textMuted
                            font.pixelSize: 13
                            font.weight: Font.Medium
                        }
                        Text {
                            Layout.fillWidth: true
                            text: !row.avail ? "Not installed"
                                  : !row.on ? "Workers can't use this harness"
                                  : row.models.length === 0 ? "Any model"
                                  : Fmt.plural(row.models.length, "model") + " · " + Fmt.shortModel(row.models[0]) + " by default"
                            color: !row.avail ? Theme.danger : Theme.textFaint
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }
                    Segmented {
                        id: modeSeg
                        visible: row.on
                        stretch: false
                        segmentHeight: 22
                        options: [{ value: false, label: "Any model" }, { value: true, label: "Only these" }]
                        value: row.specificMode
                        onActivated: (v) => {
                            pe.setSpecific(row.engine, v)
                            modeSeg.value = Qt.binding(() => row.specificMode)
                        }
                    }
                    Toggle {
                        id: sw
                        enabled: row.avail && !row.lastOne
                        checked: row.on
                        onToggled: {
                            const v = checked
                            checked = Qt.binding(() => row.on)
                            pe.setEngine(row.engine, v)
                        }
                        HoverHandler { id: swHov }
                        Tip {
                            visible: swHov.hovered && (row.lastOne || !row.avail)
                            text: !row.avail ? Theme.engineName(row.engine) + " isn't installed" : "At least one harness must stay allowed"
                        }
                    }
                }

                Flow {
                    visible: row.on && row.specificMode
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: row.models
                        delegate: ModelChip {
                            id: selChip
                            required property string modelData
                            required property int index
                            text: Fmt.shortModel(modelData)
                            on: true
                            tint: row.tint
                            isDefault: index === 0
                            canMoveEarlier: index > 0
                            onClicked: pe.setModels(row.engine, row.models.filter((m, i) => i !== index))
                            onMoveEarlier: {
                                const l = row.models.slice()
                                const t = l[index - 1]; l[index - 1] = l[index]; l[index] = t
                                pe.setModels(row.engine, l)
                            }
                            Tip { visible: selChip.hovered; text: selChip.modelData + (selChip.index === 0 ? " · default" : "") + " — click to remove" }
                        }
                    }
                    Repeater {
                        model: row.quickModels
                        delegate: ModelChip {
                            required property string modelData
                            text: Fmt.shortModel(modelData)
                            on: false
                            tint: row.tint
                            onClicked: pe.setModels(row.engine, row.models.concat([modelData]))
                        }
                    }
                    ModelChip {
                        id: otherChip
                        text: "Other models…"
                        on: false
                        onClicked: otherPop.open()
                        Popup {
                            id: otherPop
                            y: otherChip.height + 4
                            width: 300
                            padding: 10
                            margins: 8
                            scale: Store.uiScale
                            transformOrigin: Popup.TopLeft
                            onOpened: otherCombo.forceActiveFocus()
                            function add(v) {
                                const m = (v || "").trim()
                                if (m !== "" && row.models.indexOf(m) < 0) pe.setModels(row.engine, row.models.concat([m]))
                                otherCombo.editText = ""
                                otherPop.close()
                            }
                            background: Rectangle {
                                color: Theme.surfaceRaised
                                radius: Theme.r3
                                border.color: Theme.borderStrong
                                Shadow { radius: Theme.r3; layers: 5 }
                            }
                            contentItem: ColumnLayout {
                                spacing: 8
                                Text {
                                    text: "Allow another " + Theme.engineShort(row.engine) + " model"
                                    color: Theme.textSecondary
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Combo {
                                        id: otherCombo
                                        Layout.fillWidth: true
                                        editable: true
                                        searchable: true
                                        mono: true
                                        currentIndex: -1
                                        model: (App.cursorVersion, App.modelsFor(row.engine)).filter(m => m !== "" && row.models.indexOf(m) < 0)
                                        labelFn: (v) => v
                                        placeholder: "model id…"
                                        onAccepted: otherPop.add(editText)
                                        onActivated: (i) => otherPop.add(model[i])
                                    }
                                    Btn {
                                        text: "Add"
                                        enabled: otherCombo.editText.trim() !== ""
                                        onClicked: otherPop.add(otherCombo.editText)
                                    }
                                }
                            }
                        }
                    }
                }
                Text {
                    visible: row.on && row.specificMode
                    Layout.fillWidth: true
                    text: row.models.length === 0 ? "Pick one or more — until then any model is allowed."
                                                  : "The first model is the default when the orchestrator doesn't choose one."
                    color: Theme.textFaint
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    // ---- confirm each spawn ---------------------------------------------------------
    Rectangle {
        visible: pe.showConfirmSwitch && pe.expanded
        Layout.fillWidth: true
        implicitHeight: confRow.implicitHeight + 20
        radius: Theme.r3
        color: Theme.surfaceRaised
        border.color: Theme.border
        RowLayout {
            id: confRow
            x: 12
            y: 10
            width: parent.width - 24
            spacing: 10
            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 2; name: "shield-check"; size: 16; color: pe.confirmOn ? Theme.accent : Theme.textFaint }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Confirm each worker before it starts"
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.Medium
                }
                Text {
                    Layout.fillWidth: true
                    text: "Review the job and the model the orchestrator picked for every worker — change it or decline."
                    color: Theme.textFaint
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }
            Toggle {
                id: confSw
                checked: pe.confirmOn
                onToggled: {
                    const v = checked
                    checked = Qt.binding(() => pe.confirmOn)
                    pe.setConfirm(v)
                }
            }
        }
    }
}
