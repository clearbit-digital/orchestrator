pragma Singleton
import QtQuick

// Formatting helpers. `now` ticks so relative times stay fresh.
QtObject {
    id: f
    property date now: new Date()
    property Timer _tick: Timer {
        interval: 15000; running: true; repeat: true
        onTriggered: f.now = new Date()
    }

    function cost(v) {
        if (v === undefined || v === null || isNaN(v)) return "$0.00"
        if (v > 0 && v < 0.01) return "<$0.01"
        if (v >= 100) return "$" + Math.round(v)
        return "$" + v.toFixed(2)
    }

    function tokens(n) {
        if (!n) return "0"
        if (n >= 1e6) return (n / 1e6).toFixed(n >= 1e7 ? 0 : 1).replace(/\.0$/, "") + "M"
        if (n >= 1e3) return (n / 1e3).toFixed(n >= 1e5 ? 0 : 1).replace(/\.0$/, "") + "k"
        return String(n)
    }

    function duration(ms) {
        if (!ms && ms !== 0) return ""
        if (ms < 1000) return ms + "ms"
        const s = ms / 1000
        if (s < 60) return s.toFixed(s < 10 ? 1 : 0) + "s"
        const m = Math.floor(s / 60)
        const r = Math.round(s % 60)
        if (m < 60) return m + "m " + r + "s"
        return Math.floor(m / 60) + "h " + (m % 60) + "m"
    }

    function valid(d) { return !!d && !isNaN(new Date(d).getTime()) && new Date(d).getFullYear() > 1971 } // always a bool (bound to `visible`)

    function ago(d) {
        if (!valid(d)) return "—"
        const diff = Math.max(0, (f.now.getTime() - new Date(d).getTime()) / 1000)
        if (diff < 45) return "just now"
        if (diff < 3600) return Math.round(diff / 60) + "m ago"
        if (diff < 86400) return Math.round(diff / 3600) + "h ago"
        const days = Math.round(diff / 86400)
        return days === 1 ? "yesterday" : days + "d ago"
    }

    function time(d) {
        if (!valid(d)) return ""
        return Qt.formatTime(new Date(d), "HH:mm")
    }

    function dateTime(d) {
        if (!valid(d)) return "—"
        return Qt.formatDateTime(new Date(d), "MMM d, HH:mm")
    }

    function bytes(n) {
        if (!n) return "0 B"
        if (n < 1024) return n + " B"
        if (n < 1024 * 1024) return (n / 1024).toFixed(0) + " KB"
        return (n / 1024 / 1024).toFixed(1) + " MB"
    }

    // "spent $1.20 / 340k tokens" for UsageLedger sums (App.goalSpend, App.backlogSpend); "" when nothing was spent.
    function spent(s) {
        if (!s || !(s.entries > 0)) return ""
        const tok = tokens((s.inTokens || 0) + (s.outTokens || 0)) + " tokens"
        return s.costUsd > 0 ? "spent " + cost(s.costUsd) + " / " + tok : "spent " + tok + " (tokens only)"
    }

    function plural(n, word, pluralWord) {
        return n + " " + (n === 1 ? word : (pluralWord || word + "s"))
    }

    function shortModel(m) {
        if (!m) return "default"
        const i = m.lastIndexOf("/")
        return i >= 0 ? m.substring(i + 1) : m
    }

    function oneLine(s) {
        return (s || "").replace(/\s+/g, " ").trim()
    }
}
