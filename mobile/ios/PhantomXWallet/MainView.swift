import SwiftUI

/// Shell with the same four sections and settings action as the Android app.
struct MainView: View {
    @EnvironmentObject private var store: WalletStore
    @State private var selectedTab = 0
    @State private var showSettings = false

    var body: some View {
        TabView(selection: $selectedTab) {
            TabScreen(title: "Overview", showSettings: $showSettings) {
                OverviewView(selectedTab: $selectedTab)
            }
            .tabItem { Label("Overview", systemImage: "square.grid.2x2") }
            .tag(0)

            TabScreen(title: "Receive", showSettings: $showSettings) {
                ReceiveView()
            }
            .tabItem { Label("Receive", systemImage: "arrow.down.left") }
            .tag(1)

            TabScreen(title: "Send", showSettings: $showSettings) {
                SendView()
            }
            .tabItem { Label("Send", systemImage: "arrow.up.right") }
            .tag(2)

            TabScreen(title: "History", showSettings: $showSettings) {
                HistoryView()
            }
            .tabItem { Label("History", systemImage: "clock") }
            .tag(3)
        }
        .tint(PhxTheme.accent)
        .sheet(isPresented: $showSettings) {
            SettingsView()
                .environmentObject(store)
        }
    }
}

/// Navigation stack + title + settings action shared by every tab.
struct TabScreen<Content: View>: View {
    let title: String
    @Binding var showSettings: Bool
    private let content: Content

    init(title: String, showSettings: Binding<Bool>, @ViewBuilder content: () -> Content) {
        self.title = title
        self._showSettings = showSettings
        self.content = content()
    }

    var body: some View {
        NavigationStack {
            content
                .navigationTitle(title)
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .navigationBarTrailing) {
                        Button {
                            showSettings = true
                        } label: {
                            Image(systemName: "slider.horizontal.3")
                        }
                    }
                }
                .toolbarBackground(PhxTheme.bg, for: .navigationBar)
        }
    }
}
