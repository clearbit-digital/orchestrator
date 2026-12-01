import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// The computer's workflows, experts and products, to read on the phone. Tap an entry to expand it.
// Editing and running them stays on the desktop.
SubPage {
    id: page
    property string kind: "workflows"      // workflows | experts | products
    readonly property var meta: ({
        workflows: { title: "Workflows", icon: "workflow", color: "#e879c6", one: "workflow",
                     empty: "Workflows tell an orchestrator how to split work. Create them on the computer." },
        experts: { title: "Experts", icon: "graduation-cap", color: Theme.cmd, one: "expert",
                   empty: "Experts bundle a preprompt and skills for an agent. Create them on the computer." },
        products: { title: "Products", icon: "package", color: Theme.cc, one: "product",
                    empty: "Products group the projects that make up one thing, such as a website, a backend and an app." }
    })[kind]
    readonly property var items: (Store.rev, kind === "workflows" ? Store.workflows : kind === "experts" ? Store.experts : Store.products)
    property string expanded: ""

    title: meta.title
    subtitle: Fmt.plural(items.length, meta.one)

    EmptyState {
        visible: page.items.length === 0
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6 * 2
        Layout.rightMargin: Theme.s6 * 2
        Layout.topMargin: 100
        icon: page.meta.icon
        iconColor: page.meta.color
        title: "No " + page.meta.title.toLowerCase() + " yet"
        body: page.meta.empty
    }

    Repeater {
        model: page.items
        Card {
            id: card
            required property var modelData
            readonly property bool open: page.expanded === modelData.id
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s4
            Layout.rightMargin: Theme.s4
            Layout.topMargin: Theme.s3
            implicitHeight: ccol.implicitHeight + 2 * Theme.s4

            Pressable { anchors.fill: parent; radius: parent.radius; onClicked: page.expanded = card.open ? "" : card.modelData.id }
            ColumnLayout {
                id: ccol
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.s2
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s3
                    Rectangle {
                        implicitWidth: 36; implicitHeight: 36; radius: 11
                        color: Theme.alpha(page.meta.color, 0.14)
                        Icon { anchors.centerIn: parent; name: page.meta.icon; size: 18; color: page.meta.color }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.name
                            color: Theme.text
                            font.pixelSize: Theme.fsBody
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: !!card.modelData.description
                            text: card.modelData.description || ""
                            color: Theme.textMuted
                            font.pixelSize: Theme.fsSmall
                            wrapMode: Text.Wrap
                            maximumLineCount: card.open ? 99 : 2
                            elide: Text.ElideRight
                        }
                    }
                    Icon { name: card.open ? "chevron-up" : "chevron-down"; size: 18; color: Theme.textFaint }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Chip { visible: page.kind === "workflows" && card.modelData.builtin === true; icon: "shield-check"; text: "Built in" }
                    Repeater {
                        model: page.kind === "experts" && card.open ? (card.modelData.skills || []) : []
                        Chip { required property string modelData; icon: "puzzle"; text: modelData }
                    }
                    Chip {
                        visible: page.kind === "experts" && !card.open && (card.modelData.skills || []).length > 0
                        icon: "puzzle"
                        text: Fmt.plural((card.modelData.skills || []).length, "skill")
                    }
                    Chip {
                        visible: page.kind === "products"
                        icon: "folder"
                        text: Fmt.plural((card.modelData.subprojects || []).length, "project")
                    }
                }

                // workflow: the instructions the orchestrator follows
                Text {
                    Layout.fillWidth: true
                    visible: card.open && page.kind === "workflows" && !!card.modelData.body
                    text: Fmt.markdown(card.modelData.body || "")
                    textFormat: Text.RichText
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fsLabel
                    wrapMode: Text.Wrap
                }
                // expert: the prompt is on the server (expert(id)); the list only carries the summary
                // product: where each part lives
                Repeater {
                    model: card.open && page.kind === "products" ? (card.modelData.subprojects || []) : []
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.s2
                        Icon { name: modelData.platform === "android" || modelData.platform === "ios" ? "smartphone" : "monitor"; size: 16; color: Theme.textMuted }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.name + "  ·  " + Store.shortPath(modelData.path)
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fsSmall
                            elide: Text.ElideMiddle
                        }
                    }
                }
            }
        }
    }
}
