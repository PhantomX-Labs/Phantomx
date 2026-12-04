import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0
import "../components"

Item {
    id: page
    property bool wide: width >= 900

    function middleElide(text, left, right) {
        var s = (text || "").toString()
        if (s.length <= left + right + 3) return s
        return s.slice(0, left) + "..." + s.slice(s.length - right)
    }

    SmoothFlickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: col.implicitHeight + Theme.pageMargin * 2

        ScrollBar.vertical: StyledScrollBar { }

        ColumnLayout {
            id: col
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: Theme.pageMargin
            anchors.rightMargin: Theme.pageMargin
            anchors.topMargin: Theme.pageMargin
            spacing: Theme.spacing16

            SectionHeader { text: qsTr("Overview") }

            GridLayout {
                Layout.fillWidth: true
                columns: page.wide ? 2 : 1
                columnSpacing: Theme.spacing16
                rowSpacing: Theme.spacing16

                AppCard {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.alignment: Qt.AlignTop

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacing12

                        Text { text: qsTr("Balance"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }

                        Text {
                            Layout.fillWidth: true
                            text: {
                                if (!walletBridge) return "—"
                                return walletBridge.hideBalance ? "•••• PHX" : (walletBridge.balanceDisplay || "—")
                            }
                            color: Theme.text
                            font.pixelSize: 32
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: walletBridge ? (walletBridge.online || walletBridge.hasImmatureBalance) : false
                            text: {
                                if (!walletBridge) return qsTr("Immature Balance: —")
                                return walletBridge.hideBalance ? qsTr("Immature Balance: •••• PHX") : qsTr("Immature Balance: %1").arg(walletBridge.immatureBalanceDisplay)
                            }
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                            wrapMode: Text.WordWrap
                        }

                        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.borderSubtle }

                        Text { text: qsTr("Address"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }

                        Text {
                            Layout.fillWidth: true
                            text: walletBridge && walletBridge.address.length > 0 ? page.middleElide(walletBridge.address, 18, 12) : "—"
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            font.family: Theme.fontMono
                            elide: Text.ElideMiddle
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacing8
                            AppButton {
                                text: qsTr("Copy Address")
                                variant: "secondary"
                                size: "S"
                                onClicked: if (walletBridge) walletBridge.copyAddress()
                            }
                            Item { Layout.fillWidth: true }
                        }
                    }
                }

                AppCard {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.alignment: Qt.AlignTop

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0

                        Text { text: qsTr("Wallet Status"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi; Layout.bottomMargin: Theme.spacing8 }

                        StatusRow {
                            label: qsTr("Node")
                            value: walletBridge ? (walletBridge.online ? qsTr("Online") : (walletBridge.usingLocalData ? qsTr("Offline (Local Data)") : qsTr("Offline"))) : "—"
                            badge: walletBridge ? (walletBridge.online ? qsTr("Online") : (walletBridge.usingLocalData ? qsTr("Local") : qsTr("Offline"))) : ""
                            badgeTone: walletBridge ? (walletBridge.online ? "success" : (walletBridge.usingLocalData ? "warning" : "error")) : "muted"
                        }
                        StatusRow {
                            label: qsTr("Sync")
                            value: walletBridge ? (walletBridge.syncText || "—") : "—"
                        }
                        StatusRow {
                            label: qsTr("Block Height")
                            value: walletBridge ? (walletBridge.heightDisplay || "—") : "—"
                        }
                        StatusRow {
                            label: qsTr("Peers")
                            value: walletBridge ? (walletBridge.peersDisplay || "—") : "—"
                        }
                        StatusRow {
                            label: qsTr("Network")
                            value: walletBridge ? (walletBridge.network || "—") : "—"
                        }
                    }
                }
            }

            Item { Layout.preferredHeight: Theme.spacing16 }
        }
    }
}
