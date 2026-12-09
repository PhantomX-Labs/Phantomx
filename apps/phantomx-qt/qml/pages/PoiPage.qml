import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0
import "../components"

Item {
    id: page
    property bool nodeOffline: walletBridge ? !walletBridge.online : true
    property bool poiActionCooldown: false
    Timer { id: poiCooldownTimer; interval: 5000; onTriggered: page.poiActionCooldown = false }

    function rowsFor(groupName) {
        var src = walletBridge ? walletBridge.poiStatusRows : []
        var out = []
        for (var i = 0; i < src.length; i++) {
            if (src[i].group === groupName) out.push(src[i])
        }
        return out
    }

    function copyPageText() {
        if (!walletBridge) return
        var lines = []
        lines.push("PoI Page")
        lines.push("")
        lines.push("[Settings]")
        lines.push("Enable PoI: " + (walletBridge.poiEnabled ? "true" : "false"))
        lines.push("Running: " + (walletBridge.poiRunning ? "true" : "false"))
        lines.push("Bandwidth limit: " + walletBridge.poiBandwidthValue + " " + walletBridge.poiBandwidthUnit)
        lines.push("Pool Domain: " + (walletBridge.poiDomain || "—"))
        lines.push("Worker Name: " + (walletBridge.poiWorkerName || "—"))
        var groups = ["Connection", "Verified PoI", "Performance", "Pool", "Configuration"]
        for (var g = 0; g < groups.length; g++) {
            var group = groups[g]
            var rows = rowsFor(group)
            if (rows.length === 0) continue
            lines.push("")
            lines.push("[" + group + "]")
            for (var i = 0; i < rows.length; i++) {
                var r = rows[i]
                var line = r.label + ": " + r.value
                if (r.badge && r.badge.length > 0) line += " (" + r.badge + ")"
                lines.push(line)
            }
        }
        lines.push("")
        lines.push("[Backend]")
        lines.push(walletBridge.poiBackendNote || "—")
        walletBridge.copyText(lines.join("\n"))
    }

    SmoothFlickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: contentCol.implicitHeight + Theme.pageMargin * 2
        ScrollBar.vertical: StyledScrollBar { }

        ColumnLayout {
            id: contentCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: Theme.pageMargin
            anchors.rightMargin: Theme.pageMargin
            anchors.topMargin: Theme.pageMargin
            spacing: Theme.cardGap

            StatusBanner {
                Layout.fillWidth: true
                visible: page.nodeOffline
                tone: "warning"
                text: page.nodeOffline ? qsTr("Node offline, data not available. Showing local data if available.") : ""
                actionText: qsTr("Try Again")
                onActionClicked: if (walletBridge) walletBridge.refresh()
            }

            AppCard {
                Layout.fillWidth: true
                compact: true

                Text { text: qsTr("PoI"); color: Theme.text; font.pixelSize: Theme.fontSubtitle; font.weight: Theme.weightBold }

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: Theme.spacing16
                    rowSpacing: Theme.spacing12

                    Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("Enable PoI"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                    AppToggleSwitch { id: enableSwitch; checked: walletBridge ? walletBridge.poiEnabled : false }

                    Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("Bandwidth limit"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacing8
                        AppSpinBox {
                            id: bwSpin
                            Layout.fillWidth: true
                            Layout.preferredHeight: Theme.controlHeight
                            from: 1; to: 1048576
                            value: walletBridge ? walletBridge.poiBandwidthValue : 100
                        }
                        AppComboBox {
                            id: bwUnit
                            Layout.preferredWidth: Theme.inputUnitWidth
                            Layout.preferredHeight: Theme.controlHeight
                            model: ["MB", "GB", "TB"]
                            currentIndex: { var u = walletBridge ? walletBridge.poiBandwidthUnit : "MB"; var idx = model.indexOf(u); return idx >= 0 ? idx : 0 }
                        }
                    }

                    Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("Pool Domain"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                    AppInput {
                        id: domainInput
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeight
                        placeholderText: qsTr("pool.example.org:3000")
                        text: walletBridge ? walletBridge.poiDomain : ""
                    }

                    Text { Layout.preferredWidth: Theme.formLabelWidth; text: qsTr("Worker Name"); color: Theme.text; font.pixelSize: Theme.fontBody; elide: Text.ElideRight }
                    AppInput {
                        id: workerNameInput
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeight
                        placeholderText: qsTr("qt-wallet")
                        text: walletBridge ? walletBridge.poiWorkerName : ""
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing12
                    AppButton { visible: walletBridge ? !walletBridge.cpuMiningActive : true; text: qsTr("Start PoI"); variant: "primary"; size: "M"; enabled: walletBridge ? (!walletBridge.poiRunning && !page.poiActionCooldown) : false; onClicked: { if (walletBridge) { walletBridge.startPoi(); page.poiActionCooldown = true; poiCooldownTimer.restart() } } }
                    AppButton { visible: walletBridge ? !walletBridge.cpuMiningActive : true; text: qsTr("Stop PoI"); variant: "danger"; size: "M"; enabled: walletBridge ? (walletBridge.poiRunning && !page.poiActionCooldown) : false; onClicked: { if (walletBridge) { walletBridge.stopPoi(); page.poiActionCooldown = true; poiCooldownTimer.restart() } } }
                    AppButton { visible: walletBridge ? walletBridge.cpuMiningActive : false; text: qsTr("Mine CPU"); variant: "primary"; size: "M"; enabled: walletBridge ? !page.poiActionCooldown : false; onClicked: { if (walletBridge) { walletBridge.mineCpuBlock(); page.poiActionCooldown = true; poiCooldownTimer.restart() } } }
                    AppButton { text: qsTr("Apply Settings"); variant: "secondary"; size: "M"; onClicked: if (walletBridge) walletBridge.applyPoiSettings(enableSwitch.checked, bwSpin.value, bwUnit.currentText, domainInput.text, workerNameInput.text) }
                    Item { Layout.fillWidth: true }
                }
            }

            AppCard {
                Layout.fillWidth: true
                compact: true

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing12
                    Text { text: qsTr("Status"); color: Theme.text; font.pixelSize: Theme.fontSubtitle; font.weight: Theme.weightBold }
                    Item { Layout.fillWidth: true }
                    AppButton { text: qsTr("Copy Page"); variant: "secondary"; size: "S"; onClicked: page.copyPageText() }
                }
                Text { text: qsTr("Connection"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }
                Repeater {
                    model: page.rowsFor("Connection")
                    delegate: StatusRow { Layout.fillWidth: true; label: modelData.label; value: modelData.value; badge: modelData.badge || ""; badgeTone: modelData.badgeTone || "muted"; dimmed: page.nodeOffline && modelData.value === "—" }
                }

                Rectangle { Layout.fillWidth: true; height: Theme.borderWidth; color: Theme.dividerColor }

                Text { text: qsTr("Verified PoI (Core measurement)"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }
                Text {
                    Layout.fillWidth: true
                    text: qsTr('Live values are pool-verified by the node. Before the first verified sample they show "Measuring..."; after Stop they show "Not Available".')
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.WordWrap
                }
                Repeater {
                    model: page.rowsFor("Verified PoI")
                    delegate: StatusRow { Layout.fillWidth: true; label: modelData.label; value: modelData.value; badge: modelData.badge || ""; badgeTone: modelData.badgeTone || "muted"; dimmed: false }
                }

                Rectangle { Layout.fillWidth: true; height: Theme.borderWidth; color: Theme.dividerColor }

                Text { text: qsTr("Performance"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }
                Repeater {
                    model: page.rowsFor("Performance")
                    delegate: StatusRow { Layout.fillWidth: true; label: modelData.label; value: modelData.value; badge: modelData.badge || ""; badgeTone: modelData.badgeTone || "muted"; dimmed: page.nodeOffline && modelData.value === "—" }
                }

                Rectangle { Layout.fillWidth: true; height: Theme.borderWidth; color: Theme.dividerColor }

                Text { text: qsTr("Pool"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }
                Repeater {
                    model: page.rowsFor("Pool")
                    delegate: StatusRow { Layout.fillWidth: true; label: modelData.label; value: modelData.value; badge: modelData.badge || ""; badgeTone: modelData.badgeTone || "muted"; dimmed: false }
                }

                Rectangle { Layout.fillWidth: true; height: Theme.borderWidth; color: Theme.dividerColor }

                Text { text: qsTr("Configuration"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Declared bandwidth is a configuration limit only, never PoI Power or a live speed. Cumulative totals are local wallet accounting only, not a live speed.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.WordWrap
                }
                Repeater {
                    model: page.rowsFor("Configuration")
                    delegate: StatusRow { Layout.fillWidth: true; label: modelData.label; value: modelData.value; badge: modelData.badge || ""; badgeTone: modelData.badgeTone || "muted"; dimmed: false }
                }
            }

            AppCard {
                Layout.fillWidth: true
                compact: true
                Text { text: qsTr("Backend"); color: Theme.text; font.pixelSize: Theme.fontSubtitle; font.weight: Theme.weightBold }
                Text { Layout.fillWidth: true; text: walletBridge ? walletBridge.poiBackendNote : "—"; color: Theme.textMuted; font.pixelSize: Theme.fontBody; wrapMode: Text.WordWrap }
            }

            Item { Layout.preferredHeight: Theme.spacing16 }
        }
    }
}
