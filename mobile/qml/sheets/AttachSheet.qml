import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// "+" in the composer: images, files, slash commands.
Sheet {
    id: s
    property var data: ({})
    title: "Add to message"

    function ins(t) { s.close(); if (s.data.insert) s.data.insert(t) }

    // The pickers belong to the composer (this sheet is destroyed when it closes).
    SheetOption { icon: "camera"; text: "Photo or screenshot"; hint: "From the gallery"; onClicked: { s.close(); if (s.data.pickImage) s.data.pickImage() } }
    SheetOption { icon: "file-plus"; text: "File from the phone"; onClicked: { s.close(); if (s.data.pickFile) s.data.pickFile() } }
    SheetOption { icon: "file-text"; text: "File from the project"; hint: "Mentions it with @"; onClicked: s.ins("@") }
    SectionLabel { Layout.fillWidth: true; Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6; text: "Commands" }
    SheetOption { icon: "hash"; text: "/compact"; hint: "Clear history but keep a summary in context"; onClicked: s.ins("/compact ") }
    SheetOption { icon: "hash"; text: "/context"; hint: "Show current context usage"; onClicked: s.ins("/context ") }
    SheetOption { icon: "hash"; text: "/review"; hint: "Review a pull request"; onClicked: s.ins("/review ") }
    SheetOption { icon: "hash"; text: "/security-review"; hint: "Security review of pending changes"; onClicked: s.ins("/security-review ") }
}
