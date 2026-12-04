import QtQuick 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0

Rectangle {
    id: root
    property string title: ""
    property string statusText: ""
    property string statusTone: "accent"
    property string progressText: "—"
    property real progressValue: 0
    property bool progressValid: false
    property bool animating: false
    property bool expanded: false
    property string progressLabel: qsTr("Progress")
    property var metrics: []
    property bool emphasized: false

    signal toggleExpanded()

    function toneColor(tone) {
        switch (tone) {
        case "success": case "online": case "mainnet": return Theme.success
        case "error": case "offline": return Theme.error
        case "warning": return Theme.warning
        case "info": case "syncing": case "accent": return Theme.accent
        default: return Theme.accent
        }
    }

    implicitHeight: headerItem.height + (root.expanded ? detailsWrap.height : 0)
    radius: 10
    border.width: 1
    border.color: Theme.withAlpha(toneColor(root.statusTone), 0.28)
    color: Theme.surface
    clip: true

    Behavior on implicitHeight { NumberAnimation { duration: 220; easing.type: Easing.InOutCubic } }

    Item {
        id: headerItem
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 38

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            spacing: 8

            Rectangle {
                id: pulse
                Layout.preferredWidth: 8
                Layout.preferredHeight: 8
                radius: 4
                color: toneColor(root.statusTone)
                opacity: 1
                SequentialAnimation on opacity {
                    loops: Animation.Infinite
                    running: root.animating && Theme.animationsEnabled && (root.Window.window ? root.Window.window.visible : true)
                    NumberAnimation { to: 0.35; duration: 650 }
                    NumberAnimation { to: 1.0; duration: 650 }
                }
            }

            Text {
                text: root.title
                color: Theme.text
                font.pixelSize: 13
                font.weight: Theme.weightDemi
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.minimumWidth: 0
            }

            Rectangle {
                Layout.preferredHeight: 24
                Layout.preferredWidth: badgeText.implicitWidth + 16
                radius: 6
                color: Theme.withAlpha(toneColor(root.statusTone), 0.16)
                border.width: 1
                border.color: Theme.withAlpha(toneColor(root.statusTone), 0.30)
                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    text: root.statusText
                    color: toneColor(root.statusTone)
                    font.pixelSize: 11
                    font.weight: Theme.weightDemi
                }
            }

            Text {
                text: root.expanded ? "▴" : "▾"
                color: Theme.textMuted
                font.pixelSize: 13
                Layout.preferredWidth: 14
                horizontalAlignment: Text.AlignHCenter
            }
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.toggleExpanded()
        }
    }

    Item {
        id: detailsWrap
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: headerItem.bottom
        height: root.expanded ? detailsCol.implicitHeight + 12 : 0
        opacity: root.expanded ? 1 : 0
        clip: true

        Behavior on height { NumberAnimation { duration: 220; easing.type: Easing.InOutCubic } }
        Behavior on opacity { NumberAnimation { duration: 180 } }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            height: 1
            color: Theme.borderSubtle
        }

        ColumnLayout {
            id: detailsCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            anchors.topMargin: 8
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text { text: root.progressLabel; color: Theme.textMuted; font.pixelSize: 12; Layout.fillWidth: true }
                Text { text: root.progressText; color: toneColor(root.statusTone); font.pixelSize: 12; font.weight: Theme.weightDemi }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 5
                radius: 3
                color: Theme.border
                Rectangle {
                    width: root.progressValid ? parent.width * Math.max(0, Math.min(1, root.progressValue)) : 0
                    height: parent.height
                    radius: 3
                    color: Theme.accent
                    Behavior on width { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
                }
            }

            Item { Layout.preferredHeight: 0 }

            Repeater {
                model: root.metrics
                delegate: ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    RowLayout {
                        visible: !modelData.fullWidth
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            text: modelData.label
                            color: Theme.textMuted
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                        }
                        Text {
                            text: modelData.value
                            color: modelData.tone ? root.toneColor(modelData.tone) : Theme.text
                            font.pixelSize: 12
                            font.weight: Theme.weightDemi
                            horizontalAlignment: Text.AlignRight
                            elide: Text.ElideRight
                            Layout.maximumWidth: root.width * 0.55
                        }
                    }
                    Rectangle {
                        visible: !!modelData.fullWidth
                        Layout.fillWidth: true
                        Layout.preferredHeight: msg.implicitHeight + 10
                        radius: 6
                        color: Theme.withAlpha(root.toneColor(modelData.tone || "error"), 0.10)
                        border.width: 1
                        border.color: Theme.withAlpha(root.toneColor(modelData.tone || "error"), 0.24)
                        Text {
                            id: msg
                            anchors.fill: parent
                            anchors.margins: 5
                            text: modelData.value
                            color: root.toneColor(modelData.tone || "error")
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }
    }
}
