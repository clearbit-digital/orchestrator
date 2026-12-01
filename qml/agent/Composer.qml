import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// Message box. Enter sends, Shift+Enter inserts a newline. While the agent is
// busy, messages are injected into the running turn; Ctrl+Enter queues them as a
// new agent instead (fresh context, starts when this one finishes its turn).
// Files go with the message: pasted (Ctrl+V: images, copied files), dropped on the box or picked with "+";
// they show as chips above the text and the agent gets their paths. "@" completes a file of the project.
Item {
    id: c
    property var agent: null
    property real columnWidth: 720
    property real columnX: 0
    readonly property bool busy: agent ? agent.busy : false
    readonly property bool alive: agent ? agent.alive : false
    // Files for the next message: [{path, name, image}] (paths on the server's computer).
    property var attachments: []
    readonly property bool canSend: (input.text.trim().length > 0 || attachments.length > 0) && agent !== null
    readonly property bool queued: agent !== null && agent.status === "queued"
    readonly property bool canQueue: canSend && busy && agent.role !== "helper"
    // Agents queued to run after this one, in order (each waits for the one before it).
    readonly property var queuedNext: {
        const out = []
        if (!agent) return out
        let after = agent.id
        while (out.length < 50) {
            let next = null
            for (let i = 0; i < App.agents.count && !next; ++i) {
                const q = App.agents.at(i)
                if (q && q.startAfter === after && q.status === "queued") next = q
            }
            if (!next) break
            out.push(next)
            after = next.id
        }
        return out
    }

    implicitHeight: col.implicitHeight + 18

    // The message waits while we ask whether to compact a large context first (Agent.compactAdvised).
    property bool compactAsk: false
    onBusyChanged: if (busy) compactAsk = false
    function answerCompact(yes) {
        compactAsk = false
        if (yes) agent.compact()
        else agent.declineCompact()
        send(true)
    }
    function send(asked) {
        if (!canSend) return
        const t = input.text.trim()
        if (asked !== true && !busy && agent.compactAdvised && !t.startsWith("/")) {
            compactAsk = true
            return
        }
        compactAsk = false
        if (attachments.length > 0) agent.sendWithAttachments(t, attachments.map(a => a.path))
        else agent.send(t)
        input.clear()
        attachments = []
        slashDismissed = false
        pushHistory(t)
        clearDraft()
    }

    function clearDraft() {
        if (Store.demo || !agent) return
        draftTimer.stop()
        App.removeSetting(draftKey(agent.id))
        App.removeSetting(filesKey(agent.id))
        historyIndex = -1
    }

    // ---- attachments ---------------------------------------------------------------
    function addFile(path) {
        if (!path || attachments.some(a => a.path === path)) return
        const name = Attach.fileName(path)
        attachments = attachments.concat([{ path: path, name: name, image: Attach.isImageName(name) }])
    }
    // A file of this computer (picked, dropped, copied in a file manager): the server reads it where it is.
    function addUrl(url) {
        const p = Attach.localPath(String(url))
        if (p !== "") addFile(p)
    }
    // Bytes without a file (a pasted screenshot): the server stores them.
    function addBytes(name, bytes) {
        const p = bytes.byteLength > 0 ? App.saveAttachment(name, bytes) : ""
        if (p !== "") addFile(p)
        else Store.toast("Couldn't attach", name, "", "error")
    }
    // Ctrl+V with files or an image on the clipboard (not text): true when taken.
    function pasteAttachments() {
        const files = Attach.clipboardFiles()
        if (files.length > 0) { files.forEach(addFile); return true }
        const img = Attach.clipboardImage()
        if (!(img.byteLength > 0)) return false
        addBytes("pasted-image.png", img)
        return true
    }
    function removeFile(path) { attachments = attachments.filter(a => a.path !== path) }

    // ---- @ file mentions -----------------------------------------------------------
    property bool mentionDismissed: false
    property int mentionIndex: 0
    // The "@word" the cursor is at the end of: {query, start}, or null.
    readonly property var mentionToken: {
        const m = /(?:^|\s)@([^\s@"]*)$/.exec(input.text.substring(0, input.cursorPosition))
        return m ? { query: m[1], start: input.cursorPosition - m[1].length - 1 } : null
    }
    readonly property var mentionMatches: !agent || mentionDismissed || !mentionToken || slashMatches.length > 0 ? []
        : agent.mentionFiles(mentionToken.query, 8)
    onMentionTokenChanged: { mentionIndex = 0; if (!mentionToken) mentionDismissed = false }
    function completeMention(i) {
        const f = mentionMatches[i]
        if (f === undefined || !mentionToken) return
        const start = mentionToken.start
        input.remove(start, input.cursorPosition)
        input.insert(start, (/\s/.test(f) ? '@"' + f + '"' : "@" + f) + " ")
    }
    // A new agent like this one (same project, engine, model) that starts on the message, in a
    // fresh session, once this agent's turn ends (after anything already queued behind it).
    function queueNext() {
        if (!canQueue) return
        const orch = agent.role === "orchestrator"
        App.createAgent({
            engine: agent.engine,
            role: orch ? "orchestrator" : "standalone",
            cwd: agent.cwd,
            model: agent.model,
            effort: agent.effort,
            permissionMode: agent.permissionMode,
            workflowId: orch ? agent.workflowId : "",
            workerPolicy: orch ? agent.workerPolicy : ({}),
            confirmSpawns: orch ? agent.confirmSpawns : false,
            prompt: input.text.trim() + c.attachments.map(a => "\n[attached: " + a.path + "]").join(""),
            startAfter: agent.id
        })
        pushHistory(input.text.trim())
        input.clear()
        attachments = []
        slashDismissed = false
        clearDraft()
    }

    // ---- slash commands (Claude Code sessions report them) -----------------------
    property bool slashDismissed: false
    property int slashIndex: 0
    readonly property var slashMatches: {
        if (!agent || slashDismissed) return []
        const cmds = agent.slashCommands || []
        const t = input.text
        if (cmds.length === 0 || !t.startsWith("/") || /\s/.test(t)) return []
        const q = t.substring(1).toLowerCase()
        const scored = []
        for (const c of cmds) {
            const name = String(c.name || "").replace(/^\//, "")
            const n = name.toLowerCase()
            let score = -1
            if (q === "") score = 1
            else if (n.startsWith(q)) score = 1000 - n.length
            else score = Ui.fuzzyScore(q, n)
            if (score >= 0) scored.push({ name: name, description: c.description || "", argumentHint: c.argumentHint || "", score: score })
        }
        scored.sort((a, b) => b.score - a.score)
        return scored.slice(0, 8)
    }
    onSlashMatchesChanged: slashIndex = 0
    function completeSlash(i) {
        const m = slashMatches[i]
        if (!m) return
        input.text = "/" + m.name + " "
        input.cursorPosition = input.length
        slashDismissed = true
    }
    function focusInput() { input.forceActiveFocus() }

    Connections {
        target: Store
        function onComposerFillRequested(agentId, text) {
            if (!c.agent || c.agent.id !== agentId) return
            input.text = text
            input.cursorPosition = input.length
            c.focusInput()
        }
    }

    // ---- drafts and history (both kept in settings, per agent) -----------------------
    // The draft is what you were typing; history is what you already sent (Up recalls it).
    readonly property bool atFirstLine: input.text.substring(0, input.cursorPosition).indexOf("\n") === -1
    readonly property var history: c.agent ? (App.settingsRev, App.setting("history/" + c.agent.id, []) || []) : []
    // Where Up/Down are walking: -1 = editing the draft, else an index into history.
    property int historyIndex: -1
    property string historyDraft: ""
    property string _prevId: ""

    function draftKey(id) { return "drafts/" + id }
    function filesKey(id) { return "draftFiles/" + id }

    // Writes what is in the box under `id`: the draft of the agent the box belongs to (on an agent switch
    // that is still the one being left, the box isn't reloaded yet).
    function saveDraftFor(id) {
        if (Store.demo || !id) return
        const text = historyIndex >= 0 ? historyDraft : input.text
        const files = attachments.map(a => a.path)
        if (text === "") App.removeSetting(draftKey(id))
        else App.setSetting(draftKey(id), text)
        if (files.length === 0) App.removeSetting(filesKey(id))
        else App.setSetting(filesKey(id), files)
    }
    function saveDraft() { if (c.agent) saveDraftFor(c.agent.id) }
    // Attachments come back only if their files are still there.
    function restoreDraft(id) {
        input.text = String(App.setting(draftKey(id), "") || "")
        input.cursorPosition = input.length
        const files = App.setting(filesKey(id), []) || []
        attachments = files.filter(p => App.fileExists(String(p)))
                           .map(p => ({ path: String(p), name: Attach.fileName(String(p)), image: Attach.isImageName(Attach.fileName(String(p))) }))
    }
    function pushHistory(text) {
        if (!c.agent || text.trim() === "") return
        let h = c.history.concat([text])
        if (h.length > 50) h = h.slice(h.length - 50)
        App.setSetting("history/" + c.agent.id, h)
        historyIndex = -1
    }
    function recallText(text) {
        input.text = text
        input.cursorPosition = input.length
    }
    // Shell-style: Up walks back through what was sent, Down forward to the draft again.
    function historyUp() {
        if (!c.agent || c.history.length === 0) return false
        if (historyIndex === -1) historyDraft = input.text
        historyIndex = historyIndex <= 0 ? c.history.length - 1 : historyIndex - 1
        recallText(c.history[historyIndex])
        return true
    }
    function historyDown() {
        if (historyIndex < 0) return false
        if (historyIndex + 1 >= c.history.length) {
            historyIndex = -1
            recallText(historyDraft)
            return true
        }
        historyIndex++
        recallText(c.history[historyIndex])
        return true
    }

    Timer {
        id: draftTimer
        interval: 500
        onTriggered: c.saveDraft()
    }
    onAttachmentsChanged: if (!Store.demo && c.historyIndex < 0) draftTimer.restart()
    // Window closed or app quit with the debounce still pending: bank it now.
    Component.onDestruction: { if (draftTimer.running && !Store.demo) c.saveDraft() }

    onAgentChanged: {
        compactAsk = false
        // Still within the debounce window: bank what is in the box for the agent we are leaving.
        if (_prevId && App.agentById(_prevId)) saveDraftFor(_prevId)
        draftTimer.stop()
        if (agent) restoreDraft(agent.id)
        else { input.text = ""; attachments = [] }
        historyIndex = -1
        historyDraft = ""
        _prevId = agent ? agent.id : ""
    }

    Column {
        id: col
        x: c.columnX
        width: c.columnWidth
        spacing: 8

        // queued banner
        Rectangle {
            visible: c.queued
            width: parent.width
            height: visible ? 40 : 0
            radius: Theme.r4
            color: Theme.alpha(Theme.accent, 0.08)
            border.color: Theme.alpha(Theme.accent, 0.35)
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 6
                spacing: 8
                Icon { name: "skip-forward"; size: 14; color: Theme.accent }
                Text {
                    Layout.fillWidth: true
                    text: {
                        if (!c.queued) return ""
                        const after = App.agentById(c.agent.startAfter)
                        return after ? "Queued — starts with a fresh session when " + after.name + " finishes its turn."
                                     : (c.agent.statusText || "Queued") + "."
                    }
                    color: Theme.textSecondary
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Btn {
                    small: true
                    variant: "tinted"
                    tint: Theme.accent
                    iconName: "play"
                    text: "Start now"
                    onClicked: c.agent.startQueued()
                }
            }
        }

        // large context: compact it before this message?
        Rectangle {
            visible: c.compactAsk
            width: parent.width
            height: visible ? 40 : 0
            radius: Theme.r4
            color: Theme.alpha(Theme.accent, 0.08)
            border.color: Theme.alpha(Theme.accent, 0.35)
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 6
                spacing: 8
                Icon { name: "layers"; size: 14; color: Theme.accent }
                Text {
                    Layout.fillWidth: true
                    text: c.agent ? "Context: " + Fmt.tokens(c.agent.contextTokens) + ". Do you want to compact?" : ""
                    color: Theme.textSecondary
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Btn {
                    small: true
                    variant: "tinted"
                    tint: Theme.accent
                    text: "Yes"
                    onClicked: c.answerCompact(true)
                }
                Btn {
                    small: true
                    text: "No"
                    onClicked: c.answerCompact(false)
                }
            }
        }

        // stopped by a Claude usage limit
        Rectangle {
            id: limitBanner
            readonly property bool weekly: String(App.claudeUsage.limitType || "").indexOf("seven_day") === 0
            readonly property bool handedOff: c.agent && c.agent.role === "worker"
            visible: c.agent !== null && c.agent.engine === "claude" && c.agent.limitBlocked && !App.claudeLowPriority && !c.busy
            width: parent.width
            height: visible ? 40 : 0
            radius: Theme.r4
            color: Theme.alpha(Theme.warning, 0.08)
            border.color: Theme.alpha(Theme.warning, 0.35)
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 6
                spacing: 8
                Icon { name: "gauge"; size: 14; color: Theme.warning }
                Text {
                    Layout.fillWidth: true
                    text: limitBanner.handedOff ? "Usage limit — its orchestrator decides what happens next"
                          : limitBanner.weekly ? "Claude's weekly limit is reached" + (App.claudeUsage.limitResetsAt ? " · resets " + Fmt.dateTime(App.claudeUsage.limitResetsAt) : "")
                          : App.claudeUsage.sessionLimited ? "Claude's 5-hour limit is reached · carries on at " + Fmt.time(App.claudeUsage.limitResetsAt)
                          : "Stopped by a Claude usage limit"
                    color: Theme.textSecondary
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Btn {
                    visible: !limitBanner.weekly && !limitBanner.handedOff
                    small: true
                    variant: "tinted"
                    tint: Theme.accent
                    iconName: "play"
                    text: "Continue at lower priority"
                    tipText: "Same as Claude Code's /low-priority: uses your weekly limit and may wait for spare capacity (only some plans have it)"
                    onClicked: App.setClaudeLowPriority(true)
                }
            }
        }

        // stopped banner
        Rectangle {
            visible: c.agent !== null && !c.alive
            width: parent.width
            height: visible ? 40 : 0
            radius: Theme.r4
            color: c.agent && c.agent.status === "error" ? Theme.alpha(Theme.danger, 0.08) : Theme.surface
            border.color: c.agent && c.agent.status === "error" ? Theme.alpha(Theme.danger, 0.35) : Theme.border
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 6
                spacing: 8
                Icon {
                    name: c.agent && c.agent.status === "error" ? "alert-triangle" : "power"
                    size: 14
                    color: c.agent && c.agent.status === "error" ? Theme.danger : Theme.textMuted
                }
                Text {
                    Layout.fillWidth: true
                    text: {
                        if (!c.agent) return ""
                        if (c.agent.status === "error")
                            return "Session crashed" + (c.agent.lastError ? " — " + c.agent.lastError : "")
                        const restored = (c.agent.statusText || "").indexOf("Restored") === 0
                        let t = restored ? "Restored from your last session — resume to continue, or just send a message."
                                         : "Session stopped — resume it, or just send a message."
                        if (c.agent.queuedCount > 0)
                            t += "  " + Fmt.plural(c.agent.queuedCount, "side-channel message") + " held until then."
                        return t
                    }
                    color: Theme.textSecondary
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Btn {
                    // basebox: its project has no box yet, so it can't run (agents run only in boxes)
                    visible: c.agent !== null && App.boxes.enabled && c.agent.box === ""
                    small: true
                    variant: "tinted"
                    tint: Theme.accent
                    iconName: "package"
                    text: "Create a box…"
                    onClicked: Store.boxRequested(App.workspace.projectFor(c.agent.cwd))
                }
                Btn {
                    small: true
                    variant: "tinted"
                    tint: Theme.accent
                    iconName: "rotate-ccw"
                    text: "Resume"
                    onClicked: c.agent.resume()
                }
            }
        }

        Rectangle {
            id: card
            width: parent.width
            // Grow with the text up to ~40% of the window, then scroll. The ScrollView's margins
            // count too, or the last row ends up just below the visible area.
            readonly property real maxInputHeight: Math.max(240, c.Window.height / Store.uiScale * 0.4)
            height: Math.min(maxInputHeight, Math.max(46, input.implicitHeight)) + 2 * sv.anchors.margins + toolbar.height + chips.height
            radius: Theme.rad(14)
            color: Theme.surface
            border.color: input.activeFocus ? Theme.alpha(Theme.accent, 0.6) : Theme.borderStrong
            Behavior on border.color { ColorAnimation { duration: Theme.dur } }
            Shadow { visible: !Theme.flat; radius: Theme.rad(14); layers: 4; strength: 0.08; offsetY: 4; step: 3 }

            // attachments of the next message
            Flow {
                id: chips
                x: 10
                y: 10
                width: parent.width - 20
                spacing: 6
                visible: c.attachments.length > 0
                height: visible ? implicitHeight + 6 : 0
                Repeater {
                    model: c.attachments
                    delegate: Rectangle {
                        id: chip
                        required property var modelData
                        height: 34
                        width: Math.min(220, chipRow.implicitWidth + 10)
                        radius: Theme.r2
                        color: Theme.surfaceRaised
                        border.color: Theme.border
                        Row {
                            id: chipRow
                            x: 4
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6
                            Item {
                                width: 26
                                height: 26
                                anchors.verticalCenter: parent.verticalCenter
                                Image {
                                    anchors.fill: parent
                                    visible: chip.modelData.image && status === Image.Ready
                                    source: chip.modelData.image ? Ui.fileUrl(chip.modelData.path) : ""
                                    sourceSize.width: 52
                                    sourceSize.height: 52
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                }
                                Icon {
                                    anchors.centerIn: parent
                                    visible: !chip.modelData.image
                                    name: "file-text"
                                    size: 16
                                    color: Theme.textMuted
                                }
                            }
                            Text {
                                width: Math.min(implicitWidth, 150)
                                text: chip.modelData.name
                                color: Theme.textSecondary
                                font.pixelSize: 12
                                elide: Text.ElideMiddle
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            IconBtn {
                                boxSize: 22
                                iconSize: 12
                                iconName: "x"
                                tip: "Remove"
                                anchors.verticalCenter: parent.verticalCenter
                                onClicked: c.removeFile(chip.modelData.path)
                            }
                        }
                    }
                }
            }

            ScrollView {
                id: sv
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: chips.bottom
                anchors.bottom: toolbar.top
                anchors.margins: 2
                ScrollBar.vertical: AppScrollBar {}
                TextArea {
                    id: input
                    wrapMode: TextEdit.Wrap
                    color: Theme.text
                    font.pixelSize: 14
                    leftPadding: 14
                    rightPadding: 14
                    topPadding: 13
                    bottomPadding: 6
                    placeholderText: !c.agent ? "" : c.busy
                        ? "Steer " + c.agent.name + " — your message is injected into the current turn (Ctrl+↵ queues a new agent)…"
                        : c.queued ? "Message " + c.agent.name + " — sending starts it now, after its task…"
                        : c.agent.role === "helper" ? "Ask anything about Orchestrator — or ask it to set something up for you…"
                        : !c.alive ? "Message " + c.agent.name + " — sending resumes the session…"
                        : "Message " + c.agent.name + "…" + ((c.agent.slashCommands || []).length > 0 ? "   (/ for commands)" : "")
                    placeholderTextColor: Theme.textFaint
                    selectionColor: Theme.alpha(Theme.accent, 0.45)
                    selectedTextColor: Theme.text
                    selectByMouse: true
                    background: null
                    onTextChanged: {
                        if (c.slashDismissed && !text.startsWith("/")) c.slashDismissed = false
                        // While walking the history Up put a sent message in the box, that isn't the draft.
                        if (!Store.demo && c.historyIndex < 0) draftTimer.restart()
                    }
                    Keys.onPressed: (e) => {
                        if (e.matches(StandardKey.Paste) && c.pasteAttachments()) { e.accepted = true; return }
                        const mention = c.mentionMatches.length > 0
                        if (mention && e.key === Qt.Key_Down) {
                            c.mentionIndex = (c.mentionIndex + 1) % c.mentionMatches.length; e.accepted = true; return
                        }
                        if (mention && e.key === Qt.Key_Up) {
                            c.mentionIndex = (c.mentionIndex - 1 + c.mentionMatches.length) % c.mentionMatches.length; e.accepted = true; return
                        }
                        if (mention && (e.key === Qt.Key_Tab || ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && !(e.modifiers & Qt.ShiftModifier)))) {
                            c.completeMention(c.mentionIndex); e.accepted = true; return
                        }
                        if (mention && e.key === Qt.Key_Escape) {
                            c.mentionDismissed = true; e.accepted = true; return
                        }
                        const slash = c.slashMatches.length > 0
                        if (slash && e.key === Qt.Key_Down) {
                            c.slashIndex = (c.slashIndex + 1) % c.slashMatches.length; e.accepted = true; return
                        }
                        if (slash && e.key === Qt.Key_Up) {
                            c.slashIndex = (c.slashIndex - 1 + c.slashMatches.length) % c.slashMatches.length; e.accepted = true; return
                        }
                        // History only once the popups are out of the way: on the first line, or an empty box.
                        if (!mention && !slash && e.key === Qt.Key_Up && (input.text === "" || c.atFirstLine) && c.historyUp()) {
                            e.accepted = true; return
                        }
                        if (!mention && !slash && e.key === Qt.Key_Down && c.historyDown()) {
                            e.accepted = true; return
                        }
                        if (slash && e.key === Qt.Key_Tab) {
                            c.completeSlash(c.slashIndex); e.accepted = true; return
                        }
                        if (slash && e.key === Qt.Key_Escape) {
                            c.slashDismissed = true; e.accepted = true; return
                        }
                        if (slash && (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && !(e.modifiers & Qt.ShiftModifier)
                                && input.text !== "/" + c.slashMatches[c.slashIndex].name) {
                            c.completeSlash(c.slashIndex); e.accepted = true; return
                        }
                        if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier) && c.busy) {
                            c.queueNext()
                            e.accepted = true
                        } else if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && !(e.modifiers & Qt.ShiftModifier)) {
                            c.send()
                            e.accepted = true
                        } else if (e.key === Qt.Key_K && (e.modifiers & Qt.ControlModifier)) {
                            Store.paletteRequested()
                            e.accepted = true
                        } else if (e.key === Qt.Key_Escape && c.compactAsk) {
                            c.compactAsk = false
                            e.accepted = true
                        } else if (e.key === Qt.Key_Escape && c.busy && input.text === "") {
                            c.agent.interrupt()
                            e.accepted = true
                        }
                    }
                }
            }

            Item {
                id: toolbar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 42
                // Narrow composer: icon-only buttons, and the chips on the left show what fits, most useful first.
                readonly property bool compactButtons: width < 480
                readonly property real buttonsWidth: (stopBtn.visible ? stopBtn.width + 8 : 0) + (queueBtn.visible ? queueBtn.width + 8 : 0) + sendBtn.width
                readonly property real leftRoom: width - buttonsWidth - 30 - attachBtn.width - 6
                readonly property bool showNext: c.queuedNext.length > 0 && leftRoom >= toChip.implicitWidth + 6 + 60
                readonly property real usedByNext: showNext ? nextChip.implicitWidth + 6 : 0
                readonly property bool showHeld: c.agent !== null && c.agent.queuedCount > 0
                                                 && leftRoom >= toChip.implicitWidth + usedByNext + heldBadge.implicitWidth + 6
                readonly property bool showInjects: c.busy
                                                    && leftRoom >= toChip.implicitWidth + usedByNext + (showHeld ? heldBadge.implicitWidth + 6 : 0) + injectsBadge.implicitWidth + 6

                Row {
                    id: toolbarLeft
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6

                    IconBtn {
                        id: attachBtn
                        iconName: "plus"
                        tip: "Attach files or images — or paste or drop them here"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: attachDialog.open()
                    }
                    Rectangle {
                        id: toChip
                        implicitHeight: 24
                        implicitWidth: toRow.implicitWidth + 14
                        radius: Theme.rad(12)
                        color: Theme.surfaceRaised
                        border.color: Theme.border
                        anchors.verticalCenter: parent.verticalCenter
                        Row {
                            id: toRow
                            anchors.centerIn: parent
                            spacing: 6
                            Text { text: "To"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
                            EngineMark {
                                engine: c.agent ? c.agent.engine : "claude"
                                role: c.agent ? c.agent.role : ""
                                size: 15
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                width: Math.min(implicitWidth, 200, Math.max(24, toolbar.leftRoom - 56))
                                text: c.agent ? c.agent.name : ""
                                color: Theme.textSecondary
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }
                    Badge {
                        id: injectsBadge
                        visible: toolbar.showInjects
                        text: "injects mid-turn"
                        iconName: "zap"
                        tint: Theme.warning
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Badge {
                        id: heldBadge
                        visible: toolbar.showHeld
                        text: c.agent ? c.agent.queuedCount + " queued" : ""
                        tint: Theme.textMuted
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    ChipButton {
                        id: nextChip
                        visible: toolbar.showNext
                        maxWidth: Math.min(220, toolbar.leftRoom - toChip.implicitWidth - 6)
                        implicitHeight: 22
                        iconName: "skip-forward"
                        tint: Theme.accent
                        text: c.queuedNext.length === 1 ? "Next: " + c.queuedNext[0].name
                                                        : c.queuedNext.length + " agents queued next"
                        tip: "Starts with a fresh session when this turn ends — click to open"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: Store.openAgent(c.queuedNext[0])
                    }
                }

                Row {
                    id: toolbarRight
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8

                    Text {
                        // only where it fits between the chips on the left and the buttons
                        visible: c.width > 640 && toolbar.width - toolbarLeft.width - toolbar.buttonsWidth - 40 > implicitWidth
                        text: c.busy ? "Esc interrupts · Ctrl+↵ queue" : "↵ send · ⇧↵ newline"
                        color: Theme.textFaint
                        font.pixelSize: 12
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    IconBtn {
                        id: stopBtn
                        visible: c.busy
                        boxSize: 30
                        iconName: "circle-stop"
                        iconColor: hovered ? Theme.danger : Theme.textMuted
                        tip: "Interrupt"
                        shortcut: "Esc"
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: c.agent.interrupt()
                    }
                    Btn {
                        id: queueBtn
                        visible: c.busy && c.agent.role !== "helper"
                        anchors.verticalCenter: parent.verticalCenter
                        implicitHeight: 30
                        iconName: "skip-forward"
                        text: toolbar.compactButtons ? "" : "Queue"
                        leftPadding: toolbar.compactButtons ? 0 : 10
                        rightPadding: toolbar.compactButtons ? 0 : 12
                        enabled: c.canQueue
                        tipText: "Queue as a new agent (Ctrl+Enter): starts on this with a fresh context when " + (c.agent ? c.agent.name : "") + " finishes its turn"
                        onClicked: c.queueNext()
                    }
                    Btn {
                        id: sendBtn
                        anchors.verticalCenter: parent.verticalCenter
                        implicitHeight: 30
                        variant: c.busy ? "tinted" : "primary"
                        tint: Theme.warning
                        iconName: c.busy ? "zap" : "arrow-up"
                        text: c.busy && !toolbar.compactButtons ? "Inject" : ""
                        leftPadding: c.busy && !toolbar.compactButtons ? 10 : 0
                        rightPadding: c.busy && !toolbar.compactButtons ? 12 : 0
                        enabled: c.canSend
                        tipText: c.busy ? "Inject into the running turn" : "Send"
                        onClicked: c.send()
                    }
                }
            }
        }
    }

        FileDialog {
            id: attachDialog
            title: "Attach files"
            fileMode: FileDialog.OpenFiles
            onAccepted: { selectedFiles.forEach(u => c.addUrl(u)); c.focusInput() }
        }

        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["text/uri-list"]
            onDropped: (e) => {
                if (e.hasUrls) e.urls.forEach(u => c.addUrl(u))
                c.focusInput()
            }
        }
        Rectangle {
            visible: drop.containsDrag
            x: col.x
            y: col.y + card.y
            width: col.width
            height: card.height
            radius: Theme.rad(14)
            z: 20
            color: Theme.alpha(Theme.accent, 0.1)
            border.color: Theme.accent
            border.width: 2
            Text {
                anchors.centerIn: parent
                text: "Drop to attach"
                color: Theme.accent
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
        }

        Rectangle {
            id: mentionPanel
            visible: c.mentionMatches.length > 0
            z: 10
            x: col.x
            y: col.y + card.y - height - 8
            width: col.width
            height: visible ? mentionList.contentHeight + 12 : 0
            radius: Theme.r4
            color: Theme.surfaceRaised
            border.color: Theme.borderStrong
            Shadow { visible: !Theme.flat; radius: Theme.r4; layers: 4; strength: 0.08; offsetY: 4 }
            ListView {
                id: mentionList
                x: 6
                y: 6
                width: parent.width - 12
                height: contentHeight
                interactive: false
                model: c.mentionMatches
                delegate: Rectangle {
                    id: mr
                    required property string modelData
                    required property int index
                    width: mentionList.width
                    height: 28
                    radius: Theme.r2
                    color: index === c.mentionIndex ? Theme.selected : "transparent"
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onEntered: c.mentionIndex = mr.index
                        onClicked: { c.completeMention(mr.index); input.forceActiveFocus() }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8
                        Icon { name: Attach.isImageName(mr.modelData) ? "image" : "file-text"; size: 13; color: Theme.textMuted }
                        Text {
                            text: Ui.fileName(mr.modelData)
                            color: Theme.text
                            font.family: Theme.fontMono
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                        Text {
                            Layout.fillWidth: true
                            text: Ui.dirName(mr.modelData) === "." ? "" : Ui.dirName(mr.modelData)
                            color: Theme.textFaint
                            font.family: Theme.fontMono
                            font.pixelSize: 12
                            elide: Text.ElideMiddle
                        }
                        Kbd { visible: mr.index === c.mentionIndex; keys: "Tab" }
                    }
                }
            }
        }

        Rectangle {
            id: slashPanel
            visible: c.slashMatches.length > 0
            z: 10
            x: col.x
            y: col.y + card.y - height - 8
            width: col.width
            height: visible ? slashList.contentHeight + 12 : 0
            radius: Theme.r4
            color: Theme.surfaceRaised
            border.color: Theme.borderStrong
            Shadow { visible: !Theme.flat; radius: Theme.r4; layers: 4; strength: 0.08; offsetY: 4 }
            ListView {
                id: slashList
                x: 6
                y: 6
                width: parent.width - 12
                height: contentHeight
                interactive: false
                model: c.slashMatches
                delegate: Rectangle {
                    id: sr
                    required property var modelData
                    required property int index
                    width: slashList.width
                    height: 32
                    radius: Theme.r2
                    color: index === c.slashIndex ? Theme.selected : "transparent"
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onEntered: c.slashIndex = sr.index
                        onClicked: { c.completeSlash(sr.index); input.forceActiveFocus() }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8
                        Text {
                            text: "/" + sr.modelData.name
                            color: Theme.text
                            font.family: Theme.fontMono
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                        Text {
                            visible: sr.modelData.argumentHint !== ""
                            text: sr.modelData.argumentHint
                            color: Theme.textFaint
                            font.family: Theme.fontMono
                            font.pixelSize: 12
                        }
                        Text {
                            Layout.fillWidth: true
                            text: sr.modelData.description
                            color: Theme.textMuted
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        Kbd { visible: sr.index === c.slashIndex; keys: "Tab" }
                    }
                }
            }
        }
}
