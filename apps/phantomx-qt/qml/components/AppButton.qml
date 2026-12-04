import QtQuick 2.15
import QtQuick.Controls 2.15
import PhantomXWallet 1.0

Button {
    id: control
    property string variant: "secondary" // primary, secondary, ghost, danger, outline
    property string size: "M" // S, M, L
    property bool loading: false

    implicitHeight: size === "S" ? Theme.buttonHeightS : (size === "L" ? Theme.buttonHeightL : Theme.buttonHeightM)
    implicitWidth: Math.max(implicitHeight * 2, contentRow.implicitWidth + 36)
    leftPadding: 18
    rightPadding: 18
    hoverEnabled: !control.loading
    opacity: (control.enabled && !control.loading) ? 1.0 : Theme.opacityDisabled
    Accessible.name: text

    background: Rectangle {
        radius: 9
        border.width: Theme.borderWidth
        border.color: {
            if (!control.enabled) return Theme.borderSubtle
            if (control.variant === "primary") return control.down ? Theme.accentPressed : (control.hovered ? Theme.accentHover : Theme.accent)
            if (control.variant === "danger") return "#713044"
            if (control.variant === "outline") return Theme.accent
            if (control.variant === "ghost") return "transparent"
            return "#493A60"
        }
        color: {
            if (!control.enabled) return Theme.surfaceRaised
            if (control.variant === "primary") return control.down ? Theme.accentPressed : (control.hovered ? Theme.accentHover : Theme.accent)
            if (control.variant === "danger") return control.down ? "#331923" : (control.hovered ? "#44232F" : "#3A1E29")
            if (control.variant === "outline") return control.down ? Theme.withAlpha(Theme.accent, 0.18) : (control.hovered ? Theme.withAlpha(Theme.accent, 0.12) : "transparent")
            if (control.variant === "ghost") return control.down ? Theme.withAlpha(Theme.text, 0.10) : (control.hovered ? Theme.withAlpha(Theme.text, 0.06) : "transparent")
            return control.down ? "#30263D" : (control.hovered ? "#352B45" : Theme.surfaceRaised)
        }
        Behavior on color { enabled: Theme.animationsEnabled; ColorAnimation { duration: Theme.animFast } }
        Behavior on border.color { enabled: Theme.animationsEnabled; ColorAnimation { duration: Theme.animFast } }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -2
            radius: parent.radius + 2
            color: "transparent"
            border.width: control.visualFocus ? Theme.borderWidth : 0
            border.color: Theme.accent
            visible: control.visualFocus
        }
    }

    contentItem: Row {
        id: contentRow
        spacing: Theme.spacing8
        anchors.centerIn: parent
        opacity: control.loading ? Theme.opacityMuted : 1.0

        Text {
            text: control.text
            color: {
                if (!control.enabled) return Theme.textDisabled
                if (control.variant === "primary") return "#FFFFFF"
                if (control.variant === "danger") return "#FF7189"
                if (control.variant === "outline") return "#B98AFF"
                return "#E9E2F5"
            }
            font.pixelSize: Theme.fontBody
            font.weight: Theme.weightDemi
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: control.loading
        acceptedButtons: Qt.AllButtons
        cursorShape: (control.enabled && !control.loading) ? Qt.PointingHandCursor : Qt.ArrowCursor
    }
}
