import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Settings → Logins: every sign-in in one place: Claude (this computer, more accounts, and for basebox boxes), Codex
// and Cursor Agent (used by every box).
Flickable {
    id: tab
    clip: true
    contentHeight: col.implicitHeight + 8
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    readonly property var boxes: App.boxes
    property string tokenError: ""
    property string apiKeyError: ""
    property string accountError: ""
    property string installNote: ""

    Component.onCompleted: tab.boxes.refreshLogins() // signed in or out with the CLIs meanwhile

    Connections {
        target: App.boxes
        function onClaudeCodeInstallFinished(ok, output) {
            tab.installNote = ok ? "Claude Code is installed for boxes." : "The install failed: " + output.split("\n").slice(-3).join(" ")
        }
    }

    component Row2: RowLayout {
        id: r
        property string label
        property string hint: ""
        default property alias control: holder.data
        Layout.fillWidth: true
        spacing: 16
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text { text: r.label; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
            Text {
                visible: r.hint !== ""
                Layout.fillWidth: true
                text: r.hint
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
        RowLayout { id: holder; spacing: 8 }
    }

    // A CLI's account: signed in on this computer (`codex login`, `cursor-agent login`), else an API key as a fallback.
    component LoginRows: ColumnLayout {
        id: lr
        property string engine
        property string label
        property bool signedIn
        property bool hasKey
        property string accountHint
        property string keyPlaceholder
        property string softwareNote: ""
        property var saveKey
        readonly property bool busy: tab.boxes.signingIn === lr.engine
        visible: tab.boxes.enabled
        Layout.fillWidth: true
        spacing: 8
        Row2 {
            label: lr.label
            hint: (lr.signedIn
                   ? "Signed in on this computer. Every box uses this login: it is copied into a box when its agent starts (the box can read it), and a token refreshed there comes back here."
                   : lr.hasKey
                     ? "Using a saved API key (given to agents in boxes; the box can see it). Sign in to use your subscription instead."
                     : lr.accountHint + " once, on this computer: every box, in every project, uses it. Or paste an API key below.")
                  + lr.softwareNote
            Badge {
                visible: lr.signedIn || lr.hasKey
                text: lr.signedIn ? "signed in" : "API key"
                tint: Theme.success
            }
            Btn {
                visible: !lr.signedIn && !lr.busy
                variant: "primary"
                text: "Sign in"
                enabled: tab.boxes.signingIn === ""
                onClicked: tab.boxes.signIn(lr.engine)
            }
            Btn {
                visible: lr.busy
                text: "Cancel"
                busyIndicator: true
                onClicked: tab.boxes.cancelSignIn()
            }
            Btn {
                visible: lr.signedIn
                variant: "ghost"
                text: "Sign out"
                onClicked: tab.boxes.signOut(lr.engine)
            }
            Btn {
                visible: lr.hasKey
                variant: "ghost"
                text: "Remove key"
                onClicked: lr.saveKey("")
            }
        }
        Text {
            visible: lr.busy
            Layout.fillWidth: true
            text: tab.boxes.signInUrl === ""
                  ? "Opening the sign-in page in your browser…"
                  : "Finish signing in in your browser. If it didn't open: <a href=\"" + tab.boxes.signInUrl + "\">open the sign-in page</a>."
            textFormat: Text.StyledText
            linkColor: Theme.accent
            color: Theme.textSecondary
            font.pixelSize: 12
            wrapMode: Text.Wrap
            onLinkActivated: link => Qt.openUrlExternally(link)
        }
        RowLayout {
            visible: !lr.signedIn && !lr.hasKey && !lr.busy
            Layout.fillWidth: true
            spacing: 8
            Field {
                id: keyField
                Layout.fillWidth: true
                mono: true
                echoMode: TextInput.Password
                placeholderText: lr.keyPlaceholder
                onAccepted: saveBtn.clicked()
            }
            Btn {
                id: saveBtn
                text: "Save key"
                enabled: keyField.text.trim() !== ""
                onClicked: {
                    tab.tokenError = lr.saveKey(keyField.text)
                    if (tab.tokenError === "") keyField.text = ""
                }
            }
        }
    }
    ColumnLayout {
        id: col
        width: tab.width - 12
        spacing: 16

        SectionHeader { Layout.fillWidth: true; text: "Claude" }
        Row2 {
            label: "Claude sign-in"
            hint: "Use your Claude account (the one `claude` is logged in to) or an Anthropic API key (billed per token). Applies to agents started afterwards; both can stay set up."
            Segmented {
                stretch: false
                options: [{ value: "account", label: "Claude account" }, { value: "apikey", label: "API key" }]
                value: (App.settingsRev, String(App.setting("claude/auth", "account")))
                onActivated: (v) => App.setSetting("claude/auth", v)
            }
        }
        Row2 {
            visible: (App.settingsRev, String(App.setting("claude/auth", "account"))) === "apikey"
            label: "Anthropic API key"
            hint: tab.apiKeyError !== "" ? tab.apiKeyError
                  : App.hasClaudeApiKey ? "Saved on this computer. Claude agents use it instead of the account."
                  : "Paste a key from console.anthropic.com. Without one, ANTHROPIC_API_KEY from the environment Orchestrator was started in is used."
            Badge { visible: App.hasClaudeApiKey; text: "saved"; tint: Theme.success }
            Btn { visible: App.hasClaudeApiKey; variant: "ghost"; text: "Remove"; onClicked: App.setClaudeApiKey("") }
            Field {
                visible: !App.hasClaudeApiKey
                implicitWidth: 260
                mono: true
                echoMode: TextInput.Password
                placeholderText: "sk-ant-api03-…"
                onAccepted: saveApiKey.clicked()
                id: apiKeyField
            }
            Btn {
                id: saveApiKey
                visible: !App.hasClaudeApiKey
                variant: "primary"
                text: "Save"
                enabled: apiKeyField.text.trim() !== ""
                onClicked: {
                    tab.apiKeyError = App.setClaudeApiKey(apiKeyField.text)
                    if (tab.apiKeyError === "") apiKeyField.text = ""
                }
            }
        }
        Row2 {
            label: "Claude accounts"
            hint: "More Claude accounts for when one runs out of usage. Add a token from `claude setup-token` (run it while logged in to that account) or an API key; it is saved on this computer, and boxes only ever see a placeholder. \"Default\" is the sign-in above (in boxes: the credential under Claude in boxes below). Orchestrators' workers are spread over the accounts, using up first the one whose limit renews soonest. Each agent stays on its account (its prompt cache is there); a worker that hits the limit, or sits idle past its cache (about an hour), is replaced by a new one rather than resumed."
            Toggle {
                checked: App.claudeAccounts.autoSwitch
                onToggled: App.claudeAccounts.autoSwitch = checked
            }
            Text { text: "Switch at the limit"; color: Theme.textSecondary; font.pixelSize: 12 }
        }
        Repeater {
            model: App.claudeAccounts.accounts
            delegate: RowLayout {
                required property var modelData
                required property int index
                Layout.fillWidth: true
                Layout.leftMargin: 12
                spacing: 8
                Text {
                    text: modelData.name
                    color: Theme.text
                    font.pixelSize: 13
                    elide: Text.ElideRight
                    Layout.maximumWidth: 220
                }
                Badge { visible: modelData.kind !== "default"; text: modelData.kind === "apikey" ? "API key" : "subscription" }
                Badge { visible: modelData.active; text: "in use"; tint: Theme.success }
                Badge {
                    visible: modelData.limited
                    text: "limited until " + Fmt.dateTime(modelData.limitedUntil)
                    tint: Theme.warning
                }
                Text {
                    visible: modelData.fiveHour !== undefined || modelData.sevenDay !== undefined
                    text: (modelData.fiveHour !== undefined ? "5h " + Math.round(modelData.fiveHour * 100) + "%" : "")
                          + (modelData.fiveHour !== undefined && modelData.sevenDay !== undefined ? " · " : "")
                          + (modelData.sevenDay !== undefined ? "week " + Math.round(modelData.sevenDay * 100) + "%" : "")
                    color: Theme.textFaint
                    font.pixelSize: 12
                }
                Item { Layout.fillWidth: true }
                Spinner { visible: modelData.checking; size: 12 }
                IconBtn {
                    visible: App.claudeAccounts.canCheckUsage && !modelData.checking
                    iconName: "refresh"
                    tip: modelData.checkError ? "Couldn't check: " + modelData.checkError : "Check its usage now (one tiny Haiku call)"
                    iconColor: modelData.checkError ? Theme.warning : hovered ? Theme.text : Theme.textMuted
                    onClicked: App.claudeAccounts.checkUsage(modelData.id)
                }
                Btn { visible: modelData.limited; small: true; variant: "ghost"; text: "Not limited"; onClicked: App.claudeAccounts.clearLimit(modelData.id) }
                Btn { visible: !modelData.active; small: true; text: "Use"; onClicked: App.claudeAccounts.use(modelData.id) }
                IconBtn {
                    visible: modelData.kind !== "default"
                    enabled: index > 1
                    iconName: "arrow-up"
                    tip: "Earlier in the order"
                    onClicked: App.claudeAccounts.move(modelData.id, -1)
                }
                Btn { visible: modelData.kind !== "default"; small: true; variant: "ghost"; text: "Remove"; onClicked: App.claudeAccounts.remove(modelData.id) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            spacing: 8
            Field {
                id: accountName
                implicitWidth: 160
                placeholderText: "Name (e.g. Work)"
            }
            Field {
                id: accountToken
                Layout.fillWidth: true
                mono: true
                echoMode: TextInput.Password
                placeholderText: "Paste Claude setup-token or Anthropic API key"
                onAccepted: addAccount.clicked()
            }
            Btn {
                id: addAccount
                variant: "primary"
                text: "Add account"
                enabled: accountToken.text.trim() !== ""
                onClicked: {
                    tab.accountError = App.claudeAccounts.add(accountName.text, accountToken.text)
                    if (tab.accountError === "") { accountToken.text = ""; accountName.text = "" }
                }
            }
        }
        Text {
            visible: tab.accountError !== ""
            Layout.leftMargin: 12
            text: tab.accountError
            color: Theme.danger
            font.pixelSize: 12
        }
        // ---- Claude Code and the account ---------------------------------------------
        SectionHeader { Layout.fillWidth: true; text: "Claude in boxes" }
        Row2 {
            visible: tab.boxes.enabled
            label: "Claude Code for boxes"
            hint: tab.boxes.claudeCode === "yes" ? "Installed (basebox software claude-code); boxes run it from there."
                : tab.boxes.claudeCode === "installing" ? "Installing…"
                : "Boxes need Claude Code installed as basebox software. Installing downloads Claude's installer (outside any box)."
                  + (tab.installNote !== "" ? "\n" + tab.installNote : "")
            Badge {
                visible: tab.boxes.claudeCode === "yes"
                text: "installed"
                tint: Theme.success
            }
            Btn {
                visible: tab.boxes.claudeCode !== "yes"
                iconName: "arrow-down"
                text: "Install"
                busyIndicator: tab.boxes.claudeCode === "installing"
                enabled: tab.boxes.claudeCode !== "installing"
                onClicked: { tab.installNote = ""; tab.boxes.installClaudeCode() }
            }
        }
        Row2 {
            label: "Claude account"
            hint: tab.boxes.hasClaudeAccount
                  ? "A token from `claude setup-token` is saved on this computer. Boxes only ever see a placeholder; Orchestrator adds the credential to their requests."
                  : "Paste a token from `claude setup-token` to use your Claude subscription in boxes."
            Badge {
                visible: tab.boxes.hasClaudeAccount
                text: tab.boxes.claudeAuth === "account" ? "in use" : "saved"
                tint: tab.boxes.claudeAuth === "account" ? Theme.success : Theme.textMuted
            }
            Btn {
                visible: tab.boxes.hasClaudeAccount
                variant: "ghost"
                text: "Remove"
                onClicked: tab.boxes.removeClaudeCredential("account")
            }
        }
        Row2 {
            label: "Anthropic API key"
            hint: tab.boxes.hasSavedClaudeKey ? "Saved on this computer for boxes; they only ever see a placeholder."
                : tab.boxes.hasClaudeKey ? "Using the key saved for local agents (Claude sign-in above) or ANTHROPIC_API_KEY from the host environment."
                : "Paste a key from console.anthropic.com, or set ANTHROPIC_API_KEY in the host environment before starting Orchestrator."
            Badge {
                visible: tab.boxes.hasClaudeKey
                text: tab.boxes.claudeAuth === "apikey" ? "in use" : "available"
                tint: tab.boxes.claudeAuth === "apikey" ? Theme.success : Theme.textMuted
            }
            Btn {
                visible: tab.boxes.hasSavedClaudeKey
                variant: "ghost"
                text: "Remove"
                onClicked: tab.boxes.removeClaudeCredential("apikey")
            }
        }
        Row2 {
            visible: tab.boxes.hasClaudeAccount && tab.boxes.hasClaudeKey
            label: "Boxes use"
            hint: "Switches running agents too. Also in the sidebar, next to the usage."
            Segmented {
                stretch: false
                options: [{ value: "account", label: "Account" }, { value: "apikey", label: "API key" }]
                value: tab.boxes.claudeAuth
                onActivated: (v) => App.setSetting("boxes/claudeAuth", v)
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Field {
                id: tokenField
                Layout.fillWidth: true
                mono: true
                echoMode: TextInput.Password
                placeholderText: "Paste Claude setup-token or Anthropic API key"
                onAccepted: saveToken.clicked()
            }
            Btn {
                id: saveToken
                variant: "primary"
                text: "Save"
                enabled: tokenField.text.trim() !== ""
                onClicked: {
                    tab.tokenError = tab.boxes.setClaudeToken(tokenField.text)
                    if (tab.tokenError === "") tokenField.text = ""
                }
            }
        }
        // ---- Codex and Cursor: one sign-in on this computer, used by every box -----------
        SectionHeader { visible: tab.boxes.enabled; Layout.fillWidth: true; text: "Codex and Cursor in boxes" }
        LoginRows {
            engine: "codex"
            label: "Codex (OpenAI account)"
            signedIn: tab.boxes.codexSignedIn
            hasKey: tab.boxes.hasOpenaiKey
            accountHint: "Sign in with your ChatGPT account"
            keyPlaceholder: "OpenAI API key (platform.openai.com/api-keys)"
            softwareNote: " Codex must be installed for boxes: basebox software install codex."
            saveKey: k => tab.boxes.setOpenaiKey(k)
        }
        LoginRows {
            engine: "cursor"
            label: "Cursor Agent (Cursor account)"
            signedIn: tab.boxes.cursorSignedIn
            hasKey: tab.boxes.hasCursorKey
            accountHint: "Sign in with your Cursor account"
            keyPlaceholder: "Cursor API key (cursor.com/dashboard → Integrations)"
            saveKey: k => tab.boxes.setCursorKey(k)
        }
        Text {
            visible: tab.boxes.signInError !== ""
            Layout.fillWidth: true
            text: tab.boxes.signInError
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
        Text {
            visible: tab.tokenError !== ""
            Layout.fillWidth: true
            text: tab.tokenError
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }

    }
}
