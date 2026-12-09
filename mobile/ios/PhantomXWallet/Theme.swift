import SwiftUI

/// PhantomX design tokens, aligned with apps/phantomx-qt/qml/Theme.qml
/// and the Android wallet.
enum PhxTheme {
    static let bg = Color(hex: 0x0E0D12)
    static let surface = Color(hex: 0x17151E)
    static let surfaceRaised = Color(hex: 0x1F1C29)
    static let inputBg = Color(hex: 0x14121A)
    static let border = Color(hex: 0x2A2635)
    static let borderStrong = Color(hex: 0x3A3448)
    static let text = Color(hex: 0xEDEBF2)
    static let textMuted = Color(hex: 0x9A95A8)
    static let textSubtle = Color(hex: 0x7E798B)
    static let accent = Color(hex: 0x8B5CF6)
    static let accentHover = Color(hex: 0xA78BFA)
    static let accentPressed = Color(hex: 0x7C4FE0)
    static let deepPurple = Color(hex: 0x2D1F4A)
    static let success = Color(hex: 0x22C55E)
    static let warning = Color(hex: 0xF59E0B)
    static let error = Color(hex: 0xEF4444)
    static let info = Color(hex: 0x8B78FF)
    static let qrBackground = Color.white

    static let radius: CGFloat = 16
    static let spacing: CGFloat = 16
}

extension Color {
    init(hex: UInt32) {
        self.init(
            .sRGB,
            red: Double((hex >> 16) & 0xFF) / 255.0,
            green: Double((hex >> 8) & 0xFF) / 255.0,
            blue: Double(hex & 0xFF) / 255.0,
            opacity: 1.0
        )
    }
}

extension Font {
    static func phxMono(_ size: CGFloat) -> Font {
        .system(size: size, weight: .regular, design: .monospaced)
    }
}

/// Rounded card matching PhxCard on Android.
struct PhxCard<Content: View>: View {
    private let content: Content

    init(@ViewBuilder content: () -> Content) {
        self.content = content()
    }

    var body: some View {
        content
            .padding(20)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(PhxTheme.surface)
            .clipShape(RoundedRectangle(cornerRadius: PhxTheme.radius, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: PhxTheme.radius, style: .continuous)
                    .stroke(PhxTheme.border, lineWidth: 1)
            )
    }
}

/// Label/value row used by the status and settings cards.
struct PhxStatusRow: View {
    let label: String
    let value: String
    var valueColor: Color = PhxTheme.text

    var body: some View {
        HStack {
            Text(label).foregroundStyle(PhxTheme.textMuted)
            Spacer()
            Text(value).foregroundStyle(valueColor)
        }
        .font(.subheadline)
    }
}

struct PhxSectionTitle: View {
    let text: String

    var body: some View {
        Text(text.uppercased())
            .font(.caption.weight(.semibold))
            .foregroundStyle(PhxTheme.textMuted)
            .frame(maxWidth: .infinity, alignment: .leading)
    }
}

struct PhxScreenBackground: ViewModifier {
    func body(content: Content) -> some View {
        content
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(PhxTheme.bg.ignoresSafeArea())
            .preferredColorScheme(.dark)
    }
}

extension View {
    func phxScreen() -> some View { modifier(PhxScreenBackground()) }
}

/// Middle-ellipsis helper matching the Android wallet.
func middleEllipsis(_ text: String, left: Int, right: Int) -> String {
    guard text.count > left + right + 3 else { return text }
    return String(text.prefix(left)) + "…" + String(text.suffix(right))
}
