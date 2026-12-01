pragma Singleton
import QtQuick
import Orchestrator

// Design tokens: palette, type scale, spacing (8px grid), radii, motion.
QtObject {
    id: t

    // ---- surfaces -----------------------------------------------------------
    property color bg: "#0d0e11"            // main content
    property color bgSidebar: "#111216"     // sidebar / inspector
    property color bgInset: "#090a0c"       // code, terminal
    property color surface: "#15161b"       // cards
    property color surfaceHover: "#1a1b21"
    property color surfaceRaised: "#1b1c22" // inputs, popups
    property color surfaceActive: "#24262e"
    property color overlay: "#b3000000"

    property color border: "#22242b"
    property color borderSoft: "#1b1d23"
    property color borderStrong: "#30323b"
    property color hover: "#0fffffff"       // 6% white
    property color pressed: "#17ffffff"
    property color selected: "#14ffffff"

    // ---- text ---------------------------------------------------------------
    property color text: "#f3f4f8"
    property color textSecondary: "#cfd1da"
    property color textMuted: "#a9acb8"
    property color textFaint: "#858894"
    property color textDisabled: "#62656f"

    // ---- accents ------------------------------------------------------------
    property color accent: "#7c7ff7"        // app accent (indigo)
    property color accentHover: "#8e91fa"
    property color accentPressed: "#6b6ee6"
    property color accentText: "#ffffff"      // text / glyphs on an accent fill
    property color cc: "#ee8b62"            // Claude Code — warm coral
    property color cmd: "#3ccfbf"           // Command Code — teal
    property color cursor: "#d9dce4"        // Cursor Agent — silver
    property color codex: "#3dd68c"         // Codex — green
    property color opencode: "#b79cff"      // OpenCode — violet
    property color ollama: "#e8c766"        // Ollama — wheat
    property color orch: "#a48bfa"          // orchestrator — violet
    property color orchA: "#8b7cf6"
    property color orchB: "#d46cf0"

    property color success: "#3fcf8e"
    property color warning: "#f2b544"
    property color danger: "#f16b6b"
    property color info: "#5aa9ff"
    property color busy: "#5aa9ff"

    // ---- syntax -------------------------------------------------------------
    property color codeText: "#e3e5ec"
    property color codeInline: "#f0b496"
    property color codeInlineBg: "#1f2129"

    // ---- type ---------------------------------------------------------------
    property string fontSans: "Adwaita Sans"
    property string fontMono: "Source Code Pro"
    readonly property int fsXs: 11
    readonly property int fsSm: 12
    readonly property int fsMd: 13
    readonly property int fsBody: 13
    readonly property int fsLg: 15
    readonly property int fsXl: 18
    readonly property int fsXxl: 22

    // ---- desktop-style chrome (Mocha) -------------------------------------------
    // framed: the window gets a toolbar, a status strip and a translucent body (the compositor does any blur).
    // flat: hairline borders instead of filled cards, uppercase section labels, mono metadata.
    property bool framed: false
    property bool flat: false
    property color paneBg: bg               // page fill (translucent when framed)
    property color sideBg: bgSidebar        // sidebar fill
    property color panelBg: bgSidebar       // inspector fill
    property color popup: surfaceRaised     // menus, dropdowns, dialogs (always opaque)
    property color field: surfaceRaised     // text inputs
    property color fieldFocus: "#17181d"    // ... while focused or open
    property color controlBg: surfaceRaised // buttons
    property color controlHover: "#22242b"
    property color track: surfaceActive     // slider / toggle tracks, scrollbar thumbs
    property color win: bg                  // window body
    property color edge: borderStrong       // window outline
    property color selBorder: accent        // border of a selected card
    // Appearance settings (Settings → Appearance); the window ones only matter while `framed`.
    property real panelOpacity: 0.70        // window translucency
    property string bootFont: ""             // typeface the app started with (the font is fixed once the UI is built)
    readonly property bool fontPending: bootFont !== "" && fontSans !== bootFont
    property bool glass: true               // false: opaque window
    property string accentOverride: ""      // "" = the theme's own accent
    readonly property real winAlpha: glass ? panelOpacity : 1

    // ---- shape / density ----------------------------------------------------
    property string corners: "soft"  // square | soft | round
    readonly property real cornerScale: corners === "square" ? 0 : corners === "round" ? 1.5 : 1
    property bool compact: false     // tighter controls and list rows
    function rad(n) { return Math.round(n * cornerScale) }
    function dense(n) { return compact ? Math.round(n * 0.85) : n }

    // ---- spacing / radii ----------------------------------------------------
    readonly property int s1: 4
    readonly property int s2: 8
    readonly property int s3: 12
    readonly property int s4: 16
    readonly property int s5: 20
    readonly property int s6: 24
    readonly property int s8: 32
    readonly property bool sharp: corners === "square"
    readonly property int r1: rad(4)
    readonly property int r2: rad(6)
    readonly property int r3: rad(8)
    readonly property int r4: rad(10)
    readonly property int r5: rad(12)
    readonly property int r6: rad(16)

    readonly property int sidebarWidth: 268
    readonly property int inspectorWidth: 340
    readonly property int contentMax: 820
    readonly property int controlHeight: compact ? 28 : 32
    readonly property int smallControlHeight: compact ? 22 : flat ? 28 : 26

    // ---- motion -------------------------------------------------------------
    readonly property int durFast: 110
    readonly property int dur: 150
    readonly property int durSlow: 220

    // ---- themes ---------------------------------------------------------------
    // The properties above hold the active palette (dark by default); apply() swaps it.
    property string name: "dark"
    readonly property var themeList: [
        { id: "dark", label: "Dark" },
        { id: "daylight", label: "Daylight" },
        { id: "mocha", label: "Mocha" }
    ]
    // Syntax / link colours for the C++ markdown + highlighter (Ui singleton).
    property var syntax: _dark.syntax

    readonly property var _dark: ({
        bg: "#0d0e11", bgSidebar: "#111216", bgInset: "#090a0c", surface: "#15161b", surfaceHover: "#1a1b21",
        surfaceRaised: "#1b1c22", surfaceActive: "#24262e", overlay: "#b3000000",
        border: "#22242b", borderSoft: "#1b1d23", borderStrong: "#30323b",
        hover: "#0fffffff", pressed: "#17ffffff", selected: "#14ffffff",
        text: "#f3f4f8", textSecondary: "#cfd1da", textMuted: "#a9acb8", textFaint: "#858894", textDisabled: "#62656f",
        accent: "#7c7ff7", accentHover: "#8e91fa", accentPressed: "#6b6ee6", accentText: "#ffffff",
        cc: "#ee8b62", cmd: "#3ccfbf", cursor: "#d9dce4", codex: "#3dd68c", ollama: "#e8c766",
        orch: "#a48bfa", orchA: "#8b7cf6", orchB: "#d46cf0",
        success: "#3fcf8e", warning: "#f2b544", danger: "#f16b6b", info: "#5aa9ff", busy: "#5aa9ff",
        codeText: "#e3e5ec", codeInline: "#f0b496", codeInlineBg: "#1f2129",
        fontSans: "Adwaita Sans", fontMono: "Source Code Pro", framed: false, flat: false,
        paneBg: "#0d0e11", sideBg: "#111216", panelBg: "#111216", field: "#1b1c22", track: "#24262e",
        win: "#0d0e11", edge: "#30323b", selBorder: "#7c7ff7", popup: "#15161b", fieldFocus: "#17181d", controlBg: "#1b1c22", controlHover: "#22242b",
        syntax: { link: "#9aa6ff", kw: "#c4a7ff", str: "#a6dba0", num: "#f5b77a", com: "#6b7080", fn: "#7cc4ff",
                  type: "#f0d47a", prop: "#8fd0ff", "var": "#f29b9b", add: "#7ee2a8", del: "#ff8f8f" }
    })
    // Light, cool-blue theme: white panes, a pale blue sidebar, cobalt accent, deep status hues.
    readonly property var _daylight: ({
        bg: "#f8fafb", bgSidebar: "#e5efff", bgInset: "#eef2f7", surface: "#ffffff", surfaceHover: "#f1f5fb",
        surfaceRaised: "#ffffff", surfaceActive: "#e1e9f7", overlay: "#66101828",
        border: "#d4deed", borderSoft: "#e3eaf4", borderStrong: "#b9c6dc",
        hover: "#0a14171c", pressed: "#1414171c", selected: "#0f14171c",
        text: "#14171c", textSecondary: "#3a3f47", textMuted: "#5b6370", textFaint: "#8a93a0", textDisabled: "#b3bac4",
        accent: "#2b5fd9", accentHover: "#3a6de6", accentPressed: "#214fb8", accentText: "#ffffff",
        cc: "#d4682e", cmd: "#0f8f84", cursor: "#3e4650", codex: "#17795a", ollama: "#9a6b00",
        orch: "#6d4fd6", orchA: "#5b4bd1", orchB: "#b03fcf",
        success: "#17795a", warning: "#b7791f", danger: "#c2410c", info: "#2b5fd9", busy: "#2b5fd9",
        codeText: "#1f2430", codeInline: "#b3470f", codeInlineBg: "#e8eef7",
        fontSans: "Adwaita Sans", fontMono: "Source Code Pro", framed: false, flat: false,
        paneBg: "#f8fafb", sideBg: "#e5efff", panelBg: "#e5efff", field: "#ffffff", track: "#e1e9f7",
        win: "#f8fafb", edge: "#b9c6dc", selBorder: "#2b5fd9", popup: "#ffffff", fieldFocus: "#ffffff", controlBg: "#ffffff", controlHover: "#f1f5fb",
        syntax: { link: "#2b5fd9", kw: "#7a3fd0", str: "#17795a", num: "#b7581f", com: "#8a93a0", fn: "#2b5fd9",
                  type: "#9a6b00", prop: "#0b6fa8", "var": "#c2410c", add: "#17795a", del: "#c2410c" }
    })

    // Catppuccin Mocha, after the "Settings — Appearance" design: translucent panes, hairline borders, sharp corners, IBM Plex Sans + JetBrains Mono, dark text on the pale accent.
    readonly property var _mocha: ({
        bg: "#1e1e2e", bgSidebar: "#181825", bgInset: "#8c11111b", surface: "#0acdd6f4", surfaceHover: "#0fcdd6f4",
        surfaceRaised: "#2a2b3c", surfaceActive: "#24cdd6f4", overlay: "#b311111b",
        border: "#17cdd6f4", borderSoft: "#0fcdd6f4", borderStrong: "#29cdd6f4",
        hover: "#0fcdd6f4", pressed: "#17cdd6f4", selected: "#2e89b4fa",
        text: "#e6ebfa", textSecondary: "#d4daf0", textMuted: "#bcc3de", textFaint: "#9399b2", textDisabled: "#6f7389",
        accent: "#89b4fa", accentHover: "#7ea5e6", accentPressed: "#6f95d6", accentText: "#11111b",
        cc: "#fab387", cmd: "#94e2d5", cursor: "#cdd6f4", codex: "#a6e3a1", ollama: "#f9e2af",
        orch: "#cba6f7", orchA: "#b4befe", orchB: "#f5c2e7",
        success: "#a6e3a1", warning: "#fab387", danger: "#f38ba8", info: "#74c7ec", busy: "#89b4fa",
        codeText: "#e6ebfa", codeInline: "#fab387", codeInlineBg: "#1fcdd6f4",
        fontSans: "IBM Plex Sans", fontMono: "JetBrains Mono", framed: true, flat: true,
        paneBg: "#00000000", sideBg: "#5711111b", panelBg: "#3d11111b", field: "#7311111b", track: "#1fcdd6f4",
        win: "#1e1e2e", edge: "#29cdd6f4",
        selBorder: "#6689b4fa", popup: "#262738", fieldFocus: "#8c11111b", controlBg: "#00000000", controlHover: "#0fcdd6f4",
        syntax: { link: "#89b4fa", kw: "#cba6f7", str: "#a6e3a1", num: "#fab387", com: "#9399b2", fn: "#89b4fa",
                  type: "#f9e2af", prop: "#89dceb", "var": "#f38ba8", add: "#a6e3a1", del: "#f38ba8" }
    })

    function apply(id) {
        const p = id === "daylight" ? _daylight : id === "mocha" ? _mocha : _dark
        name = id === "daylight" ? "daylight" : id === "mocha" ? "mocha" : "dark"
        for (const k in p) if (k !== "syntax") t[k] = p[k]
        syntax = p.syntax
        if (accentOverride !== "") setAccent(accentOverride)
        syncUi()
        Ui.setAppFont(fontSans)
    }
    // A custom accent: derives its hover / pressed shades, the text colour on it and the selection tints.
    function setAccent(hex) {
        if (!hex) { accentOverride = ""; apply(name); return }
        accentOverride = hex
        const c = Qt.color(hex)
        const dark = name !== "daylight"
        const lum = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b
        accent = c
        accentHover = dark ? mix(c, "#11111b", 0.1) : mix(c, "#ffffff", 0.14)
        accentPressed = dark ? mix(c, "#11111b", 0.2) : mix(c, "#000000", 0.14)
        accentText = lum > 0.5 ? "#11111b" : "#ffffff"
        selBorder = alpha(c, 0.4)
        if (flat) selected = alpha(c, 0.18)
        info = name === "mocha" ? info : c
        busy = c
    }
    function syncUi() {
        const c = { text: t.text, muted: t.textMuted, faint: t.textFaint,
                    codeFg: t.codeInline, codeBg: t.codeInlineBg, codeText: t.codeText,
                    border: t.border, sans: t.fontSans, mono: t.fontMono, basePx: 13 }
        for (const k in syntax) c[k] = syntax[k]
        Ui.colors = c
    }
    Component.onCompleted: syncUi()

    // ---- helpers ------------------------------------------------------------
    function alpha(c, a) { return Qt.rgba(c.r, c.g, c.b, a) }
    function mix(a, b, f) { return Qt.rgba(a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f, a.b + (b.b - a.b) * f, 1) }

    function engineColor(engine) { return engine === "cmd" ? cmd : engine === "cursor" ? cursor : engine === "codex" ? codex : engine === "opencode" ? opencode : engine === "ollama" ? ollama : cc }
    function engineShort(engine) { return engine === "cmd" ? "CMD" : engine === "cursor" ? "CUR" : engine === "codex" ? "CDX" : engine === "opencode" ? "OC" : engine === "ollama" ? "OLL" : "CC" }
    function engineName(engine) { return engine === "cmd" ? "Command Code" : engine === "cursor" ? "Cursor Agent" : engine === "codex" ? "Codex" : engine === "opencode" ? "OpenCode" : engine === "ollama" ? "Ollama" : "Claude Code" }
    // Roles: orchestrator | worker | standalone | helper | goal | workflow-builder |
    //        expert-builder | backlog-planner
    function roleColor(role) {
        switch (role) {
        case "orchestrator": return orch
        case "helper": return accent
        case "goal": return "#f2b544"
        case "workflow-builder": return "#e879c6"
        case "expert-builder": return "#3ccfbf"
        case "backlog-planner": return "#5aa9ff"
        default: return textMuted
        }
    }
    function roleLabel(role) {
        switch (role) {
        case "orchestrator": return "Orchestrator"
        case "worker": return "Worker"
        case "helper": return "Help"
        case "goal": return "Goal"
        case "goal-worker": return "Goal worker"
        case "workflow-builder": return "Workflow builder"
        case "expert-builder": return "Expert builder"
        case "backlog-planner": return "Backlog planner"
        default: return "Standalone"
        }
    }
    function roleIcon(role) {
        switch (role) {
        case "orchestrator": return "network"
        case "worker": return "bot"
        case "helper": return "sparkles"
        case "goal": return "target"
        case "workflow-builder": return "workflow"
        case "expert-builder": return "graduation-cap"
        case "backlog-planner": return "list-checks"
        default: return "bot"
        }
    }
    // Roles that get a badge in headers (standalone/worker are implied by context)
    function roleHasBadge(role) { return role !== "standalone" && role !== "" && role !== undefined }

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

    function toolColor(kind) {
        switch (kind) {
        case "bash": return "#9aa3b5"
        case "edit": return "#f2b544"
        case "write": return "#3fcf8e"
        case "read": return "#5aa9ff"
        case "search": return "#5aa9ff"
        case "web": return "#3ccfbf"
        case "task": return "#a48bfa"
        case "orchestrate": return "#a48bfa"
        case "todo": return "#9aa3b5"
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
        case "minimal": return "Minimal"
        default: return e ? e : "Default"
        }
    }
    function effortShort(e) {
        switch (e) {
        case "medium": return "Med"
        case "xhigh": return "X-high"
        default: return effortLabel(e)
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
        case "bypassPermissions": case "yolo": return m === "yolo" ? "YOLO" : "Bypass"
        case "bypass": return "Bypass"
        case "allowlist": return "Allowlist"
        case "auto-review": return "Auto-review"
        case "force": return "Force"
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
        case "bypassPermissions": case "yolo": case "force": case "bypass": return "Never ask — run everything"
        case "allowlist": return "Edit files freely; only allow-listed commands run, others are rejected"
        case "auto-review": return "Cursor's classifier runs safe actions, rejects risky ones"
        default: return ""
        }
    }
    function permissionModeColor(m) {
        switch (m) {
        case "acceptEdits": case "accept-edits": case "on-failure": return info
        case "allowlist": return info
        case "auto": case "auto-review": case "on-request": return cc
        case "allow": return success
        case "plan": return orch
        case "bypassPermissions": case "yolo": case "force": case "bypass": return danger
        default: return textMuted
        }
    }
}
