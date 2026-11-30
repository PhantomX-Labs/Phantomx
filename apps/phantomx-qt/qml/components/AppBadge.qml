import QtQuick 2.15
import PhantomXWallet 1.0

Rectangle {
    id: badge
    property string text: ""
    property string tone: "muted" // success, warning, error, info, muted, online, offline, syncing, testnet, mainnet
    implicitHeight: 24
    implicitWidth: label.implicitWidth + 16
    radius: 6
    color: {
        if (tone === "success" || tone === "online" || tone === "mainnet") return Theme.withAlpha(Theme.success, 0.16)
        if (tone === "warning") return Theme.withAlpha(Theme.warning, 0.16)
        if (tone === "error" || tone === "offline") return Theme.withAlpha(Theme.error, 0.16)
        if (tone === "info" || tone === "syncing" || tone === "testnet") return Theme.withAlpha(Theme.accent, 0.16)
        return Theme.withAlpha(Theme.textMuted, 0.12)
    }
    border.width: Theme.borderWidth
    border.color: {
        if (tone === "success" || tone === "online" || tone === "mainnet") return Theme.withAlpha(Theme.success, 0.30)
        if (tone === "warning") return Theme.withAlpha(Theme.warning, 0.30)
        if (tone === "error" || tone === "offline") return Theme.withAlpha(Theme.error, 0.30)
        if (tone === "info" || tone === "syncing" || tone === "testnet") return Theme.withAlpha(Theme.accent, 0.30)
        return Theme.borderSubtle
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: badge.text
        font.pixelSize: 11
        font.weight: Theme.weightDemi
        color: {
            if (badge.tone === "success" || badge.tone === "online" || badge.tone === "mainnet") return Theme.success
            if (badge.tone === "warning") return Theme.warning
            if (badge.tone === "error" || badge.tone === "offline") return "#FF7189"
            if (badge.tone === "info" || badge.tone === "syncing" || badge.tone === "testnet") return "#C69AFF"
            return Theme.textMuted
        }
    }
}
