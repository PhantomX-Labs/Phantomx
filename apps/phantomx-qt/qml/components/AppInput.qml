import QtQuick 2.15
import QtQuick.Controls 2.15
import PhantomXWallet 1.0

TextField {
    id: control
    implicitHeight: Theme.controlHeight
    leftPadding: 12
    rightPadding: 12
    color: Theme.text
    placeholderTextColor: Theme.textSubtle
    selectionColor: Theme.accent
    selectedTextColor: Theme.text
    font.pixelSize: Theme.fontBody
    hoverEnabled: true
    opacity: enabled ? 1.0 : Theme.opacityDisabled

    background: Rectangle {
        radius: 8
        color: Theme.inputBg
        border.width: Theme.borderWidth
        border.color: control.activeFocus ? Theme.accent : (control.hovered ? Theme.borderStrong : Theme.border)
    }
}
