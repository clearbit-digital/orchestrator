pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Editable model combo for one engine: engine default, rated models (best tier first), favourites,
// then everything else. A dot per row shows the tier; the current model's TierBadge sits beside it.
// `model` is input only: handle edited() (or read `value`). committed() fires only on a user choice (picked from the
// list, or typed and confirmed), for callers that save right away.
//   ModelChoice { engine: page.engine; model: page.model; onEdited: (m) => page.model = m }
RowLayout {
    id: mc
    property string engine: "claude"
    property string model: ""
    property bool showTier: true
    property string placeholder: "Default model"
    property string defaultHint: "Engine default"        // what the empty choice means here
    property int popupWidth: 300
    readonly property string value: combo.editText.trim()   // what's in the field right now
    signal edited(string model)
    signal committed(string model)

    property int rev: 0
    Connections {
        target: App
        function onFavouriteModelsChanged() { mc.rev++ }
        function onModelTiersChanged() { mc.rev++ }
    }

    readonly property var favs: (rev, Store.favRev, App.favouriteModels(engine))
    readonly property var rated: (rev, Store.favRev, App.tieredModels(engine)).filter(m => m.tier !== "")
    readonly property var choices: {
        const out = [""]
        const add = (m) => { if (m && out.indexOf(m) < 0) out.push(m) }
        for (const r of rated) add(r.model)
        for (const f of favs) add(f)
        for (const m of (App.cursorVersion, App.modelsFor(engine))) add(m)
        return out
    }

    function tierOf(m) { return m ? (rev, App.modelTier(engine, m)) : "" }
    function tierTint(t) {
        switch (t) {
        case "god": return "#f4c860"
        case "great": return Theme.success
        case "medium": return Theme.info
        case "ok": return "#9aa0ad"
        case "bad": return "#f27a5e"
        default: return Theme.textDisabled
        }
    }
    function tierLabel(t) {
        for (const x of App.tiers) if (x.id === t) return x.label
        return ""
    }

    onModelChanged: if (combo.editText !== model) combo.editText = model
    onChoicesChanged: Qt.callLater(() => { if (combo.editText !== mc.model) combo.editText = mc.model })
    Component.onCompleted: combo.editText = model

    spacing: 6

    Combo {
        id: combo
        Layout.fillWidth: true
        editable: true
        searchable: true
        mono: true
        model: mc.choices
        popupWidth: Math.max(width, mc.popupWidth)
        placeholder: mc.placeholder
        labelFn: (v) => v === "" ? "Default" : v
        tintFn: (v) => v === "" ? Theme.textFaint : mc.tierTint(mc.tierOf(v))
        hintFn: (v) => {
            if (v === "") return mc.defaultHint
            const parts = []
            const t = mc.tierLabel(mc.tierOf(v))
            if (t) parts.push(t)
            if (App.isFreeModel(mc.engine, v)) parts.push("Free")
            if (mc.favs.indexOf(v) >= 0) parts.push("★ Favourite")
            return parts.join("  ·  ")
        }
        onEditTextChanged: if (editText !== mc.model) mc.edited(editText)
        onActivated: (i) => mc.committed(mc.choices[i] || "")
    }
    Badge {
        visible: mc.value !== "" && App.isFreeModel(mc.engine, mc.value)
        text: "Free"
        tint: Theme.success
    }
    Connections {
        target: combo.editField
        function onEditingFinished() { mc.committed(mc.value) }
    }
    TierBadge {
        visible: mc.showTier && mc.value !== "" && tier !== ""
        tier: mc.tierOf(mc.value)
        showUnrated: false
    }
}
