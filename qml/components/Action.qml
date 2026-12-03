import QtQuick
import QtQuick.Controls

Button {
    id: control
    required property var colors
    property bool primary: false
    property bool animated: true
    implicitHeight: 40
    leftPadding: 14
    rightPadding: 14
    opacity: enabled ? 1 : 0.55
    contentItem: Text {
        text: control.text
        font: control.font
        color: control.primary ? control.colors.accentForeground : control.colors.text
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: 4
        border.width: 1
        border.color: control.activeFocus || control.primary ? control.colors.borderFocused : control.colors.border
        color: control.primary ? (control.down ? control.colors.warning : control.colors.accent)
                               : control.down ? control.colors.surfacePressed
                               : control.hovered ? control.colors.surfaceHover : control.colors.surface
        Behavior on color { enabled: control.animated; ColorAnimation { duration: 130 } }
    }
}
