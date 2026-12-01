import QtQuick
import Orchestrator

// Usage-forecast status: green "Use it", amber "Conserve", neutral otherwise.
Badge {
    property string status: "unknown"
    text: status === "use" ? "Use it" : status === "conserve" ? "Conserve" : status === "ok" ? "On track" : "Learning"
    iconName: status === "use" ? "zap" : status === "conserve" ? "alert-triangle" : status === "ok" ? "check" : "activity"
    tint: Store.usageColor(status)
    strong: status === "use" || status === "conserve"
}
