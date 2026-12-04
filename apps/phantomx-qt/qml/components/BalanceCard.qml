import QtQuick 2.15
import QtQuick.Layouts 1.15
import PhantomXWallet 1.0

Rectangle {
    id: root
    property string balanceDisplay: "—"
    property string immatureBalanceDisplay: "—"
    property bool hasImmatureBalance: false
    property string network: "mainnet"
    property bool hideBalance: false
    property int toggleTopInset: -3
    property int toggleRightInset: -1
    property int toggleSize: 28
    property int toggleGap: Theme.spacing16

    signal toggleHideBalance()

    implicitHeight: Theme.balanceCardHeight
    radius: Theme.balanceCardRadius
    border.width: Theme.borderWidth
    border.color: Theme.border
    clip: false

    gradient: Gradient {
        orientation: Gradient.Horizontal
        GradientStop { position: 0.0; color: Theme.surfaceRaised }
        GradientStop { position: 1.0; color: Qt.tint(Theme.surfaceRaised, Theme.withAlpha(Theme.accent, 0.10)) }
    }

    property bool _initialized: false
    property string _displayText: balanceDisplay || "—"
    property real _animValue: 0
    property real _animFrom: 0
    property real _animTo: 0
    property int _animDecimals: 0
    property bool _animating: false

    function _parseNumber(s) {
        var clean = (s || "").replace(" PHX", "").replace(/,/g, "").trim()
        if (clean === "" || clean === "—" || clean === "••••") return NaN
        var n = Number(clean)
        return isFinite(n) ? n : NaN
    }
    function _decimals(s) {
        var clean = (s || "").replace(" PHX", "").replace(/,/g, "").trim()
        var p = clean.indexOf(".")
        return p >= 0 ? (clean.length - p - 1) : 0
    }
    function _formatAnimated(n, decimals) {
        // Only for animation frames; final text always uses the exact bridge string.
        return n.toFixed(Math.max(0, decimals))
    }

    onBalanceDisplayChanged: {
        var next = balanceDisplay || "—"
        if (!_initialized) {
            _initialized = true
            _displayText = next
            _animating = false
            return
        }
        if (next === _displayText) return
        if (!Theme.animationsEnabled || root.hideBalance || next === "—" || _displayText === "—" || _displayText === "••••" || next === "••••") {
            _displayText = next
            _animating = false
            return
        }
        var fromN = _parseNumber(_displayText)
        var toN = _parseNumber(next)
        if (!isFinite(fromN) || !isFinite(toN) || fromN === toN) {
            _displayText = next
            _animating = false
            return
        }
        _animFrom = fromN
        _animTo = toN
        _animDecimals = Math.max(_decimals(_displayText), _decimals(next))
        _animValue = fromN
        _animating = true
        balanceAnim.from = fromN
        balanceAnim.to = toN
        balanceAnim.restart()
    }

    NumberAnimation {
        id: balanceAnim
        target: root
        property: "_animValue"
        duration: 400
        easing.type: Easing.OutCubic
        onFinished: {
            root._animating = false
            root._displayText = root.balanceDisplay || "—" // exact final format
        }
    }

    function wholePart() {
        var s = root.hideBalance ? "••••" : ((root._animating ? root._formatAnimated(root._animValue, root._animDecimals) + " PHX" : (root._displayText || "—")))
        if (root.hideBalance) return s
        var parts = s.replace(" PHX", "").split(".")
        return parts.length > 0 ? parts[0] : s
    }
    function fracPart() {
        if (root.hideBalance) return ""
        var s = (root._animating ? root._formatAnimated(root._animValue, root._animDecimals) + " PHX" : (root._displayText || "")).replace(" PHX", "")
        var parts = s.split(".")
        return parts.length > 1 ? "." + parts[1] : ""
    }
    function unitPart() { return root.hideBalance ? "" : "PHX" }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing8

            Image {
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
                Layout.alignment: Qt.AlignVCenter
                source: "qrc:/PhantomXWallet/assets/PhantomX.png"
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
                sourceSize.width: 48
                sourceSize.height: 48
            }
            Text {
                text: "PHANTOMX"
                color: Theme.text
                font.pixelSize: Theme.fontCaption
                font.weight: Font.Bold
                elide: Text.ElideRight
            }
            Item { Layout.fillWidth: true }

            Rectangle {
                visible: root.network.length > 0 && root.network !== "mainnet"
                radius: Theme.radiusPill
                color: Theme.withAlpha(Theme.error, 0.16)
                border.width: Theme.borderWidth
                border.color: Theme.withAlpha(Theme.error, 0.30)
                implicitHeight: 20
                implicitWidth: netLabel.implicitWidth + Theme.spacing12
                Layout.rightMargin: root.toggleSize + root.toggleRightInset + root.toggleGap - 14
                Text { id: netLabel; anchors.centerIn: parent; text: root.network; color: Theme.error; font.pixelSize: Theme.fontCaption; font.weight: Theme.weightDemi }
            }
        }

        Text {
            text: qsTr("Balance")
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing4

            Text {
                Layout.maximumWidth: root.width * 0.55
                text: root.wholePart()
                color: Theme.text
                font.pixelSize: Theme.fontBalance
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                visible: root.fracPart().length > 0
                text: root.fracPart()
                color: Theme.text
                font.pixelSize: Theme.fontBody
                font.weight: Theme.weightDemi
                Layout.alignment: Qt.AlignBottom
                Layout.bottomMargin: 4
                elide: Text.ElideRight
            }
            Text {
                visible: root.unitPart().length > 0
                text: root.unitPart()
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                font.weight: Theme.weightDemi
                Layout.alignment: Qt.AlignBottom
                Layout.bottomMargin: 5
            }
            Item { Layout.fillWidth: true }
        }

        Text {
            visible: root.hasImmatureBalance
            text: root.hideBalance ? qsTr("Immature: ••••") : qsTr("Immature: %1").arg(root.immatureBalanceDisplay)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        Item { Layout.fillHeight: true }
    }

    IconButton {
        id: toggle
        z: 2
        anchors.top: parent.top
        anchors.topMargin: root.toggleTopInset
        anchors.right: parent.right
        anchors.rightMargin: root.toggleRightInset
        width: root.toggleSize
        height: root.toggleSize
        iconText: root.hideBalance ? "◌" : "●"
        tooltipText: root.hideBalance ? qsTr("Show balance") : qsTr("Hide balance")
        onClicked: root.toggleHideBalance()
    }
}
