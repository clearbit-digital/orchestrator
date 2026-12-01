pragma ComponentBehavior: Bound
import QtQuick
import Orchestrator

// Stacked progress bar for a backlog: done · running (pulsing) · failed · skipped over the total.
//   BacklogProgress { counts: backlog.counts; total: backlog.total }
Item {
    id: bar
    property var counts: ({})
    property int total: 0
    property int barHeight: 6
    readonly property int done: counts.done || 0
    readonly property int running: counts.running || 0
    readonly property int failed: counts.failed || 0
    readonly property int skipped: counts.skipped || 0
    readonly property real fraction: total > 0 ? done / total : 0
    readonly property var segments: {
        const all = [
            { n: done, c: Theme.success, live: false },
            { n: running, c: Theme.busy, live: true },
            { n: failed, c: Theme.danger, live: false },
            { n: skipped, c: Theme.textFaint, live: false }
        ].filter(s => s.n > 0)
        const filled = done + running + failed + skipped
        for (let i = 0; i < all.length; ++i) {
            all[i].first = i === 0
            all[i].last = i === all.length - 1 && filled >= total
        }
        return all
    }

    implicitWidth: 120
    implicitHeight: barHeight

    Rectangle {
        id: track
        anchors.fill: parent
        radius: Theme.rad(height / 2)
        color: Theme.surfaceActive

        Row {
            height: parent.height
            Repeater {
                model: bar.segments
                delegate: Item {
                    id: seg
                    required property var modelData
                    property AmbientUse _clock: AmbientUse { active: seg.modelData.live === true && bar.visible }
                    opacity: _clock.active ? 1 - 0.55 * Ambient.wave(1.5) : 1
                    width: bar.total > 0 ? Math.max(track.height, track.width * modelData.n / bar.total) : 0
                    height: track.height
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.rad(seg.modelData.first || seg.modelData.last ? height / 2 : 0)
                        color: seg.modelData.c
                    }
                    // square off the inner end of a segment that is rounded on one side only
                    Rectangle {
                        visible: seg.modelData.first !== seg.modelData.last
                        x: seg.modelData.first ? parent.width / 2 : 0
                        width: parent.width / 2
                        height: parent.height
                        color: seg.modelData.c
                    }
                }
            }
        }
    }
}
