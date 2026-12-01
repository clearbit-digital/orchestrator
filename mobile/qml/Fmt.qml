pragma Singleton
import QtQuick
import OrchestratorMobile

QtObject {
    function plural(n, one, many) { return n + " " + (n === 1 ? one : (many || one + "s")) }
    function money(v) { return "$" + (v || 0).toFixed(2) }
    function tokens(n) {
        if (n >= 1000000) return (n / 1000000).toFixed(1).replace(/\.0$/, "") + "M"
        if (n >= 1000) return Math.round(n / 1000) + "k"
        return String(n || 0)
    }
    function pct(f) { return Math.round((f || 0) * 100) + "%" }
    function clock(d) { return d ? Qt.formatTime(d, "hh:mm") : "" }
    // "now", "4m", "2h", "Mon", "3 Oct"
    function ago(d) {
        if (!d) return ""
        const s = (Date.now() - d.getTime()) / 1000
        if (s < 60) return "now"
        if (s < 3600) return Math.floor(s / 60) + "m"
        if (s < 86400) return Math.floor(s / 3600) + "h"
        if (s < 6 * 86400) return Qt.formatDate(d, "ddd")
        return Qt.formatDate(d, "d MMM")
    }
    function oneLine(s) { return (s || "").replace(/\s+/g, " ").trim() }
    function shortModel(m) { return (m || "").replace(/^.*\//, "") }

    // Small markdown → Qt rich text: paragraphs, **bold**, *italic*, `code`, lists, headings, fences.
    function markdown(src) {
        const esc = s => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
        const inline = s => esc(s)
            .replace(/`([^`]+)`/g, "<span style=\"font-family:'" + Theme.fontMono + "'; color:" + Theme.codeInline + ";\">$1</span>")
            .replace(/\*\*([^*]+)\*\*/g, "<b>$1</b>")
            .replace(/(^|[\s(])\*([^*\s][^*]*)\*/g, "$1<i>$2</i>")
        const out = []
        let list = "", code = null
        const closeList = () => { if (list) { out.push("</" + list + ">"); list = "" } }
        for (const line of (src || "").split("\n")) {
            if (line.startsWith("```")) {
                if (code === null) { closeList(); code = [] }
                else {
                    out.push("<pre style=\"font-family:'" + Theme.fontMono + "'; color:" + Theme.codeText + "; margin:4px 0 10px 0;\">"
                             + esc(code.join("\n")) + "</pre>")
                    code = null
                }
                continue
            }
            if (code !== null) { code.push(line); continue }
            let m = /^\s*(\d+)[.)]\s+(.*)$/.exec(line)
            const bullet = m ? null : /^\s*[-*•]\s+(.*)$/.exec(line)
            if (m || bullet) {
                const tag = m ? "ol" : "ul"
                if (list !== tag) { closeList(); out.push("<" + tag + " style=\"-qt-list-indent:1; margin:0 0 8px 0;\">"); list = tag }
                out.push("<li style=\"margin:0 0 3px 0;\">" + inline(m ? m[2] : bullet[1]) + "</li>")
                continue
            }
            closeList()
            if (line.trim() === "") continue
            m = /^(#{1,4})\s+(.*)$/.exec(line)
            out.push(m ? "<p style=\"margin:2px 0 6px 0;\"><b>" + inline(m[2]) + "</b></p>"
                       : "<p style=\"margin:0 0 8px 0;\">" + inline(line) + "</p>")
        }
        closeList()
        if (code !== null) out.push("<pre style=\"font-family:'" + Theme.fontMono + "';\">" + esc(code.join("\n")) + "</pre>")
        return out.join("")
    }
}
