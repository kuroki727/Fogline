import QtQuick
import QtQuick.Controls

TextField {
    id: control
    required property var colors
    selectByMouse: true
    implicitHeight: 40
    leftPadding: 10
    rightPadding: 10
    color: colors.text
    placeholderTextColor: colors.textMuted
    selectionColor: colors.accent
    selectedTextColor: colors.accentForeground
    background: Rectangle {
        radius: 4
        color: control.colors.background
        border.width: 1
        border.color: control.activeFocus ? control.colors.borderFocused : control.colors.border
    }
}
