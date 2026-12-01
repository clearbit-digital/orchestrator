pragma Singleton
import QtQuick

// Design tokens for touch: the desktop app's palette, larger type and 48 dp touch targets.
QtObject {
    id: t

    // ---- surfaces (same palette as the desktop app) ---------------------------
    readonly property color bg: "#0d0e11"
    readonly property color bgBar: "#111216"          // top / bottom bars, rail
    readonly property color bgInset: "#090a0c"        // code, tool output
    readonly property color surface: "#15161b"        // cards
    readonly property color surfaceRaised: "#1b1c22"  // inputs, sheets
    readonly property color surfaceActive: "#24262e"
    readonly property color scrim: "#99000000"

    readonly property color border: "#22242b"
    readonly property color borderSoft: "#1b1d23"
    readonly property color borderStrong: "#30323b"
    readonly property color pressed: "#1fffffff"
    readonly property color selected: "#14ffffff"

    readonly property color text: "#f3f4f8"
    readonly property color textSecondary: "#cfd1da"
    readonly property color textMuted: "#a9acb8"
    readonly property color textFaint: "#858894"
    readonly property color textDisabled: "#62656f"

    readonly property color accent: "#7c7ff7"
    readonly property color accentPressed: "#6b6ee6"
    readonly property color accentText: "#ffffff"
    readonly property color cc: "#ee8b62"
    readonly property color cmd: "#3ccfbf"
    readonly property color cursor: "#d9dce4"      // Cursor Agent — silver
    readonly property color codex: "#3dd68c"       // Codex — green
    readonly property color opencode: "#b79cff"    // OpenCode — violet
    readonly property color ollama: "#e8c766"      // Ollama — wheat
    readonly property color orch: "#a48bfa"

    readonly property color success: "#3fcf8e"
    readonly property color warning: "#f2b544"
    readonly property color danger: "#f16b6b"
    readonly property color info: "#5aa9ff"
    readonly property color busy: "#5aa9ff"

    readonly property color codeText: "#e3e5ec"
    readonly property color codeInline: "#f0b496"

    // ---- type (dp) -------------------------------------------------------------
    readonly property string fontSans: "Roboto"
    readonly property string fontMono: Qt.platform.os === "android" ? "monospace" : "DejaVu Sans Mono"
    readonly property int fsCaption: 12
    readonly property int fsSmall: 13
    readonly property int fsLabel: 14
    readonly property int fsBody: 15
    readonly property int fsLarge: 17
    readonly property int fsTitle: 20
    readonly property int fsHeadline: 28

    // ---- spacing / sizes ---------------------------------------------------------
    readonly property int s1: 4
    readonly property int s2: 8
    readonly property int s3: 12
    readonly property int s4: 16
    readonly property int s5: 20
    readonly property int s6: 24
    readonly property int r2: 8
    readonly property int r3: 12
    readonly property int r4: 16
    readonly property int r5: 20
    readonly property int rSheet: 28

    readonly property int touch: 48           // minimum touch target
    readonly property int barHeight: 64       // top app bar
    readonly property int navHeight: 72       // bottom navigation
    readonly property int railWidth: 88       // navigation rail (wide layouts)
    readonly property int listPaneWidth: 380  // list pane in list–detail layouts
    readonly property int contentMax: 760     // readable line length on tablets

    // ---- motion ----------------------------------------------------------------
    readonly property int durFast: 120
    readonly property int dur: 200
    readonly property int durSlow: 280

    // ---- scrolling -------------------------------------------------------------
    // Same feel as the MediaCenter app: a quick flick glides, and content follows the finger 1:1.
    readonly property real flickDeceleration: 1200
    readonly property real maximumFlickVelocity: 15000
    readonly property int flickBounds: Flickable.StopAtBounds

    // ---- helpers -----------------------------------------------------------------
    function alpha(c, a) { return Qt.rgba(c.r, c.g, c.b, a) }
    function mix(a, b, f) { return Qt.rgba(a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f, a.b + (b.b - a.b) * f, 1) }

    function engineColor(engine) { return engine === "cmd" ? cmd : engine === "cursor" ? cursor : engine === "codex" ? codex : engine === "opencode" ? opencode : engine === "ollama" ? ollama : cc }
    function engineShort(engine) { return engine === "cmd" ? "CMD" : engine === "cursor" ? "CUR" : engine === "codex" ? "CDX" : engine === "opencode" ? "OC" : engine === "ollama" ? "OLL" : "CC" }
    function engineName(engine) { return engine === "cmd" ? "Command Code" : engine === "cursor" ? "Cursor Agent" : engine === "codex" ? "Codex" : engine === "opencode" ? "OpenCode" : engine === "ollama" ? "Ollama" : "Claude Code" }
    function agentColor(a) { return a.role === "orchestrator" ? orch : a.role === "helper" ? accent : engineColor(a.engine) }

    function statusColor(s) {
        switch (s) {
        case "busy": case "starting": return busy
        case "waiting": return warning
        case "error": return danger
        case "idle": return success
        case "queued": return accent
        default: return textFaint
        }
    }
    function statusLabel(s) {
        switch (s) {
        case "busy": return "Working"
        case "starting": return "Starting"
        case "waiting": return "Needs you"
        case "error": return "Error"
        case "idle": return "Idle"
        case "stopped": return "Stopped"
        case "queued": return "Queued"
        default: return s || "—"
        }
    }
    function roleLabel(role) {
        switch (role) {
        case "orchestrator": return "Orchestrator"
        case "worker": return "Worker"
        case "helper": return "Help"
        case "goal": return "Goal"
        case "goal-worker": return "Goal worker"
        default: return "Standalone"
        }
    }

    function toolColor(kind) {
        switch (kind) {
        case "edit": return "#f2b544"
        case "write": return "#3fcf8e"
        case "read": case "search": return "#5aa9ff"
        case "web": return "#3ccfbf"
        case "task": case "orchestrate": return "#a48bfa"
        case "mcp": return "#e879c6"
        default: return "#9aa3b5"
        }
    }

    function msgKindColor(k) {
        switch (k) {
        case "question": return warning
        case "reply": return success
        case "task": return orch
        case "event": return textMuted
        case "limit": return warning
        default: return info
        }
    }
    function msgKindLabel(k) {
        switch (k) {
        case "question": return "Question"
        case "reply": return "Reply"
        case "task": return "Task"
        case "event": return "Event"
        case "limit": return "Usage limit"
        default: return "Message"
        }
    }

    function effortLabel(e) {
        switch (e) {
        case "low": return "Low"
        case "medium": return "Medium"
        case "high": return "High"
        case "xhigh": return "Extra high"
        case "max": return "Max"
        default: return e ? e : "Default"
        }
    }
    function permissionModeLabel(m) {
        switch (m) {
        case "default": case "ask": case "untrusted": return "Ask"
        case "acceptEdits": case "accept-edits": case "on-failure": return "Accept edits"
        case "auto": return "Auto"
        case "allow": return "Allow"
        case "on-request": return "On request"
        case "plan": return "Plan"
        case "bypassPermissions": case "bypass": return "Bypass"
        case "yolo": return "YOLO"
        default: return m || "Default"
        }
    }
    function permissionModeHint(m) {
        switch (m) {
        case "default": case "ask": case "untrusted": return "Ask before edits and commands"
        case "acceptEdits": case "accept-edits": case "on-failure": return "Edit files freely, ask before commands"
        case "auto": return "Claude's classifier approves safe actions, blocks risky ones"
        case "allow": return "Auto-approve OpenCode's tool calls"
        case "on-request": return "Ask only when Codex is unsure"
        case "plan": return "Read-only planning, no changes"
        case "bypassPermissions": case "yolo": case "bypass": return "Never ask — run everything"
        default: return ""
        }
    }
    function permissionModeColor(m) {
        switch (m) {
        case "acceptEdits": case "accept-edits": case "on-failure": return info
        case "auto": case "on-request": return cc
        case "allow": return success
        case "plan": return orch
        case "bypassPermissions": case "yolo": case "bypass": return danger
        default: return textMuted
        }
    }
    function tierColor(tier) {
        switch (tier) {
        case "god": return "#e879c6"
        case "great": return success
        case "medium": return info
        case "ok": return textMuted
        default: return textFaint
        }
    }
}
