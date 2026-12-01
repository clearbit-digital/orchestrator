pragma Singleton
import QtQuick

// Navigation state shared by every screen. Main.qml performs the actual pushes / sheets.
QtObject {
    property string tab: "inbox"          // inbox | agents | comms | more
    property bool wide: false             // ≥ 600 dp: navigation rail instead of bottom navigation
    property bool split: false            // ≥ 900 dp: agent list and chat side by side
    property string selectedAgent: ""     // agent shown in the detail pane (split layouts)

    // Insets of system bars / display cutouts, and of the on-screen keyboard when the
    // window isn't resized for it.
    property real safeTop: 0
    property real safeBottom: 0
    property real safeLeft: 0
    property real safeRight: 0
    property real keyboardInset: 0

    property string agentFilter: "all"    // Agents tab filter: all | waiting | busy | idle | stopped

    signal backRequested()
    signal agentRequested(string id)
    signal pageRequested(string name, var data)
    signal sheetRequested(string name, var data)
    signal snackRequested(string text, string actionText, var action)

    function back() { backRequested() }
    function openAgent(id) { agentRequested(id) }
    function openPage(name, data) { pageRequested(name, data || ({})) }
    function openSheet(name, data) { sheetRequested(name, data || ({})) }
    function snack(text, actionText, action) { snackRequested(text, actionText || "", action || null) }
}
