import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// What agents may change in the app without asking (the desktop's Settings → Approvals).
SubPage {
    id: page
    title: "Approvals"
    subtitle: "What agents may change without asking"

    Repeater {
        model: Store.approvalPolicies
        Card {
            id: card
            required property var modelData
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s4
            Layout.rightMargin: Theme.s4
            Layout.topMargin: Theme.s3
            implicitHeight: col.implicitHeight + 2 * Theme.s4

            ColumnLayout {
                id: col
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.s2
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Text {
                        Layout.fillWidth: true
                        text: card.modelData.label
                        color: Theme.text
                        font.pixelSize: Theme.fsBody
                        font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                    }
                    Badge { visible: card.modelData.policy !== card.modelData.defaultPolicy; text: "changed" }
                }
                Text {
                    Layout.fillWidth: true
                    visible: (card.modelData.description || "") !== ""
                    text: card.modelData.description || ""
                    color: Theme.textMuted
                    font.pixelSize: Theme.fsSmall
                    wrapMode: Text.Wrap
                }
                Segmented {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.s2
                    value: card.modelData.policy
                    model: [{ value: "ask", label: "Ask" },
                            { value: "allow", label: "Allow", color: Theme.success },
                            { value: "deny", label: "Never", color: Theme.danger }]
                    onPicked: (v) => Store.setApprovalPolicy(card.modelData.id, v)
                }
            }
        }
    }
}
