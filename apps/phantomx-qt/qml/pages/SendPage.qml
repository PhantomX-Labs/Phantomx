import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0
import "../components"

Item {
    id: page
    property string resultText: qsTr("No transaction sent yet.")
    property bool resultError: false
    property string txid: ""

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: col.implicitHeight + Theme.pageMargin * 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds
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

            SectionHeader { text: qsTr("Send") }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: Theme.spacing16
                rowSpacing: Theme.spacing12

                Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("To"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                AppInput { id: toInput; Layout.fillWidth: true; placeholderText: qsTr("PhantomX destination address") }

                Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("Amount (PHX)"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                AppInput { id: amountInput; Layout.fillWidth: true; placeholderText: qsTr("Example: 10") }

                Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("Fee preset"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                AppComboBox {
                    id: feeCombo
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.controlHeight
                    model: [qsTr("Fast (2 conf)"), qsTr("Normal (6 conf)"), qsTr("Slow (12 conf)")]
                    currentIndex: 1
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing12

                AppButton {
                    text: qsTr("Send Transaction")
                    variant: "primary"
                    size: "M"
                    enabled: (walletBridge ? walletBridge.online : false) && toInput.text.trim().length > 0 && amountInput.text.trim().length > 0
                    onClicked: confirmDialog.open()
                }

                Text {
                    Layout.fillWidth: true
                    text: walletBridge && !walletBridge.online ? qsTr("Node offline - send unavailable") : ""
                    color: Theme.warning
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.WordWrap
                }
            }

            Text {
                Layout.fillWidth: true
                text: page.resultText
                color: page.resultError ? Theme.error : Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }

            Rectangle {
                Layout.fillWidth: true
                visible: page.txid.length > 0 && !page.resultError
                implicitHeight: txidRow.implicitHeight + Theme.cardPaddingCompact * 2
                radius: Theme.cardRadius
                color: Theme.surface
                border.width: Theme.borderWidth
                border.color: Theme.border

                RowLayout {
                    id: txidRow
                    anchors.fill: parent
                    anchors.margins: Theme.cardPaddingCompact
                    spacing: Theme.spacing12

                    Text {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: qsTr("Transaction ID: %1").arg(page.txid)
                        color: Theme.text
                        font.pixelSize: Theme.fontCaption
                        font.family: Theme.fontMono
                        wrapMode: Text.WrapAnywhere
                        verticalAlignment: Text.AlignVCenter
                    }

                    AppButton {
                        Layout.alignment: Qt.AlignVCenter
                        text: qsTr("Copy TXID")
                        variant: "secondary"
                        size: "S"
                        onClicked: {
                            if (!walletBridge || page.txid.length === 0) return
                            walletBridge.copyText(page.txid)
                            toast.show(qsTr("Transaction ID copied"), "success")
                        }
                    }
                }
            }

            Item { Layout.preferredHeight: Theme.spacing16 }
        }
    }

    ConfirmDialog {
        id: confirmDialog
        title: qsTr("Send Transaction")
        message: qsTr("Send transaction to the destination address? Make sure the address and amount are correct.")
        confirmText: qsTr("Send")
        cancelText: qsTr("Cancel")
        onConfirmed: {
            if (!walletBridge) return
            var res = walletBridge.sendToAddress(toInput.text, amountInput.text, feeCombo.currentIndex)
            if (res.indexOf("OK:") === 0) {
                page.txid = res.substring(3)
                page.resultError = false
                page.resultText = qsTr("Transaction sent. Transaction ID: %1").arg(page.txid)
            } else {
                page.txid = ""
                page.resultError = true
                page.resultText = res.indexOf("ERR:") === 0 ? res.substring(4) : res
            }
        }
    }

    Toast {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.spacing24
        z: 100
    }
}
