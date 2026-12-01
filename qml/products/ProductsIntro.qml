pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Empty state for the Products page: a small dispatch diagram (backend → web / iOS / Android).
Flickable {
    id: intro
    signal newRequested()

    clip: true
    contentHeight: col.implicitHeight + 64
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    PlatformTile { id: pt; visible: false }

    ColumnLayout {
        id: col
        width: Math.min(620, intro.width - 64)
        x: (intro.width - width) / 2
        y: Math.max(32, (intro.height - implicitHeight) / 2 - 20)
        spacing: 0

        // diagram
        Item {
            id: diagram
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 420
            Layout.preferredHeight: 170
            readonly property var targets: [
                { p: "web", name: "web", y: 8 },
                { p: "ios", name: "ios-app", y: 64 },
                { p: "android", name: "android-app", y: 120 }
            ]
            Canvas {
                anchors.fill: parent
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.lineWidth = 1.5
                    ctx.setLineDash([4, 4])
                    for (const t of diagram.targets) {
                        const sx = 150, sy = 85, ex = 262, ey = t.y + 21
                        const g = ctx.createLinearGradient(sx, 0, ex, 0)
                        g.addColorStop(0, Qt.rgba(0.95, 0.71, 0.27, 0.7))
                        g.addColorStop(1, Qt.rgba(0.25, 0.81, 0.56, 0.7))
                        ctx.strokeStyle = g
                        ctx.beginPath()
                        ctx.moveTo(sx, sy)
                        ctx.bezierCurveTo(sx + 60, sy, ex - 60, ey, ex, ey)
                        ctx.stroke()
                    }
                }
            }
            // source
            Rectangle {
                x: 10
                y: 64
                width: 140
                height: 42
                radius: Theme.r3
                color: Theme.surfaceRaised
                border.color: Theme.alpha("#f2b544", 0.45)
                Row {
                    anchors.centerIn: parent
                    spacing: 8
                    PlatformTile { platform: "backend"; size: 24; anchors.verticalCenter: parent.verticalCenter }
                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        Text { text: "backend"; color: Theme.text; font.pixelSize: 12; font.weight: Font.DemiBold }
                        Text { text: "changed the API"; color: Theme.textFaint; font.pixelSize: 10 }
                    }
                }
            }
            Repeater {
                model: diagram.targets
                delegate: Rectangle {
                    id: tg
                    required property var modelData
                    x: 262
                    y: modelData.y
                    width: 150
                    height: 42
                    radius: Theme.r3
                    color: Theme.surface
                    border.color: Theme.alpha(Theme.success, 0.35)
                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8
                        PlatformTile { platform: tg.modelData.p; size: 24; anchors.verticalCenter: parent.verticalCenter }
                        Column {
                            anchors.verticalCenter: parent.verticalCenter
                            Text { text: tg.modelData.name; color: Theme.text; font.pixelSize: 12; font.weight: Font.DemiBold }
                            Text { text: "port proposed"; color: Theme.success; font.pixelSize: 10 }
                        }
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 18
            horizontalAlignment: Text.AlignHCenter
            text: "Keep every platform in step"
            color: Theme.text
            font.pixelSize: 20
            font.weight: Font.DemiBold
            font.letterSpacing: -0.3
        }
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 8
            horizontalAlignment: Text.AlignHCenter
            text: "Group the codebases of one product — website, backend, iOS and Android apps, even separate repos. Agents working in one of them learn about the others, and after a change that affects them they propose porting it."
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: 22
            implicitHeight: steps.implicitHeight
            radius: Theme.r4
            color: Theme.surface
            border.color: Theme.border
            Column {
                id: steps
                width: parent.width
                Repeater {
                    model: [
                        { icon: "blocks", tint: Theme.success, title: "Describe the product",
                          body: "A folder per subproject with its platform and a line about its stack, plus which engine and model port changes." },
                        { icon: "split", tint: "#f2b544", title: "Dispatch a change",
                          body: "An agent calls dispatch_change after an API, behaviour or UI change — or you click “Dispatch” in its header." },
                        { icon: "shield-check", tint: Theme.info, title: "Approve the ports",
                          body: "One worker per target waits in the spawn queue for your OK. Reports flow back to the agent that dispatched." }
                    ]
                    delegate: Item {
                        id: st
                        required property var modelData
                        required property int index
                        width: steps.width
                        height: stRow.implicitHeight + 24
                        Rectangle {
                            visible: st.index > 0
                            x: 14
                            width: parent.width - 28
                            height: 1
                            color: Theme.borderSoft
                        }
                        RowLayout {
                            id: stRow
                            x: 14
                            y: 12
                            width: parent.width - 28
                            spacing: 12
                            Rectangle {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 28
                                Layout.preferredHeight: 28
                                radius: Theme.rad(8)
                                color: Theme.alpha(st.modelData.tint, 0.12)
                                border.color: Theme.alpha(st.modelData.tint, 0.25)
                                Icon { anchors.centerIn: parent; name: st.modelData.icon; size: 14; color: st.modelData.tint }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: st.modelData.title; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                                Text {
                                    Layout.fillWidth: true
                                    text: st.modelData.body
                                    color: Theme.textMuted
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
            }
        }

        Btn {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 22
            variant: "primary"
            iconName: "plus"
            text: "New product"
            onClicked: intro.newRequested()
        }
    }
}
