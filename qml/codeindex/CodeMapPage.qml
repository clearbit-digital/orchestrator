pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Code map: a project's code index as a graph. Files are dots (grouped and coloured by directory, sized by how
// many files use them; a hollow dot has no summary yet, an amber ring an outdated one), lines are references and
// imports between files. Pan by dragging, zoom with the wheel. The side panel shows the selected file — its
// summary, every definition with its one-line description, what it imports / uses / is used by — or, with
// nothing selected, the project: summaries, savings, directories and the most-referenced definitions.
//   CodeMapPage { project: Store.codeMapProject }
Rectangle {
    id: page
    color: Theme.paneBg

    property string project: Store.codeMapProject !== "" ? Store.codeMapProject : Store.currentProject
    property var g: ({})
    readonly property var nodes: g.nodes || []
    readonly property var edges: g.edges || []
    readonly property var groups: g.groups || []
    property int selected: -1
    property int hovered: -1
    property var details: ({})
    property var hits: []
    property var hitNodes: ({})          // node index → rank (search results)
    property var hot: []
    readonly property var info: {
        for (const p of App.codeIndex.projects) if (p.path === page.project) return p
        return ({})
    }
    // ticks while summaries run, for the elapsed time of each call
    property real tick: Date.now()
    Timer {
        interval: 1000
        repeat: true
        running: page.visible && (page.info.state === "running" || page.info.state === "waiting" || page.g.building === true)
        onTriggered: page.tick = Date.now()
    }
    // what the structure build is doing: "Reading files 340 of 1,200 · 12s"
    readonly property string buildLine: {
        if (g.building !== true) return ""
        let t = g.buildPhase || "Starting"
        if ((g.buildTotal || 0) > 0) t += " " + g.buildDone + " of " + g.buildTotal
        if (g.buildStarted) t += " · " + Fmt.duration(Math.max(0, tick - new Date(g.buildStarted).getTime()))
        return t
    }
    readonly property string stateLabel: {
        switch (info.state) {
        case "running": return "Running"
        case "waiting": return "Retrying at " + Qt.formatTime(new Date(info.retryAt), "HH:mm:ss")
        case "paused": return "Paused"
        case "done": return (info.doneThisRun || 0) > 0 ? "Done · " + info.doneThisRun + " this run" : "Done"
        default: return (g.summarized || 0) > 0 ? "Idle" : "Not started"
        }
    }
    readonly property var runningPaths: {
        const out = {}
        for (const f of (info.runningFiles || [])) out[f.path] = true
        return out
    }
    readonly property var projectChoices: {
        const out = []
        for (const p of App.codeIndex.projects) out.push(p.path)
        if (page.project !== "" && out.indexOf(page.project) < 0) out.unshift(page.project)
        return out
    }
    readonly property var tints: [Theme.info, Theme.success, Theme.cc, Theme.orch, Theme.warning, Theme.cmd,
                                  Qt.rgba(0.91, 0.475, 0.651, 1), Qt.rgba(0.639, 0.878, 0.361, 1), Qt.rgba(0.941, 0.541, 0.294, 1),
                                  Qt.rgba(0.478, 0.635, 0.969, 1), Qt.rgba(0.753, 0.792, 0.961, 1), Qt.rgba(0.831, 0.69, 0.416, 1)]
    function groupColor(gi) { return tints[gi % tints.length] }

    // neighbours of the selected file (node index → true)
    readonly property var neighbours: {
        const out = {}
        if (selected < 0) return out
        for (const e of edges) {
            if (e[0] === selected) out[e[1]] = true
            else if (e[1] === selected) out[e[0]] = true
        }
        return out
    }
    // the most used files get a label at any zoom
    readonly property var labelled: {
        const idx = []
        for (let i = 0; i < nodes.length; ++i) idx.push(i)
        idx.sort((a, b) => nodes[b].in - nodes[a].in)
        const out = {}
        for (let i = 0; i < Math.min(18, idx.length); ++i) if (nodes[idx[i]].in > 0) out[idx[i]] = true
        return out
    }

    function reload() {
        if (project === "") { g = ({}); return }
        const keep = selected >= 0 && selected < nodes.length ? nodes[selected].path : ""
        g = App.codeIndex.graph(project)
        if (g.notGit === true) {
            // not a git work tree (the home folder, "All projects"): show one that can be indexed instead
            for (const c of projectChoices) if (c !== project) { Store.codeMapProject = c; return }
        }
        hot = g.indexed ? App.codeIndex.hotspots(project, 15) : []
        selected = keep !== "" ? indexOfPath(keep) : -1
        if (Store.codeMapSelect !== "" && indexOfPath(Store.codeMapSelect) >= 0) {
            selected = indexOfPath(Store.codeMapSelect)
            Store.codeMapSelect = ""
            Qt.callLater(() => { if (page.selected >= 0) graph.centerOn(page.nodes[page.selected].x, page.nodes[page.selected].y) })
        }
        loadDetails()
        runSearch()
        edgeCanvas.requestPaint()
    }
    function indexOfPath(path) {
        for (let i = 0; i < nodes.length; ++i) if (nodes[i].path === path) return i
        return -1
    }
    function loadDetails() {
        details = selected >= 0 && selected < nodes.length ? App.codeIndex.fileDetails(project, nodes[selected].path) : ({})
    }
    function select(i, center) {
        selected = i
        loadDetails()
        edgeCanvas.requestPaint()
        if (center && i >= 0) graph.centerOn(nodes[i].x, nodes[i].y)
    }
    function selectPath(path) {
        const i = indexOfPath(path)
        if (i >= 0) select(i, true)
    }
    function runSearch() {
        const q = searchField.text.trim()
        if (q === "" || !g.indexed) { hits = []; hitNodes = ({}); edgeCanvas.requestPaint(); return }
        hits = App.codeIndex.search(project, q, 40)
        const m = {}
        for (let r = 0; r < hits.length; ++r) {
            const i = indexOfPath(hits[r].path)
            if (i >= 0 && m[i] === undefined) m[i] = r
        }
        hitNodes = m
        edgeCanvas.requestPaint()
    }

    onProjectChanged: { selected = -1; details = ({}); graph.fit(); reload() }
    onVisibleChanged: if (visible) reload()
    Component.onCompleted: reload()
    Timer { id: reloadTimer; interval: 400; onTriggered: page.reload() }
    Timer { id: searchTimer; interval: 220; onTriggered: page.runSearch() }
    Connections {
        target: App.codeIndex
        function onGraphChanged(p) { if (p === page.project && page.visible) reloadTimer.restart() }
        function onProjectsChanged() { if (page.visible && !page.g.indexed) reloadTimer.restart() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- header ------------------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 67
            Layout.leftMargin: 20
            Layout.rightMargin: 14
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                radius: Theme.rad(9)
                color: Theme.alpha(Theme.accent, 0.14)
                border.color: Theme.alpha(Theme.accent, 0.3)
                Icon { anchors.centerIn: parent; name: "code-graph"; size: 17; color: Theme.accent }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Code map"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: !page.g.indexed || page.g.layingOut ? (page.project === "" ? "Pick a project"
                                                                        : page.g.notGit ? Ui.fileName(page.project) + " isn't a git project — pick another"
                                                                        : page.g.buildError ? "Indexing " + Ui.fileName(page.project) + " failed"
                                                                        : page.g.layingOut ? "Laying out " + Ui.fileName(page.project) + "…"
                                                                        : "Indexing " + Ui.fileName(page.project) + (page.buildLine !== "" ? " · " + page.buildLine : "…"))
                          : Fmt.plural(page.g.files, "file") + (page.g.shown < page.g.files ? " (" + page.g.shown + " most connected shown)" : "")
                            + " · " + Fmt.plural(page.g.definitions, "definition")
                            + " · summaries for " + page.g.summarized + " of " + page.g.summarizable
                            + (page.g.stale > 0 ? " · " + page.g.stale + " outdated" : "")
                            + (page.info.state === "running" ? " · summarizing" + (page.info.secondsLeft !== undefined ? ", ~" + Fmt.duration(page.info.secondsLeft * 1000) + " left" : "…")
                               : page.info.state === "waiting" || page.info.state === "paused" ? " · summaries " + page.stateLabel.toLowerCase() : "")
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Field {
                id: searchField
                Layout.preferredWidth: 260
                iconName: "search"
                placeholderText: "Find code (like code_search)…"
                onTextChanged: searchTimer.restart()
                Keys.onReturnPressed: if (page.hits.length > 0) page.selectPath(page.hits[0].path)
                Keys.onEscapePressed: text = ""
            }
            Combo {
                Layout.preferredWidth: 190
                model: page.projectChoices
                labelFn: (p) => Ui.fileName(p) || p
                hintFn: (p) => App.shortenPath(p)
                iconName: "folder"
                currentIndex: Math.max(0, page.projectChoices.indexOf(page.project))
                onActivated: (i) => Store.codeMapProject = page.projectChoices[i]
            }
            IconBtn {
                boxSize: 32
                iconName: "refresh"
                tip: "Re-read the project (structure only — no model calls)"
                onClicked: App.codeIndex.rebuild(page.project)
            }
            IconBtn {
                boxSize: 32
                iconName: "settings"
                tip: "Code index settings"
                onClicked: Store.openSettings("codeindex")
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // ---- the graph --------------------------------------------------------------------------
            Item {
                id: graph
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                // scene units: 0..1000 square; zoom 1 = fit
                property real zoom: 1
                property real panX: 0
                property real panY: 0
                readonly property real base: Math.max(0.05, Math.min(width, height) / 1040)
                readonly property real k: base * zoom
                readonly property real ox: (width - 1000 * base) / 2 + panX
                readonly property real oy: (height - 1000 * base) / 2 + panY
                function sx(x) { return ox + x * k }
                function sy(y) { return oy + y * k }
                function fit() { zoom = 1; panX = 0; panY = 0 }
                function zoomAt(px, py, factor) {
                    const nz = Math.max(0.4, Math.min(14, zoom * factor))
                    const f = nz / zoom
                    // keep the scene point under the cursor in place
                    const cx = (width - 1000 * base) / 2, cy = (height - 1000 * base) / 2
                    panX = px - cx - (px - cx - panX) * f
                    panY = py - cy - (py - cy - panY) * f
                    zoom = nz
                }
                function centerOn(x, y) {
                    if (zoom < 2) zoom = 2.2
                    const cx = (width - 1000 * base) / 2, cy = (height - 1000 * base) / 2
                    panX = width / 2 - cx - x * base * zoom
                    panY = height / 2 - cy - y * base * zoom
                }
                onKChanged: edgeCanvas.requestPaint()
                onOxChanged: edgeCanvas.requestPaint()
                onOyChanged: edgeCanvas.requestPaint()

                Rectangle { anchors.fill: parent; color: Theme.bgInset }

                Canvas {
                    id: edgeCanvas
                    anchors.fill: parent
                    renderStrategy: Canvas.Cooperative
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        const ns = page.nodes, es = page.edges
                        if (ns.length === 0) return
                        const sel = page.selected
                        const focus = sel >= 0
                        ctx.lineWidth = 1
                        // background links first, dim when something is selected
                        ctx.strokeStyle = focus ? "rgba(255,255,255,0.025)" : "rgba(255,255,255,0.06)"
                        ctx.beginPath()
                        const limit = Math.min(es.length, focus ? 1500 : 3500)
                        for (let i = 0; i < limit; ++i) {
                            const e = es[i]
                            if (focus && (e[0] === sel || e[1] === sel)) continue
                            const a = ns[e[0]], b = ns[e[1]]
                            ctx.moveTo(graph.sx(a.x), graph.sy(a.y))
                            ctx.lineTo(graph.sx(b.x), graph.sy(b.y))
                        }
                        ctx.stroke()
                        if (!focus) return
                        const c = page.groupColor(ns[sel].group)
                        ctx.strokeStyle = "rgba(" + Math.round(c.r * 255) + "," + Math.round(c.g * 255) + "," + Math.round(c.b * 255) + ",0.8)"
                        for (const e of es) {
                            if (e[0] !== sel && e[1] !== sel) continue
                            const a = ns[e[0]], b = ns[e[1]]
                            ctx.lineWidth = Math.min(4, 0.8 + Math.log(1 + e[2]) * 0.6)
                            ctx.beginPath()
                            ctx.moveTo(graph.sx(a.x), graph.sy(a.y))
                            ctx.lineTo(graph.sx(b.x), graph.sy(b.y))
                            ctx.stroke()
                        }
                    }
                }

                // pan / zoom / deselect
                MouseArea {
                    id: panArea
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    property real lastX: 0
                    property real lastY: 0
                    property bool moved: false
                    cursorShape: pressed && moved ? Qt.ClosedHandCursor : Qt.ArrowCursor
                    onPressed: (m) => { lastX = m.x; lastY = m.y; moved = false }
                    onPositionChanged: (m) => {
                        if (!pressed) return
                        if (Math.abs(m.x - lastX) + Math.abs(m.y - lastY) > 2) moved = true
                        graph.panX += m.x - lastX
                        graph.panY += m.y - lastY
                        lastX = m.x
                        lastY = m.y
                    }
                    onClicked: if (!moved) page.select(-1, false)
                    onWheel: (w) => graph.zoomAt(w.x, w.y, w.angleDelta.y > 0 ? 1.18 : 1 / 1.18)
                }

                // directories: a faint circle each, named at the top
                Repeater {
                    model: page.groups
                    delegate: Item {
                        id: area
                        required property var modelData
                        required property int index
                        readonly property real r: modelData.r * graph.k
                        readonly property color tint: page.groupColor(index)
                        x: graph.sx(modelData.x) - r
                        y: graph.sy(modelData.y) - r
                        width: 2 * r
                        height: 2 * r
                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.rad(width / 2)
                            color: Theme.alpha(area.tint, 0.035)
                            border.color: Theme.alpha(area.tint, 0.22)
                            border.width: 1
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.top
                            anchors.bottomMargin: 3
                            visible: area.r > 18
                            text: area.modelData.name + "  " + area.modelData.count
                            color: Theme.alpha(area.tint, 0.85)
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            style: Text.Outline
                            styleColor: Theme.bgInset
                        }
                    }
                }

                Repeater {
                    model: page.nodes
                    delegate: Item {
                        id: dot
                        required property var modelData
                        required property int index
                        readonly property bool isSel: page.selected === index
                        readonly property bool isNb: page.neighbours[index] === true
                        readonly property bool isHit: page.hitNodes[index] !== undefined
                        readonly property bool searching: page.hits.length > 0
                        readonly property bool dim: (page.selected >= 0 && !isSel && !isNb) || (searching && !isHit && !isSel)
                        readonly property real r: Math.min(15, 3.2 + Math.sqrt(modelData.in) * 1.25) * Math.min(1.6, Math.max(0.8, Math.sqrt(graph.zoom)))
                        readonly property color tint: page.groupColor(modelData.group)
                        x: graph.sx(modelData.x) - r
                        y: graph.sy(modelData.y) - r
                        width: 2 * r
                        height: 2 * r
                        z: isSel ? 3 : isHit || isNb ? 2 : 1
                        visible: x > -40 && y > -40 && x < graph.width + 40 && y < graph.height + 40

                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.rad(width / 2)
                            // hollow: no summary yet
                            color: dot.modelData.summary || !dot.modelData.summarizable ? Theme.alpha(dot.tint, dot.dim ? 0.18 : 0.85)
                                                                                     : Theme.alpha(dot.tint, dot.dim ? 0.04 : 0.12)
                            border.width: dot.isSel ? 2.5 : dot.modelData.stale ? 2 : 1.2
                            border.color: dot.isSel ? Theme.text : dot.modelData.stale ? Theme.warning
                                          : Theme.alpha(dot.tint, dot.dim ? 0.25 : 0.95)
                        }
                        Rectangle {
                            // being summarized right now
                            visible: page.runningPaths[dot.modelData.path] === true
                            anchors.centerIn: parent
                            width: parent.width + 10
                            height: width
                            radius: Theme.rad(width / 2)
                            color: "transparent"
                            border.width: 2
                            border.color: Theme.accent
                            SequentialAnimation on opacity {
                                running: parent.visible
                                loops: Animation.Infinite
                                NumberAnimation { from: 1; to: 0.25; duration: 600 }
                                NumberAnimation { from: 0.25; to: 1; duration: 600 }
                            }
                        }
                        Rectangle {
                            visible: dot.isHit
                            anchors.centerIn: parent
                            width: parent.width + 8
                            height: width
                            radius: Theme.rad(width / 2)
                            color: "transparent"
                            border.width: 1.5
                            border.color: Theme.alpha(Theme.text, 0.8)
                        }
                        Text {
                            visible: !dot.dim && (dot.isSel || dot.isHit || mouse.containsMouse || (dot.isNb && graph.zoom > 2.8)
                                                  || (page.labelled[dot.index] === true && graph.zoom > 1.9) || graph.zoom > 3.6)
                            anchors.left: parent.right
                            anchors.leftMargin: 4
                            anchors.verticalCenter: parent.verticalCenter
                            text: dot.modelData.name
                            color: dot.isSel ? Theme.text : Theme.textSecondary
                            font.pixelSize: dot.isSel ? 12 : 11
                            font.weight: dot.isSel ? Font.DemiBold : Font.Normal
                            style: Text.Outline
                            styleColor: Theme.bgInset
                        }
                        MouseArea {
                            id: mouse
                            anchors.fill: parent
                            anchors.margins: -3
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onEntered: page.hovered = dot.index
                            onExited: if (page.hovered === dot.index) page.hovered = -1
                            onClicked: page.select(dot.index, false)
                            onDoubleClicked: page.select(dot.index, true)
                        }
                    }
                }

                // hover card
                Rectangle {
                    readonly property var n: page.hovered >= 0 && page.hovered < page.nodes.length ? page.nodes[page.hovered] : null
                    visible: n !== null && !panArea.pressed
                    z: 10
                    x: n ? Math.min(graph.width - width - 8, graph.sx(n.x) + 14) : 0
                    y: n ? Math.max(8, graph.sy(n.y) - height - 10) : 0
                    width: Math.min(360, hoverCol.implicitWidth + 20)
                    height: hoverCol.implicitHeight + 14
                    radius: Theme.rad(8)
                    color: Theme.surfaceRaised
                    border.color: Theme.borderStrong
                    Column {
                        id: hoverCol
                        x: 10
                        y: 7
                        spacing: 2
                        Text {
                            text: parent.parent.n ? parent.parent.n.path : ""
                            color: Theme.text
                            font.pixelSize: 12
                            font.family: Theme.fontMono
                        }
                        Text {
                            readonly property var n: parent.parent.n
                            text: n ? n.lang + " · " + n.lines + " lines · " + Fmt.plural(n.defs, "definition")
                                      + " · used by " + Fmt.plural(n.in, "file") + " · uses " + n.out
                                      + (n.stale ? " · summary outdated" : n.summary ? "" : n.summarizable ? " · no summary yet" : "") : ""
                            color: Theme.textMuted
                            font.pixelSize: 11
                        }
                    }
                }

                // empty / indexing
                Column {
                    anchors.centerIn: parent
                    visible: !page.g.indexed || page.g.layingOut === true
                    spacing: 10
                    Spinner { anchors.horizontalCenter: parent.horizontalCenter; visible: page.project !== "" && !page.g.buildError }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: page.project === "" ? "No project selected"
                              : page.g.notGit ? "Nothing to index here" : page.g.buildError ? "Indexing failed"
                              : page.g.layingOut ? "Laying out " + Fmt.plural(page.g.files || 0, "file") + "…"
                              : "Indexing the project (structure only, no model calls)…"
                        color: page.g.buildError && !page.g.notGit ? Theme.danger : Theme.textMuted
                        font.pixelSize: 13
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: text !== ""
                        text: page.g.buildError ? page.g.buildError : page.g.layingOut ? "" : page.buildLine
                        color: Theme.textMuted
                        font.pixelSize: 12
                        width: Math.min(implicitWidth, graph.width - 60)
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Btn {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: page.project !== "" && !page.g.notGit
                        iconName: "refresh"
                        text: page.g.buildError ? "Try again" : "Restart indexing"
                        tipText: "Abandon whatever is running and index the project again"
                        onClicked: App.codeIndex.restartIndexing(page.project)
                    }
                }

                // zoom controls
                Column {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 12
                    spacing: 4
                    z: 5
                    IconBtn { iconName: "zoom-in"; tip: "Zoom in"; onClicked: graph.zoomAt(graph.width / 2, graph.height / 2, 1.4) }
                    IconBtn { iconName: "zoom-out"; tip: "Zoom out"; onClicked: graph.zoomAt(graph.width / 2, graph.height / 2, 1 / 1.4) }
                    IconBtn { iconName: "maximize"; tip: "Fit"; onClicked: graph.fit() }
                }

                // legend: what the dots mean (directories are named on their circles)
                Flow {
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.margins: 12
                    width: parent.width * 0.7
                    spacing: 6
                    z: 5
                    Rectangle {
                        height: 22
                        width: keyRow.implicitWidth + 16
                        radius: Theme.rad(11)
                        color: Theme.alpha(Theme.surface, 0.9)
                        border.color: Theme.border
                        Row {
                            id: keyRow
                            anchors.centerIn: parent
                            spacing: 6
                            Text { text: "size: files using it  ·  lines: references and imports  ·"; color: Theme.textFaint; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
                            Rectangle { width: 9; height: 9; radius: Theme.rad(5); color: "transparent"; border.color: Theme.textMuted; border.width: 1.2; anchors.verticalCenter: parent.verticalCenter }
                            Text { text: "no summary"; color: Theme.textFaint; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
                            Rectangle { width: 9; height: 9; radius: Theme.rad(5); color: Theme.textMuted; border.color: Theme.warning; border.width: 2; anchors.verticalCenter: parent.verticalCenter }
                            Text { text: "outdated"; color: Theme.textFaint; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
                        }
                    }
                }
            }

            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }

            // ---- side panel ---------------------------------------------------------------------------
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 400
                color: Theme.bgSidebar

                Flickable {
                    id: side
                    anchors.fill: parent
                    contentHeight: sideCol.implicitHeight + 24
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: AppScrollBar {}

                    ColumnLayout {
                        id: sideCol
                        x: 16
                        y: 14
                        width: side.width - 32
                        spacing: 12

                        // ======== search results ========
                        ColumnLayout {
                            visible: page.hits.length > 0 && page.selected < 0
                            Layout.fillWidth: true
                            spacing: 4
                            SectionHeader { Layout.fillWidth: true; text: "Matches"; detail: String(page.hits.length) }
                            Repeater {
                                model: page.hits
                                delegate: CodeMapRow {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    title: modelData.name
                                    kind: modelData.kind
                                    detail: modelData.path + ":" + modelData.line
                                    onClicked: page.selectPath(modelData.path)
                                }
                            }
                        }

                        // ======== a file ========
                        ColumnLayout {
                            visible: page.selected >= 0 && page.details.path !== undefined
                            Layout.fillWidth: true
                            spacing: 10
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Text {
                                        Layout.fillWidth: true
                                        text: Ui.fileName(page.details.path || "")
                                        color: Theme.text
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideMiddle
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: Ui.dirName(page.details.path || "")
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                        font.family: Theme.fontMono
                                        elide: Text.ElideMiddle
                                    }
                                }
                                IconBtn { iconName: "copy"; tip: "Copy path"; onClicked: App.copyToClipboard(page.details.path) }
                                IconBtn { iconName: "external-link"; tip: "Open the file"; onClicked: Qt.openUrlExternally(Ui.fileUrl(page.details.absolutePath)) }
                                IconBtn { iconName: "x"; tip: "Back to the project"; onClicked: page.select(-1, false) }
                            }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 6
                                Badge { text: page.details.lang || "" }
                                Badge { text: (page.details.lines || 0) + " lines" }
                                Badge { text: Fmt.plural((page.details.definitions || []).length, "definition") }
                                Badge { text: "used by " + Fmt.plural((page.details.usedBy || []).length, "file"); tint: Theme.info }
                            }

                            // summary
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: sumCol.implicitHeight + 20
                                radius: Theme.rad(8)
                                color: Theme.surface
                                border.color: (page.details.changed || 0) * 100 >= (App.settingsRev, App.setting("codeIndex/bigChangePercent", 50))
                                              ? Theme.alpha(Theme.warning, 0.5) : Theme.border
                                ColumnLayout {
                                    id: sumCol
                                    x: 10
                                    y: 10
                                    width: parent.width - 20
                                    spacing: 6
                                    Text {
                                        Layout.fillWidth: true
                                        text: page.details.summary || (page.details.summarizable ? "No summary yet." : "Data or text: indexed for search only.")
                                        color: page.details.summary ? Theme.textSecondary : Theme.textFaint
                                        font.pixelSize: 13
                                        wrapMode: Text.Wrap
                                        lineHeight: 1.15
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        Text {
                                            Layout.fillWidth: true
                                            visible: !!page.details.summary
                                            text: "by " + Fmt.shortModel(page.details.model || "") + " · " + Fmt.ago(page.details.at)
                                                  + ((page.details.changed || 0) >= 0.05 ? " · " + Math.round(page.details.changed * 100) + "% of lines changed since" : "")
                                            color: (page.details.changed || 0) * 100 >= (App.settingsRev, App.setting("codeIndex/bigChangePercent", 50)) ? Theme.warning : Theme.textFaint
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                        Item { Layout.fillWidth: true; visible: !page.details.summary }
                                        Btn {
                                            visible: page.details.summarizable === true
                                            small: true
                                            busyIndicator: page.details.queued === true
                                            enabled: page.details.queued !== true
                                            iconName: "sparkles"
                                            text: page.details.queued ? "Summarizing…" : page.details.summary ? "Summarize again" : "Summarize"
                                            tipText: "Ask " + App.codeIndex.model() + " for this file's summary"
                                            onClicked: { App.codeIndex.summarizeFile(page.project, page.details.path); page.loadDetails() }
                                        }
                                    }
                                }
                            }

                            // definitions
                            SectionHeader {
                                Layout.fillWidth: true
                                text: "Definitions"
                                detail: String((page.details.definitions || []).length)
                            }
                            Repeater {
                                model: (page.details.definitions || []).slice(0, 400)
                                delegate: ColumnLayout {
                                    id: defRow
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.leftMargin: Math.min(4, modelData.depth) * 12
                                    spacing: 1
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6
                                        Text {
                                            text: defRow.modelData.kind
                                            color: Theme.textFaint
                                            font.pixelSize: 11
                                            font.family: Theme.fontMono
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: defRow.modelData.name
                                            color: Theme.text
                                            font.pixelSize: 12
                                            font.family: Theme.fontMono
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            visible: defRow.modelData.refsIn > 0
                                            text: "←" + defRow.modelData.refsIn
                                            color: Theme.info
                                            font.pixelSize: 11
                                        }
                                        Text {
                                            text: "L" + defRow.modelData.line + (defRow.modelData.endLine > defRow.modelData.line ? "-" + defRow.modelData.endLine : "")
                                            color: Theme.textFaint
                                            font.pixelSize: 11
                                            font.family: Theme.fontMono
                                        }
                                    }
                                    Text {
                                        visible: text !== ""
                                        Layout.fillWidth: true
                                        text: defRow.modelData.about
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }

                            // links
                            Repeater {
                                model: [
                                    { title: "Imports", list: (page.details.imports || []).map(p => ({ path: p, count: 0 })) },
                                    { title: "Imported by", list: (page.details.importedBy || []).map(p => ({ path: p, count: 0 })) },
                                    { title: "Uses", list: page.details.uses || [] },
                                    { title: "Used by", list: page.details.usedBy || [] }
                                ]
                                delegate: ColumnLayout {
                                    id: linkSection
                                    required property var modelData
                                    visible: modelData.list.length > 0
                                    Layout.fillWidth: true
                                    spacing: 2
                                    SectionHeader { Layout.fillWidth: true; text: linkSection.modelData.title; detail: String(linkSection.modelData.list.length) }
                                    Repeater {
                                        model: linkSection.modelData.list.slice(0, 30)
                                        delegate: CodeMapRow {
                                            required property var modelData
                                            Layout.fillWidth: true
                                            title: Ui.fileName(modelData.path)
                                            detail: Ui.dirName(modelData.path)
                                            count: modelData.count
                                            countPrefix: "×"
                                            onClicked: page.selectPath(modelData.path)
                                        }
                                    }
                                }
                            }
                        }

                        // ======== the project ========
                        ColumnLayout {
                            visible: page.selected < 0 && page.hits.length === 0
                            Layout.fillWidth: true
                            spacing: 12

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: projCol.implicitHeight + 22
                                radius: Theme.rad(8)
                                color: Theme.surface
                                border.color: page.info.state === "paused" || page.info.state === "waiting" ? Theme.alpha(Theme.warning, 0.45) : Theme.border
                                ColumnLayout {
                                    id: projCol
                                    x: 11
                                    y: 11
                                    width: parent.width - 22
                                    spacing: 8
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        Text {
                                            Layout.fillWidth: true
                                            text: "Summaries"
                                            color: Theme.text
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                        }
                                        Spinner { visible: page.info.state === "running"; Layout.preferredWidth: 14; Layout.preferredHeight: 14 }
                                        Badge {
                                            text: page.stateLabel
                                            tint: page.info.state === "running" ? Theme.info : page.info.state === "done" ? Theme.success
                                                  : page.info.state === "paused" || page.info.state === "waiting" ? Theme.warning : Theme.textMuted
                                        }
                                    }
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 6
                                        radius: Theme.rad(3)
                                        color: Theme.surfaceActive
                                        Rectangle {
                                            width: parent.width * ((page.g.summarizable || 0) > 0 ? page.g.summarized / page.g.summarizable : 0)
                                            height: parent.height
                                            radius: Theme.rad(3)
                                            color: page.info.state === "paused" || page.info.state === "waiting" ? Theme.warning : Theme.accent
                                            Behavior on width { NumberAnimation { duration: Theme.durSlow } }
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: (page.g.summarized || 0) + " of " + (page.g.summarizable || 0) + " source files"
                                              + ((page.info.queued || 0) > 0 ? " · " + page.info.queued + " to go" : "")
                                              + ((page.info.running || 0) > 0 ? " · " + Fmt.plural(page.info.running, "call") + " running" : "")
                                              + (page.info.secondsLeft !== undefined ? " · ~" + Fmt.duration(page.info.secondsLeft * 1000) + " left" : "")
                                              + ((page.g.stale || 0) > 0 ? " · " + page.g.stale + " outdated" : "")
                                              + " · " + App.codeIndex.model()
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                    // the files being summarized right now
                                    Repeater {
                                        model: (page.info.runningFiles || []).slice(0, 8)
                                        delegate: CodeMapRow {
                                            required property var modelData
                                            Layout.fillWidth: true
                                            kind: "now"
                                            title: Ui.fileName(modelData.path)
                                            detail: Ui.dirName(modelData.path) + " · " + Math.max(0, Math.round((page.tick - new Date(modelData.started).getTime()) / 1000)) + " s"
                                            onClicked: page.selectPath(modelData.path)
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: (page.info.error || "") !== ""
                                        text: page.info.error || ""
                                        color: Theme.warning
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: (page.info.failed || 0) > 0
                                        text: Fmt.plural(page.info.failed || 0, "file") + " got no usable summary from the model: "
                                              + (page.info.failedFiles || []).slice(0, 4).map(f => Ui.fileName(f.path)).join(", ")
                                              + ((page.info.failed || 0) > 4 ? ", …" : "")
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                    Flow {
                                        Layout.fillWidth: true
                                        visible: (page.info.recent || []).length > 0
                                        spacing: 6
                                        Text { text: "Latest:"; color: Theme.textFaint; font.pixelSize: 11 }
                                        Repeater {
                                            model: (page.info.recent || []).slice(0, 5)
                                            delegate: Text {
                                                required property var modelData
                                                text: Ui.fileName(modelData.path) + " (" + Fmt.ago(modelData.at) + ")"
                                                color: recentMa.containsMouse ? Theme.text : Theme.textMuted
                                                font.pixelSize: 11
                                                MouseArea {
                                                    id: recentMa
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: page.selectPath(parent.modelData.path)
                                                }
                                            }
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: page.info.state !== "running"
                                        text: page.info.auto ? "Files an agent changes a lot (≥ " + (App.settingsRev, App.setting("codeIndex/bigChangePercent", 50))
                                                              + "% of lines) or creates are summarized again automatically."
                                                            : "A small model you choose in Settings writes them; agents' searches use them. After that they "
                                                              + "only update when an agent changes a file a lot."
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                    Flow {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        Btn {
                                            readonly property var est: (page.g, page.info, page.g.indexed ? App.codeIndex.estimate(page.project, false) : ({}))
                                            visible: (est.files || 0) > 0 && (page.info.queued || 0) === 0 && page.info.state !== "paused"
                                            variant: "primary"
                                            iconName: "sparkles"
                                            small: true
                                            text: "Summarize " + Fmt.plural(est.files || 0, "file")
                                            tipText: "≈ " + Fmt.tokens(est.tokens || 0) + " tokens on " + App.codeIndex.model() + " in ≈ " + Fmt.plural(est.calls || 0, "call")
                                            onClicked: App.codeIndex.summarize(page.project, false)
                                        }
                                        Btn {
                                            visible: page.info.state === "paused" || page.info.state === "waiting"
                                            variant: "primary"
                                            small: true
                                            iconName: "play"
                                            text: page.info.state === "waiting" ? "Retry now" : "Resume"
                                            onClicked: App.codeIndex.resumeSummaries(page.project)
                                        }
                                        Btn {
                                            visible: page.info.state === "running" || page.info.state === "waiting" || page.info.state === "paused" || page.g.building === true
                                            small: true
                                            iconName: "refresh"
                                            text: "Restart"
                                            tipText: "Abandon calls that have hung, put their files back in the queue and start again"
                                            onClicked: App.codeIndex.restartIndexing(page.project)
                                        }
                                        Btn {
                                            visible: (page.info.failed || 0) > 0
                                            small: true
                                            iconName: "refresh"
                                            text: "Retry " + Fmt.plural(page.info.failed || 0, "failed file")
                                            onClicked: App.codeIndex.retryFailed(page.project)
                                        }
                                        Btn {
                                            visible: page.info.auto === true || (page.info.queued || 0) > 0
                                            small: true
                                            iconName: "pause"
                                            text: "Stop"
                                            tipText: "Clear the queue and stop automatic re-summaries"
                                            onClicked: App.codeIndex.stopSummaries(page.project)
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: saveCol.implicitHeight + 22
                                radius: Theme.rad(8)
                                color: Theme.surface
                                border.color: Theme.border
                                ColumnLayout {
                                    id: saveCol
                                    x: 11
                                    y: 11
                                    width: parent.width - 22
                                    spacing: 4
                                    Text { text: "Savings"; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                                    Text {
                                        Layout.fillWidth: true
                                        text: (page.info.calls || 0) === 0 ? "Agents haven't used the index here yet."
                                              : "≈ " + Fmt.tokens(page.info.savedTokens || 0) + " tokens saved"
                                                + ((page.info.savedUsd || 0) > 0 ? " (≈ " + Fmt.cost(page.info.savedUsd) + ")" : "")
                                                + " in " + Fmt.plural(page.info.calls, "call")
                                        color: Theme.textSecondary
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: "Cheap model: " + Fmt.tokens(page.info.spentTokens || 0) + " tokens"
                                              + ((page.info.spentUsd || 0) > 0 ? " (" + Fmt.cost(page.info.spentUsd) + ")" : "")
                                              + " · " + Fmt.plural(page.info.summaryCalls || 0, "summary call") + ", " + Fmt.plural(page.info.askCalls || 0, "question")
                                        color: Theme.textFaint
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }

                            SectionHeader { Layout.fillWidth: true; visible: page.hot.length > 0; text: "Most referenced"; detail: String(page.hot.length) }
                            Repeater {
                                model: page.hot
                                delegate: CodeMapRow {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    title: modelData.name
                                    kind: modelData.kind
                                    detail: modelData.path + ":" + modelData.line
                                    count: modelData.refsIn
                                    onClicked: page.selectPath(modelData.path)
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
