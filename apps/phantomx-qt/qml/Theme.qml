pragma Singleton
import QtQuick 2.15

QtObject {
    // Environment toggle (read once): PHANTOMX_QT_NO_ANIM=1 disables animations.
    readonly property bool animEnabled: (typeof uiAnimationsDisabled !== "undefined") ? !uiAnimationsDisabled : true

    // Palette (centralized)
    readonly property color bg: "#0E0D12"
    readonly property color windowBg: "#0E0D12"
    readonly property color sidebarBg: "#121018"
    readonly property color surface: "#17151E"
    readonly property color surfaceRaised: "#1F1C29"
    readonly property color overlay: "#17151E"
    readonly property color inputBg: "#14121A"

    readonly property color border: "#2A2635"
    readonly property color borderStrong: "#3A3448"
    readonly property color borderSubtle: "#23202C"
    readonly property color dividerColor: borderSubtle

    readonly property color text: "#EDEBF2"
    readonly property color textMuted: "#9A95A8"
    readonly property color textSubtle: "#7E798B"
    readonly property color textDisabled: "#5E596A"
    readonly property color textInverse: "#0E0D12"

    readonly property color accent: "#8B5CF6"
    readonly property color accentHover: "#A78BFA"
    readonly property color accentPressed: "#7C4FE0"
    readonly property color primaryPurple: accent
    readonly property color neonViolet: accentHover
    readonly property color electricPurple: accentPressed
    readonly property color deepPurple: "#2D1F4A"
    readonly property color purpleGlow: Qt.rgba(0x8B/255, 0x5C/255, 0xF6/255, 0.22)

    readonly property color success: "#22C55E"
    readonly property color warning: "#F59E0B"
    readonly property color error: "#EF4444"
    readonly property color info: "#8B78FF"

    // Radius
    readonly property int radiusSmall: 8
    readonly property int radiusMedium: 12
    readonly property int radiusLarge: 16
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

    // Icons
    readonly property int iconSmall: 16
    readonly property int iconMedium: 20
    readonly property int iconLarge: 24

    // Typography
    readonly property string fontFamily: "Inter"
    readonly property string fontMono: "JetBrains Mono"
    readonly property int fontTitle: 22
    readonly property int fontSubtitle: 15
    readonly property int fontBody: 13
    readonly property int fontCaption: 12
    readonly property int fontBalance: 30
    readonly property int fontMotif: 96
    readonly property int weightBold: Font.DemiBold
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

    // Animation (disabled by PHANTOMX_QT_NO_ANIM=1)
    readonly property bool animationsEnabled: animEnabled
    readonly property int durationFast: animationsEnabled ? 120 : 0
    readonly property int durationNormal: animationsEnabled ? 200 : 0
    readonly property int animFast: durationFast
    readonly property int animNormal: durationNormal
    readonly property int animPage: animationsEnabled ? 200 : 0

    // Layout / control tokens
    readonly property int pageMargin: 20
    readonly property int controlHeight: 40
    readonly property int buttonHeightS: 36
    readonly property int buttonHeightM: 40
    readonly property int buttonHeightL: 44
    readonly property int formLabelWidth: 180
    readonly property int navItemHeight: 40
    readonly property int statusRowHeight: 28
    readonly property int sidebarWidth: 228
    readonly property int sidebarCollapsedWidth: 72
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
    readonly property int cardRadius: 12
    readonly property int rowHeight: 52
    readonly property int rowPaddingX: 16
    readonly property int listLabelWidth: 120
    readonly property color rowHoverColor: Qt.rgba(1, 1, 1, 0.04)
    readonly property int balanceCardHeight: 128
    readonly property int balanceCardRadius: 16

    function withAlpha(c, a) { return Qt.rgba(c.r, c.g, c.b, a) }
    function monoFamily() { return fontMono }
}
