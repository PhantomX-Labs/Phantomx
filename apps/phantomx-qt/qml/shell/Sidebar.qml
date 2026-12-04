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
    property bool compact: false
    signal navigate(int index)

    Rectangle {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: Theme.borderWidth
        color: Theme.borderSubtle
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: root.compact ? 10 : Theme.spacing16
        spacing: 10

        BalanceCard {
            Layout.fillWidth: true
            visible: !root.compact
            balanceDisplay: walletBridge ? walletBridge.balanceDisplay : "—"
            immatureBalanceDisplay: walletBridge ? walletBridge.immatureBalanceDisplay : "—"
            hasImmatureBalance: walletBridge ? walletBridge.hasImmatureBalance : false
            hideBalance: walletBridge ? walletBridge.hideBalance : false
            network: walletBridge ? walletBridge.network : ""
            onToggleHideBalance: if (walletBridge) walletBridge.setHideBalance(!walletBridge.hideBalance)
        }

        // Compact mode: small brand/balance indicator
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            visible: root.compact
            radius: 10
            color: Theme.surface
            border.width: Theme.borderWidth
            border.color: Theme.border

            Image {
                anchors.centerIn: parent
                width: 24; height: 24
                source: "qrc:/PhantomXWallet/assets/PhantomX.png"
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
            }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                onClicked: if (walletBridge) walletBridge.setHideBalance(!walletBridge.hideBalance)
            }
            ToolTip.visible: compactLogoMouse.containsMouse
            ToolTip.text: (walletBridge ? walletBridge.balanceDisplay : "—") + (walletBridge && walletBridge.network ? " (" + walletBridge.network + ")" : "")
            ToolTip.delay: 400
            MouseArea { id: compactLogoMouse; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        }

        Item { Layout.preferredHeight: 2 }

        Item {
            id: navContainer
            Layout.fillWidth: true
            Layout.preferredHeight: navColumn.implicitHeight

            // Sliding active indicator (single rectangle)
            Rectangle {
                id: activeIndicator
                width: 3
                height: 20
                radius: 2
                color: Theme.accent
                x: 6
                y: {
                    var item = navRepeater.itemAt(root.currentIndex)
                    return item ? (item.y + (item.height - height) / 2) : 0
                }
                Behavior on y {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { duration: Theme.animNormal; easing.type: Easing.OutCubic }
                }
                visible: root.currentIndex >= 0 && root.currentIndex < navRepeater.count
            }

            ColumnLayout {
                id: navColumn
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: 4

                Repeater {
                    id: navRepeater
                    model: root.navModel
                    delegate: Rectangle {
                        id: navItem
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        radius: 8
                        color: root.currentIndex === index ? Theme.withAlpha(Theme.accent, 0.14) : (mouse.containsMouse ? Theme.withAlpha(Theme.surfaceRaised, 0.9) : "transparent")
                        border.width: root.currentIndex === index ? 1 : 0
                        border.color: Theme.withAlpha(Theme.accent, 0.18)

                        property string iconName: modelData.icon || ""
                        property string iconColor: root.currentIndex === index ? Theme.accentHover : (mouse.containsMouse ? Theme.text : Theme.textMuted)
                        property string labelColor: root.currentIndex === index ? Theme.text : (mouse.containsMouse ? Theme.text : Theme.textMuted)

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

                        Behavior on color { enabled: Theme.animationsEnabled; ColorAnimation { duration: Theme.animFast } }
                        Behavior on border.color { enabled: Theme.animationsEnabled; ColorAnimation { duration: Theme.animFast } }

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: root.compact ? 0 : 12
                            anchors.right: parent.right
                            anchors.rightMargin: root.compact ? 0 : 12
                            spacing: root.compact ? 0 : 10

                            Item {
                                width: root.compact ? navItem.width : 28
                                height: 28
                                anchors.verticalCenter: parent.verticalCenter

                                Shape {
                                    width: 24
                                    height: 24
                                    anchors.centerIn: parent
                                    scale: 20 / 24
                                    transformOrigin: Item.Center
                                    antialiasing: true
                                    smooth: true

                                    ShapePath {
                                        strokeColor: navItem.iconColor
                                        strokeWidth: 1.8
                                        capStyle: ShapePath.RoundCap
                                        joinStyle: ShapePath.RoundJoin
                                        fillColor: navItem.iconFilled(navItem.iconName) ? Theme.withAlpha(navItem.iconColor, 0.10) : "transparent"
                                        PathSvg { path: navItem.iconPath(navItem.iconName) }
                                    }
                                }
                            }

                            Text {
                                visible: !root.compact
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(0, parent.width - 38)
                                text: modelData.label
                                color: navItem.labelColor
                                font.pixelSize: 13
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

                        ToolTip.visible: mouse.containsMouse && (root.compact || !!modelData.tooltip)
                        ToolTip.text: modelData.tooltip ? (modelData.label + " — " + modelData.tooltip) : modelData.label
                        ToolTip.delay: 500
                    }
                }
            }
        }

        Item { Layout.fillHeight: true }

        Item {
            id: syncArea
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(syncDashboard.implicitHeight, Layout.maximumHeight)
            Layout.maximumHeight: Math.max(120, root.height - (root.compact ? 220 : 400))
            clip: true
            visible: !root.compact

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

                ScrollBar.vertical: StyledScrollBar { policy: ScrollBar.AsNeeded; width: 6 }
            }
        }

        // Compact sync dots
        Column {
            visible: root.compact
            Layout.alignment: Qt.AlignHCenter
            spacing: 8
            Rectangle { width: 8; height: 8; radius: 4; color: (walletBridge && (walletBridge.online || walletBridge.usingLocalData)) ? Theme.success : Theme.error }
            Rectangle { width: 8; height: 8; radius: 4; color: (walletBridge && walletBridge.online) ? Theme.success : Theme.error }
        }
    }
}
