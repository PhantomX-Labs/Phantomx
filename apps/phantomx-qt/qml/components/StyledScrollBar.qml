import QtQuick 2.15
import QtQuick.Controls 2.15
import PhantomXWallet 1.0

ScrollBar {
    id: control
    policy: ScrollBar.AsNeeded
    minimumSize: 0.08
    padding: 1

    contentItem: Rectangle {
        implicitWidth: 8
        implicitHeight: 24
        radius: 4
        color: control.pressed ? Theme.accent : (control.hovered ? Theme.accent : "#49365F")
        opacity: control.pressed || control.hovered ? 1.0 : 0.85
    }

    background: Rectangle {
        implicitWidth: 8
        radius: 4
        color: Theme.inputBg
    }
}
