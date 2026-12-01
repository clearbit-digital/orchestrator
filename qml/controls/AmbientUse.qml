import QtQuick
import Orchestrator

// Keeps the Ambient clock running while `active` (put `active: visible && <animating>` on it).
QtObject {
    property bool active: false
    property bool _counted: false
    function _sync() {
        if (active === _counted) return
        _counted = active
        Ambient.users += active ? 1 : -1
    }
    onActiveChanged: _sync()
    Component.onCompleted: _sync()
    Component.onDestruction: if (_counted) { _counted = false; Ambient.users-- }
}
