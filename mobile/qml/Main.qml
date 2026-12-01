import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Orchestrator for phones and tablets. Phones: bottom navigation, chats pushed full screen.
// ≥ 600 dp wide: navigation rail. ≥ 900 dp (tablet landscape, unfolded foldables, phone landscape):
// chats open beside the agent list.
ApplicationWindow {
    id: win
    property string startTab: ""
    property string startAgent: ""
    property string startSheet: ""
    property string startPage: ""

    width: 412
    height: 915
    visible: true
    title: "Orchestrator"
    color: Theme.bg
    // draw behind the status / navigation bars; the safe-area margins keep content clear of them
    flags: Qt.Window | Qt.ExpandedClientAreaHint

    Binding { target: Nav; property: "wide"; value: win.width >= 600 }
    Binding { target: Nav; property: "split"; value: win.width >= 900 }
    Binding { target: Nav; property: "safeTop"; value: content.SafeArea.margins.top }
    Binding { target: Nav; property: "safeBottom"; value: content.SafeArea.margins.bottom }
    Binding { target: Nav; property: "safeLeft"; value: content.SafeArea.margins.left }
    Binding { target: Nav; property: "safeRight"; value: content.SafeArea.margins.right }
    // How far the on-screen keyboard overlaps the window (0 when the window is resized for it).
    Binding {
        target: Nav
        property: "keyboardInset"
        value: {
            const r = Qt.inputMethod.keyboardRectangle
            if (!Qt.inputMethod.visible || r.height <= 0) return 0
            const top = r.y + r.height > win.height * 1.2 ? r.y / Screen.devicePixelRatio : r.y   // some platforms report device pixels
            return Math.max(0, win.height - top - Nav.safeBottom) + Nav.safeBottom
        }
    }

    Component.onCompleted: {
        Application.styleHints.colorScheme = Qt.ColorScheme.Dark   // light status-bar icons
        if (startTab !== "") Nav.tab = startTab
        Qt.callLater(() => {
            if (startAgent !== "") Nav.openAgent(startAgent)
            if (startPage !== "") Nav.openPage(startPage)
            if (startSheet !== "") openStartSheet()
        })
    }
    function openStartSheet() {
        const a = startAgent !== "" ? startAgent : "a1"
        switch (startSheet) {
        case "menu": case "details": case "team": case "mode": case "model": case "effort": case "attach":
            Nav.openSheet(startSheet, { agentId: a })
            break
        default:
            Nav.openSheet(startSheet)
        }
    }

    Item {
        id: content
        anchors.fill: parent
        anchors.topMargin: SafeArea.margins.top
        anchors.leftMargin: SafeArea.margins.left
        anchors.rightMargin: SafeArea.margins.right

        // lost the server for a moment: the last state stays on screen, this says so
        Rectangle {
            id: linkBanner
            readonly property bool shown: Store.live && Link.app !== null && Link.state !== "connected"
            anchors.left: parent.left
            anchors.right: parent.right
            height: shown ? 40 : 0
            visible: height > 0
            clip: true
            color: Theme.alpha(Link.state === "failed" ? Theme.danger : Theme.warning, 0.14)
            Behavior on height { NumberAnimation { duration: Theme.durFast } }
            Pressable { anchors.fill: parent; showState: false; onClicked: Nav.openPage("connect") }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.s4
                anchors.rightMargin: Theme.s2
                spacing: Theme.s2
                Spinner { visible: Link.state !== "failed"; color: Theme.warning }
                Icon { visible: Link.state === "failed"; name: "alert-circle"; size: 16; color: Theme.danger }
                Text {
                    Layout.fillWidth: true
                    text: Link.message !== "" ? Link.message : "Reconnecting to " + Link.serverName + "…"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fsSmall
                    elide: Text.ElideRight
                }
                Text {
                    text: "Retry"
                    color: Theme.accent
                    font.pixelSize: Theme.fsSmall
                    font.weight: Font.DemiBold
                    Pressable { anchors.fill: parent; anchors.margins: -12; showState: false; onClicked: Link.reconnect() }
                }
            }
        }

        StackView {
            id: stack
            anchors.top: linkBanner.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            initialItem: Shell {}

            // pushed pages slide in from the right, like Android's default
            pushEnter: Transition {
                ParallelAnimation {
                    NumberAnimation { property: "x"; from: stack.width * 0.25; to: 0; duration: Theme.dur; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.dur }
                }
            }
            pushExit: Transition { NumberAnimation { property: "opacity"; to: 1; duration: Theme.dur } }
            popEnter: Transition { NumberAnimation { property: "opacity"; to: 1; duration: Theme.dur } }
            popExit: Transition {
                ParallelAnimation {
                    NumberAnimation { property: "x"; to: stack.width * 0.25; duration: Theme.dur; easing.type: Easing.InCubic }
                    NumberAnimation { property: "opacity"; to: 0; duration: Theme.dur }
                }
            }
        }

        // not paired yet, or never reached the server: the pairing screen is all there is
        Loader {
            anchors.fill: parent
            z: 5
            active: Store.live && Link.app === null
            sourceComponent: ConnectPage {}
        }

        Snackbar {
            id: snackbar
            z: 10
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width - 2 * Theme.s3, 560)
            y: parent.height - height - Theme.s3 - Math.max(Nav.keyboardInset, Nav.safeBottom)
               - (stack.depth === 1 && !Nav.wide && !Qt.inputMethod.visible ? Theme.navHeight : 0)
               - (stack.depth > 1 || (Nav.split && Nav.tab === "agents") ? 120 : 0)       // above the composer
               - (stack.depth === 1 && !Nav.wide && Nav.tab === "agents" ? 72 : 0)      // above the New agent button
        }
    }

    // ---- navigation -----------------------------------------------------------------------
    property var openSheets: []

    function closeSheets() {
        for (const s of openSheets.slice()) s.close()
    }

    Connections {
        target: Nav
        function onAgentRequested(id) {
            if (!Store.agent(id)) return
            win.closeSheets()
            if (Nav.split) {
                Nav.selectedAgent = id
                Nav.tab = "agents"
                stack.pop(null)
                return
            }
            if (stack.currentItem && stack.currentItem.agentId === id) return
            if (stack.depth > 1 && stack.currentItem.agentId !== undefined) stack.replace(chatPage, { agentId: id })
            else stack.push(chatPage, { agentId: id })
        }
        function onPageRequested(name, data) {
            win.closeSheets()
            switch (name) {
            case "goals": stack.push(goalsPage); break
            case "backlogs": stack.push(backlogsPage); break
            case "settings": stack.push(settingsPage); break
            case "screenshots": stack.push(screenshotsPage); break
            case "approvals": stack.push(approvalsPage); break
            case "connect": stack.push(connectPage, { back: true }); break
            case "grab": stack.push(sessionsPage, { mode: "live" }); break
            case "recent": stack.push(sessionsPage, { mode: "recent" }); break
            case "workflows": case "experts": case "products": stack.push(libraryPage, { kind: name }); break
            case "helper": {
                const a = Store.openHelper()
                if (a) Nav.openAgent(a.id)
                else Nav.snack(Store.live ? "Couldn't start the help agent" : "Ask Orchestrator needs a connection to your computer")
                break
            }
            default: stack.push(placeholderPage, { title: data.title || "", icon: data.icon || "layout-grid",
                                                    body: data.body || "Coming to the phone soon. Use the desktop app for this for now." })
            }
        }
        function onSheetRequested(name, data) { win.openSheet(name, data) }
        function onSnackRequested(text, actionText, action) { snackbar.show(text, actionText, action) }
        function onBackRequested() { win.goBack() }
        function onSplitChanged() {
            // rotated / unfolded into a split layout: show an open chat in the detail pane instead
            if (Nav.split && stack.depth > 1 && stack.currentItem.agentId !== undefined) {
                Nav.selectedAgent = stack.currentItem.agentId
                Nav.tab = "agents"
                stack.pop(null)
            }
        }
    }

    // Back: close a sheet, then pop a page, then return to the Inbox; only then leave the app.
    function goBack() {
        if (openSheets.length > 0) { openSheets[openSheets.length - 1].close(); return true }
        if (stack.depth > 1) { stack.pop(); return true }
        if (Nav.tab !== "inbox") { Nav.tab = "inbox"; return true }
        return false
    }
    onClosing: (close) => { if (Qt.platform.os === "android" && goBack()) close.accepted = false }
    Shortcut { sequences: [StandardKey.Back, "Alt+Left"]; onActivated: win.goBack() }
    Shortcut { sequence: "Esc"; enabled: stack.depth > 1 && win.openSheets.length === 0; onActivated: stack.pop() }

    Component { id: chatPage; ChatPage {} }
    Component { id: goalsPage; GoalsPage {} }
    Component { id: backlogsPage; BacklogsPage {} }
    Component { id: settingsPage; SettingsPage {} }
    Component { id: screenshotsPage; ScreenshotsPage {} }
    Component { id: approvalsPage; ApprovalsPage {} }
    Component { id: connectPage; ConnectPage {} }
    Component { id: sessionsPage; SessionsPage {} }
    Component { id: libraryPage; LibraryPage {} }
    Component { id: placeholderPage; PlaceholderPage {} }

    // ---- sheets (created on demand, destroyed when closed) ----------------------------------
    function openSheet(name, data) {
        data = data || {}
        const a = data.agentId ? Store.agent(data.agentId) : null
        let comp = null, props = { data: data }
        switch (name) {
        case "project": comp = projectSheet; break
        case "new": comp = newAgentSheet; break
        case "menu": comp = menuSheet; break
        case "details": comp = detailsSheet; break
        case "team": comp = teamSheet; break
        case "usage": comp = usageSheet; break
        case "attach": comp = attachSheet; break
        case "permission": comp = permissionSheet; break
        case "power": comp = powerSheet; break
        case "screenshot": comp = screenshotSheet; break
        case "mode": {
            const engine = a ? a.engine : (data.engine || "claude")
            comp = optionSheet
            props.title = "Permission mode"
            props.value = a ? a.permissionMode : data.value
            props.options = Store.modesFor(engine).map(m => ({ value: m, label: Theme.permissionModeLabel(m), hint: Theme.permissionModeHint(m), icon: "shield", color: Theme.permissionModeColor(m) }))
            if (a) data.onPicked = (v) => { Store.setMode(a.id, v); Nav.snack(a.name + " → " + Theme.permissionModeLabel(v)) }
            break
        }
        case "model": {
            const engine = a ? a.engine : (data.engine || "claude")
            comp = optionSheet
            props.title = "Model"
            props.subtitle = Theme.engineName(engine)
            props.value = a ? a.model : data.value
            props.options = Store.modelsFor(engine).map(m => ({ value: m.value, label: Fmt.shortModel(m.value), hint: m.hint,
                                                                icon: Icons.engine(engine), color: Theme.engineColor(engine) }))
            if (a) data.onPicked = (v) => { Store.setModel(a.id, v); Nav.snack(a.name + " now uses " + Fmt.shortModel(v)) }
            break
        }
        case "effort": {
            comp = optionSheet
            props.title = "Reasoning effort"
            props.value = a ? a.effort : data.value
            props.options = Store.effortsFor(a ? a.engine : (data.engine || "claude"), a ? a.model : (data.model || ""))
                                 .map(e => ({ value: e, label: Theme.effortLabel(e), icon: "gauge" }))
            if (a) data.onPicked = (v) => Store.setEffort(a.id, v)
            break
        }
        case "recipient": {
            comp = optionSheet
            props.title = "Send to"
            props.value = data.value
            props.options = Store.agents.filter(x => Store.inProject(x)).map(x => ({ value: x.name, label: x.name, hint: x.title, icon: Icons.agentGlyph(x), color: Theme.agentColor(x) }))
            break
        }
        default: return
        }
        const s = comp.createObject(win, props)
        openSheets = openSheets.concat([s])
        s.closed.connect(() => {
            openSheets = openSheets.filter(x => x !== s)
            s.destroy()
        })
        s.open()
    }

    Component { id: optionSheet; OptionSheet {} }
    Component { id: projectSheet; ProjectSheet {} }
    Component { id: newAgentSheet; NewAgentSheet {} }
    Component { id: menuSheet; AgentMenuSheet {} }
    Component { id: detailsSheet; DetailsSheet {} }
    Component { id: teamSheet; TeamSheet {} }
    Component { id: usageSheet; UsageSheet {} }
    Component { id: attachSheet; AttachSheet {} }
    Component { id: permissionSheet; PermissionMoreSheet {} }
    Component { id: powerSheet; PowerSheet {} }
    Component { id: screenshotSheet; ScreenshotSheet {} }
}
