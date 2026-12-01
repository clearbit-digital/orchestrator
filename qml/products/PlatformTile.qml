pragma ComponentBehavior: Bound
import QtQuick
import Orchestrator

// Platform icon tile for a subproject: web · backend · ios · android · desktop · library · other.
// Also the place for platform helpers (labelOf / iconOf / tintOf / guess).
//   PlatformTile { platform: "ios"; size: 26 }
Rectangle {
    id: t
    property string platform: "other"
    property int size: 26
    readonly property var platforms: ["web", "backend", "ios", "android", "desktop", "library", "other"]
    readonly property color tint: tintOf(platform)

    function labelOf(p) {
        switch (p) {
        case "web": return "Web"
        case "backend": return "Backend"
        case "ios": return "iOS"
        case "android": return "Android"
        case "desktop": return "Desktop"
        case "library": return "Library"
        default: return "Other"
        }
    }
    function iconOf(p) {
        switch (p) {
        case "web": return "globe"
        case "backend": return "server"
        case "ios": return "smartphone"
        case "android": return "android"
        case "desktop": return "monitor"
        case "library": return "package"
        default: return "folder"
        }
    }
    function tintOf(p) {
        switch (p) {
        case "web": return Theme.info
        case "backend": return "#f2b544"
        case "ios": return "#c9cdd8"
        case "android": return Theme.success
        case "desktop": return Theme.cmd
        case "library": return Theme.cc
        default: return Theme.textMuted
        }
    }
    // Best guess from a folder name / path ("acme-ios" → ios).
    function guess(path) {
        const n = (path || "").toLowerCase().split("/").filter(x => x).pop() || ""
        if (/(^|[-_.])(ios|iphone|swift)([-_.]|$)/.test(n)) return "ios"
        if (/(^|[-_.])(android|kotlin)([-_.]|$)/.test(n)) return "android"
        if (/(api|server|backend|service)/.test(n)) return "backend"
        if (/(web|site|frontend|www|app-web|dashboard)/.test(n)) return "web"
        if (/(desktop|electron|tauri|qt)/.test(n)) return "desktop"
        if (/(lib|sdk|core|shared|common|kit)/.test(n)) return "library"
        return "other"
    }

    implicitWidth: size
    implicitHeight: size
    radius: Theme.rad(Math.round(size * 0.28))
    color: Theme.alpha(tint, 0.13)
    border.color: Theme.alpha(tint, 0.3)
    Icon {
        anchors.centerIn: parent
        name: t.iconOf(t.platform)
        size: Math.round(t.size * 0.56)
        color: t.tint
    }
}
