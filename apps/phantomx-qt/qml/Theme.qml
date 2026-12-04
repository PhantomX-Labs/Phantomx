pragma Singleton
import QtQuick 2.15

QtObject {
    // PhantomX brand
    readonly property color primaryPurple: "#8B35FF"
    readonly property color neonViolet: "#A855F7"
    readonly property color electricPurple: "#7025D9"
    readonly property color deepPurple: "#351064"
    readonly property color purpleGlow: Qt.rgba(0x8B/255, 0x35/255, 0xFF/255, 0.25)

    // Radius
    readonly property int radiusSmall: 6
    readonly property int radiusMedium: 8
    readonly property int radiusLarge: 12
    readonly property int radiusPill: 999

    // Spacing
    readonly property int spacing4: 4
    readonly property int spacing8: 8
    readonly property int spacing12: 12
    readonly property int spacing16: 16
    readonly property int spacing20: 20
    readonly property int spacing24: 24
    readonly property int spacing32: 32

    // Border
    readonly property int borderWidth: 1
    readonly property color border: "#373043"
    readonly property color borderStrong: "#493A60"
    readonly property color borderSubtle: "#2D2738"

    // Icons
    readonly property int iconSmall: 16
    readonly property int iconMedium: 20
    readonly property int iconLarge: 24

    // Typography
    readonly property string fontFamily: "Inter"
    readonly property string fontMono: "JetBrains Mono"
    readonly property int fontTitle: 25
    readonly property int fontSubtitle: 17
    readonly property int fontBody: 14
    readonly property int fontCaption: 12
    readonly property int fontBalance: 28
    readonly property int fontMotif: 96
    readonly property int weightBold: Font.Bold
    readonly property int weightDemi: Font.DemiBold
    readonly property int weightNormal: Font.Normal

    // Opacity
    readonly property real opacityDisabled: 0.45
    readonly property real opacityHover: 0.08
    readonly property real opacityPressed: 0.16
    readonly property real opacityScrim: 0.55
    readonly property real opacityMuted: 0.72
    readonly property real opacityDivider: 0.45
    readonly property real opacitySoft: 0.12
    readonly property real opacityBorderSoft: 0.35

    // Animation
    readonly property int durationFast: 120
    readonly property int durationNormal: 200

    // Background layers
    readonly property color bg: "#101014"
    readonly property color windowBg: "#15151B"
    readonly property color sidebarBg: "#191820"
    readonly property color surface: "#201C29"
    readonly property color surfaceRaised: "#282332"
    readonly property color overlay: "#17151E"
    readonly property color inputBg: "#17151E"

    // Text
    readonly property color text: "#F5F3FA"
    readonly property color textMuted: "#B5AEC2"
    readonly property color textSubtle: "#81798F"
    readonly property color textDisabled: "#5E5869"
    readonly property color textInverse: "#101014"

    // Accent / status
    readonly property color accent: "#8B35FF"
    readonly property color accentHover: "#A855F7"
    readonly property color accentPressed: "#7025D9"
    readonly property color success: "#35D69A"
    readonly property color warning: "#F5B942"
    readonly property color error: "#FF5B75"
    readonly property color info: "#8B78FF"

    // Layout / control tokens
    readonly property int pageMargin: 20
    readonly property int controlHeight: 40
    readonly property int buttonHeightS: 36
    readonly property int buttonHeightM: 40
    readonly property int buttonHeightL: 44
    readonly property int formLabelWidth: 180
    readonly property int navItemHeight: 43
    readonly property int statusRowHeight: 28
    readonly property int sidebarWidth: 228
    readonly property int titleBarHeight: 52
    readonly property int statusDotSize: 8
    readonly property int navActiveMarkerWidth: 3
    readonly property int badgeHeight: 24
    readonly property int logoSize: 34
    readonly property int switchTrackWidth: 52
    readonly property int switchTrackHeight: 28
    readonly property int switchKnobSize: 22
    readonly property int switchKnobMargin: 3
    readonly property int spinIndicatorSize: 28
    readonly property int inputUnitWidth: 100

    // Card / list tokens
    readonly property int cardPadding: 16
    readonly property int cardPaddingCompact: 12
    readonly property int cardGap: 12
    readonly property int cardRadius: 14
    readonly property int rowHeight: 52
    readonly property int rowPaddingX: 16
    readonly property int listLabelWidth: 120
    readonly property color dividerColor: borderSubtle
    readonly property color rowHoverColor: Qt.rgba(1, 1, 1, 0.04)
    readonly property int balanceCardHeight: 128
    readonly property int balanceCardRadius: 14

    function withAlpha(c, a) { return Qt.rgba(c.r, c.g, c.b, a) }
}
