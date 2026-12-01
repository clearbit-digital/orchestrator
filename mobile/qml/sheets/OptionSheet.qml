import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Pick one value: options = [{ value, label, hint, icon, color }]; calls data.onPicked(value).
Sheet {
    id: s
    property var data: ({})
    property var options: []
    property string value

    Repeater {
        model: s.options
        SheetOption {
            required property var modelData
            icon: modelData.icon || ""
            iconColor: modelData.color || Theme.textMuted
            text: modelData.label
            hint: modelData.hint || ""
            trailing: modelData.trailing || ""
            selected: modelData.value === s.value
            onClicked: {
                if (s.data.onPicked) s.data.onPicked(modelData.value)
                s.close()
            }
        }
    }
}
