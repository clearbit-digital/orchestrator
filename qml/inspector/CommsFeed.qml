import QtQuick
import QtQuick.Controls
import Orchestrator

// Comms feed (optionally filtered to a set of agents). Newest at the bottom.
ListView {
    id: feed
    property var filterIds: []
    property bool filterEnabled: true
    property bool compact: false             // tight rows, collapsed to a one-line preview until clicked (open questions stay open)
    property var expandedIds: ({})
    function toggle(id) {
        const e = Object.assign({}, expandedIds)
        e[id] = !e[id]
        expandedIds = e
    }
    property string emptyText: "No messages yet. Agents talk to each other here — questions, replies and hand-offs."
    readonly property int openQuestions: proxy.openQuestions

    clip: true
    spacing: compact ? 1 : 2
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}
    model: CommsFilterModel {
        id: proxy
        source: App.comms
        agentIds: feed.filterIds
        filterEnabled: feed.filterEnabled
    }
    delegate: CommsItem {
        feedModel: proxy
        feedView: feed
        compact: feed.compact
    }
    onCountChanged: Qt.callLater(positionViewAtEnd)
    Component.onCompleted: Qt.callLater(positionViewAtEnd)

    Column {
        visible: feed.count === 0
        anchors.centerIn: parent
        width: parent.width - 48
        spacing: 8
        Icon { anchors.horizontalCenter: parent.horizontalCenter; name: "radio"; size: 22; color: Theme.textFaint }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: feed.emptyText
            color: Theme.textFaint
            font.pixelSize: 12
            wrapMode: Text.Wrap
        }
    }
}
