pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Products: groups of related subprojects (web, backend, iOS, Android, …) that agents keep in
// step with smart dispatch. Card grid + ProductEditor; explainer when empty.
//   ProductsPage {}
Rectangle {
    id: page
    color: Theme.paneBg

    signal closeRequested()
    property bool showClose: false

    readonly property var all: App.workspace.products
    property int agentsRev: 0
    property var pendingDelete: null
    readonly property alias editor: editor

    function newProduct() { editor.openNew() }
    function editProduct(id) { editor.openEdit(id) }

    Connections {
        target: App.agents
        function onCountChanged() { page.agentsRev++ }
    }

    ProductEditor { id: editor }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete product?"
        message: "<b>" + Ui.escapeHtml(page.pendingDelete ? page.pendingDelete.name : "") + "</b> is removed. Its folders are not touched — agents just stop seeing them as siblings."
        confirmText: "Delete product"
        confirmIcon: "trash"
        onConfirmed: {
            close()
            if (page.pendingDelete) {
                App.workspace.deleteProduct(page.pendingDelete.id)
                Store.toast("Product deleted", page.pendingDelete.name, "", "info")
            }
            page.pendingDelete = null
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- page header -------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 67
            Layout.leftMargin: 20
            Layout.rightMargin: 14
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                radius: Theme.rad(9)
                color: Theme.alpha(Theme.success, 0.14)
                border.color: Theme.alpha(Theme.success, 0.3)
                Icon { anchors.centerIn: parent; name: "blocks"; size: 17; color: Theme.success }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Products"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: "Related codebases that move together — a change in one can be dispatched to its siblings"
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Btn {
                variant: "primary"
                iconName: "plus"
                text: "New product"
                onClicked: page.newProduct()
            }
            IconBtn {
                visible: page.showClose
                iconName: "x"
                tip: "Close"
                onClicked: page.closeRequested()
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Flickable {
                id: grid
                anchors.fill: parent
                visible: page.all.length > 0
                clip: true
                contentHeight: gridCol.implicitHeight + 48
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                ColumnLayout {
                    id: gridCol
                    x: 24
                    y: 22
                    width: grid.width - 48
                    spacing: 16
                    GridLayout {
                        Layout.fillWidth: true
                        columns: Math.max(1, Math.floor((gridCol.width + 16) / 440))
                        columnSpacing: 16
                        rowSpacing: 16
                        Repeater {
                            model: page.all
                            delegate: ProductCard {
                                required property var modelData
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1
                                Layout.alignment: Qt.AlignTop
                                product: modelData
                                agentsRev: page.agentsRev
                                onEditRequested: page.editProduct(modelData.id)
                                onDeleteRequested: { page.pendingDelete = modelData; deleteDialog.open() }
                            }
                        }
                    }
                    // how dispatch works (compact)
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: howRow.implicitHeight + 24
                        radius: Theme.r4
                        color: "transparent"
                        border.color: Theme.border
                        RowLayout {
                            id: howRow
                            x: 16
                            y: 12
                            width: parent.width - 32
                            spacing: 12
                            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 2; name: "split"; size: 15; color: Theme.success }
                            Text {
                                Layout.fillWidth: true
                                textFormat: Text.StyledText
                                text: "<b>Smart dispatch.</b> Agents working inside a subproject know its siblings. After a change that affects them — an API "
                                      + "contract, shared behaviour, a UI change — they propose porting it with <font face=\"" + Theme.fontMono + "\">dispatch_change</font>, "
                                      + "or you can from the agent's header. Each port is a worker you approve in the spawn queue; reports flow back to the agent."
                                color: Theme.textMuted
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                lineHeight: 1.2
                            }
                        }
                    }
                }
            }

            ProductsIntro {
                anchors.fill: parent
                visible: page.all.length === 0
                onNewRequested: page.newProduct()
            }
        }
    }
}
