pragma Singleton
import QtQuick

QtObject {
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
    function agentGlyph(a) {
        if (!a) return "bot"
        if (a.role === "orchestrator") return "glyph-orch"
        if (a.role === "helper") return "sparkles"
        if (a.role === "goal") return "target"
        return engine(a.engine)
    }
    function engine(e) { return e === "cmd" ? "glyph-cmd" : e === "cursor" ? "glyph-cursor" : e === "codex" ? "glyph-codex" : e === "opencode" ? "glyph-opencode" : e === "ollama" ? "glyph-ollama" : "glyph-cc" }
}
