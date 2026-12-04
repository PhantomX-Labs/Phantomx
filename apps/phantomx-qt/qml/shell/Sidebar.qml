import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import QtQuick.Shapes 1.15
import PhantomXWallet 1.0
import "../components"

Rectangle {
    id: root
    color: Theme.sidebarBg
    border.width: 0

    property int currentIndex: 0
    property var navModel: []
    signal navigate(int index)

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacing16
        spacing: Theme.spacing12

        BalanceCard {
            Layout.fillWidth: true
            balanceDisplay: walletBridge ? walletBridge.balanceDisplay : "—"
            immatureBalanceDisplay: walletBridge ? walletBridge.immatureBalanceDisplay : "—"
            hasImmatureBalance: walletBridge ? walletBridge.hasImmatureBalance : false
            hideBalance: walletBridge ? walletBridge.hideBalance : false
            network: walletBridge ? walletBridge.network : ""
            onToggleHideBalance: if (walletBridge) walletBridge.setHideBalance(!walletBridge.hideBalance)
        }

        Item { Layout.preferredHeight: Theme.spacing4 }

        Repeater {
            model: root.navModel
            delegate: Rectangle {
                id: navItem
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                radius: 8
                color: root.currentIndex === index ? Theme.withAlpha(Theme.accent, 0.16) : (mouse.containsMouse ? Theme.surfaceRaised : "transparent")

                property string iconName: modelData.icon || ""
                property string iconColor: root.currentIndex === index ? "#C69AFF" : (mouse.containsMouse ? "#B98AFF" : "#91889F")
                property string labelColor: root.currentIndex === index ? "#FFFFFF" : (mouse.containsMouse ? "#FFFFFF" : "#B5AEC2")

                function iconPath(name) {
                    switch (name) {
                    case "overview": return "M3 3h7v7H3zM14 3h7v7h-7zM14 14h7v7h-7zM3 14h7v7H3z";
                    case "receive": return "M12 3v12m0 0 4-4m-4 4-4-4M5 21h14";
                    case "send": return "M12 21V9m0 0 4 4m-4-4-4 4M5 3h14";
                    case "transactions": return "M4 2h16v20l-2-1.5L16 22l-2-1.5L12 22l-2-1.5L8 22l-2-1.5L4 22zM8 7h8M8 11h8M8 15h5";
                    case "poi": return "M12 21a9 9 0 1 0 0-18 9 9 0 0 0 0 18zm0 0c2.5 0 4.5-4 4.5-9S14.5 3 12 3m0 18c-2.5 0-4.5-4-4.5-9S9.5 3 12 3M3.6 9h16.8M3.6 15h16.8";
                    case "info": return "M12 22a10 10 0 1 0 0-20 10 10 0 0 0 0 20zm0-6v-4m0-4h.01";
                    case "settings": return "M4 6h16M4 12h16M4 18h16M9 4v4m6 2v4m-8 2v4";
                    default: return "";
                    }
                }
                function iconFilled(name) { return name === "overview"; }

                Rectangle {
                    visible: root.currentIndex === index
                    width: 3
                    radius: 2
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.margins: 6
                    color: Theme.accent
                }

                Row {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    spacing: 10

                    Item {
                        width: 28
                        height: 28
                        anchors.verticalCenter: parent.verticalCenter
                        clip: false

                        Shape {
                            id: navIconShape
                            width: 24
                            height: 24
                            anchors.centerIn: parent
                            scale: 20 / 24
                            transformOrigin: Item.Center
                            antialiasing: true
                            smooth: true
                            layer.enabled: true
                            layer.samples: 4

                            ShapePath {
                                strokeColor: navItem.iconColor
                                strokeWidth: 1.8
                                capStyle: ShapePath.RoundCap
                                joinStyle: ShapePath.RoundJoin
                                fillColor: navItem.iconFilled(navItem.iconName) ? Theme.withAlpha(navItem.iconColor, 0.12) : "transparent"
                                PathSvg { path: navItem.iconPath(navItem.iconName) }
                            }
                        }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 38
                        text: modelData.label
                        color: navItem.labelColor
                        font.pixelSize: 14
                        font.weight: Theme.weightDemi
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.navigate(index)
                }

                ToolTip.visible: mouse.containsMouse && !!modelData.tooltip
                ToolTip.text: modelData.tooltip || ""
                ToolTip.delay: 500
            }
        }

        Item { Layout.fillHeight: true }

        Item {
            id: syncArea
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(syncDashboard.implicitHeight, Layout.maximumHeight)
            Layout.maximumHeight: Math.max(140, root.height - 420)
            clip: true

            Flickable {
                id: syncFlick
                anchors.fill: parent
                contentWidth: width
                contentHeight: syncDashboard.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                interactive: contentHeight > height
                clip: true

                SyncDashboard {
                    id: syncDashboard
                    width: syncFlick.width
                }

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    width: 6
                }
            }
        }
    }
}
