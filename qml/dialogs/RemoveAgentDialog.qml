import QtQuick
import QtQuick.Layouts
import Orchestrator

ModalDialog {
    id: dlg
    property var targets: []
    readonly property var agent: targets.length > 0 ? targets[0] : null
    readonly property bool multi: targets.length > 1
    // Workers that go with a selected orchestrator but weren't picked themselves.
    // (No Array.flatMap: Qt's JS engine doesn't have it.)
    readonly property var workers: {
        App.agents.count // re-evaluate as agents come and go
        const out = []
        for (const t of targets) {
            const kids = App.agents.childrenOf(t.id)
            for (let i = 0; i < kids.length; ++i)
                if (targets.indexOf(kids[i]) < 0 && out.indexOf(kids[i]) < 0)
                    out.push(kids[i])
        }
        return out
    }
    property bool withChildren: true

    title: multi ? "Remove " + targets.length + " agents?" : agent ? "Remove " + agent.name + "?" : ""
    subtitle: (multi ? "The sessions are" : "The session is") + " stopped and removed from Orchestrator. "
              + (multi ? "Their transcripts" : "Its transcript") + " on disk " + (multi ? "are" : "is") + " kept, so you can resume "
              + (multi ? "them" : "it") + " later from Grab → Recent."
    iconName: "trash"
    iconTint: Theme.danger
    width: 480

    function openFor(a) { openForMany([a]) }
    function openForMany(list) {
        targets = list.filter(a => a)
        if (targets.length === 0) return
        withChildren = true
        open()
    }

    Rectangle {
        visible: !dlg.multi
        Layout.fillWidth: true
        implicitHeight: 52
        radius: Theme.r4
        color: Theme.surfaceRaised
        border.color: Theme.border
        RowLayout {
            anchors.fill: parent
            anchors.margins: 12
            spacing: 10
            EngineMark { engine: dlg.agent ? dlg.agent.engine : "claude"; role: dlg.agent ? dlg.agent.role : ""; size: 28 }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text { Layout.fillWidth: true; elide: Text.ElideRight; text: dlg.agent ? dlg.agent.name : ""; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                Text {
                    Layout.fillWidth: true
                    text: dlg.agent ? Theme.roleLabel(dlg.agent.role) + " · " + App.shortenPath(dlg.agent.cwd) : ""
                    color: Theme.textFaint
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            StatusDot { status: dlg.agent ? dlg.agent.status : "stopped" }
        }
    }

    ColumnLayout {
        visible: dlg.multi
        Layout.fillWidth: true
        spacing: 4
        Repeater {
            model: dlg.targets.slice(0, 6)
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 8
                EngineMark { engine: modelData.engine; role: modelData.role; size: 20 }
                Text { Layout.fillWidth: true; text: modelData.name; color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight }
                StatusDot { status: modelData.status }
            }
        }
        Text {
            visible: dlg.targets.length > 6
            text: "and " + (dlg.targets.length - 6) + " more"
            color: Theme.textFaint
            font.pixelSize: 12
        }
    }

    RowLayout {
        visible: dlg.workers.length > 0
        Layout.fillWidth: true
        spacing: 10
        Toggle {
            checked: dlg.withChildren
            onToggled: dlg.withChildren = checked
        }
        Text {
            Layout.fillWidth: true
            text: "Also stop and remove its " + Fmt.plural(dlg.workers.length, "worker") + " (" + dlg.workers.map(c => c.name).join(", ") + ")"
            color: Theme.textSecondary
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
    }

    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "danger"
            iconName: "trash"
            text: dlg.multi ? "Remove " + dlg.targets.length : "Remove"
            onClicked: {
                const list = dlg.targets
                const withChildren = dlg.withChildren
                dlg.close()
                for (const a of list) App.removeAgent(a.id, withChildren)
                Store.toast(list.length > 1 ? "Removed " + list.length + " agents" : "Removed " + list[0].name, "", "", "info")
            }
        }
    ]
}
