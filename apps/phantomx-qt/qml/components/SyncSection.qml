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

    // Wallet Sync keeps the larger treatment from the previous pass; Node
    // Status uses the same structure at its original height. Both cards use
    // proportional rows (equivalent to flex: 1 + min-width: 0) so the title
    // yields space instead of being clipped when the sidebar is narrow.
    property bool emphasized: false

    readonly property int headerMargin: 6
    readonly property int headerGap: root.emphasized ? 5 : 4
    readonly property int dotSize: root.emphasized ? 7 : 6
    readonly property int titleFontSize: root.emphasized ? Theme.fontCaption : Theme.fontCaption - 1
    readonly property real titleSpacing: 0.5
    readonly property int badgeFontSize: root.emphasized ? 11 : 10
    readonly property int badgeHeight: root.emphasized ? Theme.badgeHeight : 18
    readonly property int badgePadding: root.emphasized ? 14 : 12
    readonly property int miniBarWidth: root.emphasized ? 72 : 48
    readonly property int miniBarHeight: root.emphasized ? 7 : 5
    readonly property int progressFontSize: root.emphasized ? 11 : 10
    readonly property int chevronSize: root.emphasized ? 14 : 12
    readonly property int detailMargin: root.emphasized ? 8 : 6
    readonly property int detailGap: root.emphasized ? 4 : 3
    readonly property int metricFontSize: root.emphasized ? 11 : 10
    readonly property int metricLabelWidth: root.emphasized ? 96 : 92
    readonly property int metricValueMinWidth: 64

    signal toggleExpanded()

    onAnimatingChanged: { if (!root.animating && pulse) pulse.opacity = 1 }

    function toneColor(tone) {
        switch (tone) {
        case "success": return Theme.success
        case "error": return Theme.error
        case "info": return Theme.info
        case "warning": return Theme.warning
        default: return Theme.accent
        }
    }

    implicitHeight: headerItem.height + details.height
    radius: Theme.radiusMedium
    border.width: Theme.borderWidth
    border.color: Theme.withAlpha(toneColor(root.statusTone), 0.32)
    color: Theme.surface

    Item {
        id: headerItem
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: root.emphasized ? 56 : 46

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: root.headerMargin
            spacing: root.emphasized ? 4 : 2

            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: root.emphasized ? 24 : 18
                spacing: root.headerGap

                Rectangle {
                    id: pulse
                    Layout.preferredWidth: root.dotSize
                    Layout.minimumWidth: root.dotSize
                    Layout.maximumWidth: root.dotSize
                    Layout.preferredHeight: root.dotSize
                    Layout.minimumHeight: root.dotSize
                    Layout.maximumHeight: root.dotSize
                    radius: root.dotSize / 2
                    color: toneColor(root.statusTone)
                    SequentialAnimation on opacity {
                        loops: Animation.Infinite
                        running: root.animating
                        NumberAnimation { to: 0.35; duration: 650 }
                        NumberAnimation { to: 1; duration: 650 }
                    }
                }

                Text {
                    text: root.title
                    color: Theme.text
                    font.pixelSize: root.titleFontSize
                    font.weight: Theme.weightBold
                    font.letterSpacing: root.titleSpacing
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }

                Rectangle {
                    id: badge
                    Layout.preferredHeight: root.badgeHeight
                    Layout.minimumHeight: root.badgeHeight
                    Layout.maximumHeight: root.badgeHeight
                    Layout.preferredWidth: badgeLabel.implicitWidth + root.badgePadding
                    radius: Theme.radiusPill
                    color: Theme.withAlpha(toneColor(root.statusTone), 0.16)
                    border.width: Theme.borderWidth
                    border.color: Theme.withAlpha(toneColor(root.statusTone), 0.45)
                    Text {
                        id: badgeLabel
                        anchors.centerIn: parent
                        text: root.statusText
                        color: toneColor(root.statusTone)
                        font.pixelSize: root.badgeFontSize
                        font.weight: Theme.weightBold
                        font.capitalization: Font.AllUppercase
                    }
                }

                Text {
                    text: root.expanded ? "▴" : "▾"
                    color: Theme.textMuted
                    font.pixelSize: root.chevronSize
                    Layout.preferredWidth: root.chevronSize
                    Layout.minimumWidth: root.chevronSize
                    Layout.maximumWidth: root.chevronSize
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: root.emphasized ? 16 : 12
                spacing: root.headerGap

                Item { Layout.fillWidth: true; Layout.minimumWidth: 0 }

                Rectangle {
                    Layout.preferredWidth: root.miniBarWidth
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: root.miniBarWidth
                    Layout.preferredHeight: root.miniBarHeight
                    Layout.minimumHeight: root.miniBarHeight
                    Layout.maximumHeight: root.miniBarHeight
                    radius: root.miniBarHeight / 2
                    color: Theme.withAlpha(Theme.text, Theme.opacitySoft)
                    Rectangle {
                        width: root.progressValid ? parent.width * Math.max(0, Math.min(1, root.progressValue)) : 0
                        height: parent.height
                        radius: parent.radius
                        color: toneColor(root.statusTone)
                        Behavior on width { NumberAnimation { duration: Theme.durationNormal; easing.type: Easing.OutCubic } }
                    }
                }

                Text {
                    text: root.progressText
                    color: root.progressValid ? Theme.text : Theme.textMuted
                    font.pixelSize: root.progressFontSize
                    font.weight: Theme.weightDemi
                    Layout.minimumWidth: 0
                    horizontalAlignment: Text.AlignRight
                }
            }
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.toggleExpanded()
        }
    }

    Item {
        id: details
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: headerItem.bottom
        height: root.expanded ? detailsColumn.implicitHeight : 0
        // Clip only while the expand/collapse animation is running. Once fully
        // expanded, no information is hidden behind the container edge.
        clip: details.height < detailsColumn.implicitHeight - 0.5
        Behavior on height { NumberAnimation { duration: Theme.durationNormal; easing.type: Easing.OutCubic } }

        ColumnLayout {
            id: detailsColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: root.detailMargin
            spacing: root.detailGap

            Rectangle {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: 1
                color: Theme.withAlpha(Theme.text, Theme.opacityDivider)
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: root.headerGap
                Text {
                    text: root.progressLabel
                    color: Theme.textMuted
                    font.pixelSize: root.metricFontSize
                    Layout.minimumWidth: 0
                }
                Item { Layout.fillWidth: true; Layout.minimumWidth: 0 }
                Text {
                    text: root.progressText
                    color: toneColor(root.statusTone)
                    font.pixelSize: root.metricFontSize
                    font.weight: Theme.weightBold
                    Layout.minimumWidth: 0
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: root.emphasized ? 7 : 6
                radius: height / 2
                color: Theme.withAlpha(Theme.text, Theme.opacitySoft)
                Rectangle {
                    width: root.progressValid ? parent.width * Math.max(0, Math.min(1, root.progressValue)) : 0
                    height: parent.height
                    radius: parent.radius
                    color: toneColor(root.statusTone)
                    Behavior on width { NumberAnimation { duration: Theme.durationNormal; easing.type: Easing.OutCubic } }
                }
            }

            Repeater {
                model: root.metrics
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 0

                    RowLayout {
                        visible: !modelData.fullWidth
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: root.headerGap
                        Text {
                            text: modelData.label
                            color: Theme.textMuted
                            font.pixelSize: root.metricFontSize
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            Layout.preferredWidth: root.metricLabelWidth
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: root.metricLabelWidth
                        }
                        Text {
                            text: modelData.value
                            color: modelData.tone ? toneColor(modelData.tone) : Theme.text
                            font.pixelSize: root.metricFontSize
                            font.weight: Theme.weightDemi
                            wrapMode: Text.WordWrap
                            elide: Text.ElideNone
                            horizontalAlignment: Text.AlignRight
                            Layout.fillWidth: true
                            Layout.minimumWidth: root.metricValueMinWidth
                        }
                    }

                    Rectangle {
                        visible: modelData.fullWidth
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredHeight: bannerText.implicitHeight + 4
                        radius: Theme.radiusSmall
                        color: Theme.withAlpha(toneColor(modelData.tone || "error"), 0.10)
                        border.width: Theme.borderWidth
                        border.color: Theme.withAlpha(toneColor(modelData.tone || "error"), 0.28)
                        Text {
                            id: bannerText
                            anchors.fill: parent
                            anchors.margins: 2
                            text: modelData.value
                            color: toneColor(modelData.tone || "error")
                            font.pixelSize: root.metricFontSize
                            font.weight: Theme.weightDemi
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
