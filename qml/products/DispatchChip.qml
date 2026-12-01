pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import Orchestrator

// Agent-header chip for agents working inside a product subproject: shows "Product · subproject"
// with its platform icon; click → "Dispatch change to siblings…". Hidden when the agent's cwd is
// not part of a product.
//   DispatchChip { agent: h.agent }
ChipButton {
    id: chip
    property var agent: null
    property int rev: 0
    readonly property var pf: (rev, agent ? App.workspace.productFor(agent.cwd) : ({}))
    readonly property bool inProduct: pf.product !== undefined
    readonly property var sub: pf.subproject || ({})
    readonly property int siblingCount: inProduct ? (pf.product.subprojects || []).length - 1 : 0

    visible: inProduct
    iconName: pt.iconOf(sub.platform || "other")
    tint: pt.tintOf(sub.platform || "other")
    text: inProduct ? pf.product.name + " · " + (sub.name || "") : ""
    showChevron: false
    tip: siblingCount > 0 ? "Dispatch change to " + Fmt.plural(siblingCount, "sibling") + "…" : "No sibling subprojects"
    enabled: siblingCount > 0
    onClicked: dispatch.openFor(chip.agent)

    function openDispatch() { dispatch.openFor(agent) }

    Connections {
        target: App.workspace
        function onProductsChanged() { chip.rev++ }
    }
    PlatformTile { id: pt; visible: false }
    DispatchDialog { id: dispatch }
}
