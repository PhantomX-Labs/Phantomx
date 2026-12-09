import SwiftUI

/// PhantomX mobile wallet foundation (light client).
/// Keys are protected by the Keychain; no seed ever leaves the device.
@main
struct PhantomXWalletApp: App {
    var body: some Scene {
        WindowGroup {
            RootView()
                .preferredColorScheme(.dark)
                .tint(PhxTheme.accent)
        }
    }
}

@MainActor
final class WalletStore: ObservableObject {
    @Published private(set) var hasWallet: Bool
    @Published private(set) var address: String?

    let config: AppConfig
    let repository: WalletRepository

    init() {
        let config = AppConfig()
        let repository = WalletRepository(config: config)
        self.config = config
        self.repository = repository
        self.hasWallet = repository.hasWallet()
        self.address = repository.address()
    }

    func refresh() {
        hasWallet = repository.hasWallet()
        address = repository.address()
    }

    var network: PhantomXNetwork { config.network }
}

struct RootView: View {
    @StateObject private var store = WalletStore()

    var body: some View {
        Group {
            if store.hasWallet {
                MainView()
            } else {
                OnboardingView()
            }
        }
        .environmentObject(store)
        .phxScreen()
    }
}
