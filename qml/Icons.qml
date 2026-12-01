pragma Singleton
import QtQuick

QtObject {
    function url(name) { return name ? "qrc:/assets/icons/" + name + ".svg" : "" }

    function tool(kind) {
        switch (kind) {
        case "bash": return "terminal"
        case "edit": return "file-pen"
        case "write": return "file-plus"
        case "read": return "file-text"
        case "search": return "search"
        case "web": return "globe"
        case "task": return "bot"
        case "todo": return "list-checks"
        case "mcp": return "plug"
        case "orchestrate": return "network"
        default: return "wrench"
        }
    }

    function msgKind(k) {
        switch (k) {
        case "question": return "help-circle"
        case "reply": return "reply"
        case "task": return "clipboard-list"
        case "event": return "activity"
        case "limit": return "gauge"
        default: return "message-square"
        }
    }

    function engineGlyph(engine, role) {
        if (role === "orchestrator") return "glyph-orch"
        if (role === "helper") return "sparkles"
        return engine === "cmd" ? "glyph-cmd" : engine === "cursor" ? "glyph-cursor" : engine === "codex" ? "glyph-codex" : engine === "opencode" ? "glyph-opencode" : engine === "ollama" ? "glyph-ollama" : "glyph-cc"
    }

    function level(l) {
        switch (l) {
        case "success": return "check-circle"
        case "warning": return "alert-triangle"
        case "error": return "x-circle"
        case "attention": return "shield-alert"
        default: return "info"
        }
    }
}
