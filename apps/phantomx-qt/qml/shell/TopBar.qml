import QtQuick 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0

Rectangle {
    id: root
    property string pageTitle: ""
    property bool online: false
    property bool usingLocalData: false
    color: Theme.bg
    border.width: 0

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.borderWidth
        color: Theme.borderSubtle
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.pageMargin
        anchors.rightMargin: Theme.pageMargin
        spacing: Theme.spacing12

        Text {
            Layout.fillWidth: true
            text: root.pageTitle
            color: Theme.text
            font.pixelSize: Theme.fontTitle
            font.weight: Theme.weightDemi
            elide: Text.ElideRight
        }

        Rectangle {
            implicitHeight: 28
            implicitWidth: statusRow.implicitWidth + 16
            radius: Theme.radiusPill
            color: Theme.withAlpha(statusDot.color, 0.10)
            border.width: 1
            border.color: Theme.withAlpha(statusDot.color, 0.22)

            Row {
                id: statusRow
                anchors.centerIn: parent
                spacing: 8

                Rectangle {
                    id: statusDot
                    width: 8; height: 8; radius: 4
                    anchors.verticalCenter: parent.verticalCenter
                    color: root.online ? Theme.success : (root.usingLocalData ? Theme.warning : Theme.error)
                    Behavior on color { enabled: Theme.animationsEnabled; ColorAnimation { duration: Theme.animNormal } }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.online ? qsTr("Node Online") : (root.usingLocalData ? qsTr("Offline (Local Data)") : qsTr("Node Offline"))
                    color: root.online ? Theme.success : (root.usingLocalData ? Theme.warning : Theme.error)
                    font.pixelSize: 12
                    font.weight: Theme.weightDemi
                }
            }
        }
    }
}
