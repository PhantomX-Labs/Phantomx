import QtQuick 2.15
import QtQuick.Controls 2.15
import PhantomXWallet 1.0

ScrollBar {
    id: control
    policy: ScrollBar.AsNeeded
    minimumSize: 0.08
    padding: 1

    contentItem: Rectangle {
        implicitWidth: (control.hovered || control.pressed) ? 10 : 6
        implicitHeight: 100
        radius: width / 2
        color: control.pressed ? Theme.withAlpha(Theme.textMuted, 0.75)
             : (control.hovered ? Theme.withAlpha(Theme.textMuted, 0.55)
                                : Theme.withAlpha(Theme.textMuted, 0.28))
        Behavior on color { enabled: Theme.animationsEnabled; ColorAnimation { duration: Theme.animFast } }
        Behavior on implicitWidth { enabled: Theme.animationsEnabled; NumberAnimation { duration: Theme.animFast } }
    }

    background: Rectangle {
        implicitWidth: (control.hovered || control.pressed) ? 10 : 6
        radius: width / 2
        color: "transparent"
    }
}
