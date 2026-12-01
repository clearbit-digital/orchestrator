import QtQuick
import QtQuick.Controls
import Orchestrator

// Dev-only preview of the interactive transcript cards (`--view cards`), since
// the demo data has no AskUserQuestion / ExitPlanMode items. Buttons call into
// the current (demo) agent, which ignores unknown request ids.
Rectangle {
    color: Theme.bg
    Flickable {
        anchors.fill: parent
        contentHeight: col.implicitHeight + 64
        ScrollBar.vertical: AppScrollBar {}
        Column {
            id: col
            x: Math.max(24, (parent.width - 760) / 2)
            y: 32
            width: Math.min(760, parent.width - 48)
            spacing: 20
            QuestionCard {
                width: parent.width
                agent: App.currentAgent
                requestId: "preview-q"
                questions: [
                    { question: "Which OAuth providers should the login screen offer first?", header: "Providers", multiSelect: true,
                      options: [ { label: "GitHub", description: "Most of our users sign up with GitHub" },
                                 { label: "Google", description: "Workspace accounts for enterprise customers" },
                                 { label: "GitLab", description: "" } ] },
                    { question: "Where should refresh tokens live in the browser?", header: "Storage", multiSelect: false,
                      options: [ { label: "httpOnly cookie", description: "Not readable from JS; needs CSRF protection" },
                                 { label: "Memory only", description: "Lost on reload; silent refresh on startup" } ] }
                ]
                Component.onCompleted: { toggle(0, "GitHub", true); toggle(1, "httpOnly cookie", false) }
            }
            QuestionCard {
                width: parent.width
                agent: App.currentAgent
                requestId: "preview-q2"
                permissionState: "allowed"
                questions: [ { question: "Where should refresh tokens live in the browser?", header: "Storage", options: [] } ]
                answers: ({ "Where should refresh tokens live in the browser?": "httpOnly cookie" })
            }
            // long free-text answers must wrap inside the card
            QuestionCard {
                width: parent.width
                agent: App.currentAgent
                requestId: "preview-q3"
                questions: [ { question: "Anything else the login screen should handle?", header: "Extras", options: [ { label: "No", description: "" } ] } ]
                others: ({ 0: "Yes: remember the last provider per device, show a clear error when the user denies consent on the provider's page, fall back to the password form when both providers are down, and keep the deep link the user came from so they land back on it after signing in" })
            }
            QuestionCard {
                width: parent.width
                agent: App.currentAgent
                requestId: "preview-q4"
                permissionState: "allowed"
                questions: [ { question: "Anything else the login screen should handle?", header: "Extras", options: [] } ]
                answers: ({ "Anything else the login screen should handle?": "Yes: remember the last provider per device, show a clear error when the user denies consent on the provider's page, fall back to the password form when both providers are down, and keep the deep link the user came from so they land back on it after signing in" })
            }
            PlanCard {
                width: parent.width
                agent: App.currentAgent
                requestId: "preview-plan"
                plan: "## OAuth migration plan\n\n1. Add `SessionToken` to `shared/auth.ts`\n2. Implement `/auth/:provider/callback` with **refresh-token rotation**\n3. Replace the password form with `<ProviderButtons>` and PKCE\n4. Run the e2e suite\n\n```ts\nexport interface SessionToken {\n  accessToken: string;\n  refreshToken: string;\n  expiresAt: number;\n}\n```\n\n> Rollback: keep the cookie session path behind a flag for one release."
            }
        }
    }
}
