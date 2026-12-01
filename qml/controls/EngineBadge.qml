import QtQuick
import Orchestrator

Badge {
    property string engine: "claude"
    text: Theme.engineShort(engine)
    tint: Theme.engineColor(engine)
}
