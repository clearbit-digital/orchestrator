import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Sidebar header: the current project (name, branch, attention) with a switcher popup
// and the project's context menu on "⋯" / right-click.
Item {
    id: sw
    implicitHeight: 48

    readonly property bool all: Store.allProjects
    readonly property var proj: Store.workspaceProject(Store.currentProject)
    readonly property string branch: proj && proj.branch ? proj.branch : ""
    readonly property int attentionHere: Store.attention[Store.currentProject] || 0
    readonly property int otherAttention: Store.otherProjectsNeedingYou.length
    readonly property int totalAgents: Store.orderedAgents.length

    function openPopup() {
        if (popup.opened) popup.close()
        else popup.open()
    }

    ProjectSwitcherPopup {
        id: popup
        y: sw.height + 4
        x: 0
    }

    ProjectContextMenu {
        id: projMenu
        projectPath: Store.currentProject
        project: sw.proj
        onNewAgentRequested: (p) => Store.requestNewAgent(p)
        onEditContextRequested: (p) => Store.projectContextRequested(p)
        onWorkflowBuilderRequested: (p) => Store.draftWorkflow(p)
        onOverviewRequested: (p) => Store.openProject(p)
    }

    RowLayout {
        anchors.fill: parent
        spacing: 2

        MouseArea {
            id: btn
            Layout.fillWidth: true
            Layout.fillHeight: true
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.PointingHandCursor
            onClicked: (m) => {
                if (m.button === Qt.RightButton && !sw.all && Store.currentProject !== "") projMenu.popup()
                else sw.openPopup()
            }

            Rectangle {
                anchors.fill: parent
                radius: Theme.r3
                color: popup.opened ? Theme.surfaceActive : btn.containsMouse ? Theme.surfaceHover : Theme.surface
                border.color: popup.opened ? Theme.borderStrong : Theme.border
                Behavior on color { ColorAnimation { duration: Theme.durFast } }
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 9
                anchors.rightMargin: 8
                spacing: 9

                ProjectTile {
                    name: Store.currentProjectName
                    iconName: sw.all ? "layers" : ""
                    size: 28
                    Rectangle {
                        // attention dot for the current project
                        visible: !sw.all && sw.attentionHere > 0
                        width: 10; height: 10; radius: Theme.rad(5)
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: -3
                        color: Theme.warning
                        border.color: Theme.bgSidebar
                        border.width: 2
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Text {
                        Layout.fillWidth: true
                        text: sw.all ? "All projects" : Store.currentProjectName
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Icon {
                            visible: !sw.all && sw.branch !== ""
                            name: "git-branch"
                            size: 11
                            color: Theme.textFaint
                        }
                        Text {
                            Layout.fillWidth: true
                            text: sw.all ? Fmt.plural(Store.projects.length, "project") + " · " + Fmt.plural(sw.totalAgents, "agent")
                                 : sw.branch !== "" ? sw.branch
                                 : Store.currentProject !== "" ? App.shortenPath(Store.currentProject) : "Choose a project"
                            color: Theme.textFaint
                            font.pixelSize: 11
                            font.family: !sw.all && Store.currentProject !== "" ? Theme.fontMono : Theme.fontSans
                            elide: sw.branch !== "" ? Text.ElideRight : Text.ElideMiddle
                        }
                    }
                }
                CountBadge {
                    count: sw.otherAttention
                    tint: Theme.warning
                    iconName: "shield-alert"
                    Tip {
                        visible: parent.visible && btn.containsMouse
                        text: Fmt.plural(sw.otherAttention, "other project") + " need" + (sw.otherAttention === 1 ? "s" : "") + " you"
                    }
                }
                Icon {
                    name: "chevrons-up-down"
                    size: 14
                    color: btn.containsMouse ? Theme.textSecondary : Theme.textFaint
                }
            }
        }

        IconBtn {
            visible: !sw.all && Store.currentProject !== ""
            Layout.alignment: Qt.AlignVCenter
            boxSize: 26
            iconName: "more"
            tip: "Project actions"
            onClicked: projMenu.popup(this, 0, height + 4)
        }
    }
}
