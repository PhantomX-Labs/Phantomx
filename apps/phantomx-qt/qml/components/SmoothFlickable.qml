import QtQuick 2.15
import QtQuick.Controls 2.15
import PhantomXWallet 1.0

Flickable {
    id: root
    boundsBehavior: Flickable.StopAtBounds
    maximumFlickVelocity: 1800
    flickDeceleration: 2200
    clip: true

    property bool smoothWheelEnabled: Theme.animationsEnabled
    property real wheelTargetY: contentY

    function clampY(y) {
        return Math.max(0, Math.min(y, Math.max(0, contentHeight - height)))
    }

    NumberAnimation {
        id: wheelAnim
        target: root
        property: "contentY"
        duration: Theme.animNormal > 0 ? 220 : 0
        easing.type: Easing.OutCubic
    }

    WheelHandler {
        id: wheelHandler
        enabled: root.smoothWheelEnabled
        onWheel: function(event) {
            // Touchpad / pixel scroll: let Flickable handle naturally.
            if (event.pixelDelta && event.pixelDelta.y !== 0) {
                wheelAnim.stop()
                root.wheelTargetY = root.contentY
                return
            }
            var dy = event.angleDelta ? event.angleDelta.y : 0
            if (dy === 0) return
            var step = (dy / 120) * 80
            if (Math.abs(dy) < 120) step = dy * 0.8
            var start = wheelAnim.running ? root.wheelTargetY : root.contentY
            root.wheelTargetY = clampY(start - step)
            wheelAnim.stop()
            wheelAnim.to = root.wheelTargetY
            wheelAnim.start()
            event.accepted = true
        }
    }

    onContentHeightChanged: {
        if (!wheelAnim.running) wheelTargetY = contentY
    }
}
