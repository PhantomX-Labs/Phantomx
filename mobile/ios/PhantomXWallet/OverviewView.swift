import SwiftUI
import UIKit

/// Overview: balance hero, address, quick actions, wallet status, and a
/// short recent-activity list.
struct OverviewView: View {
    @EnvironmentObject private var store: WalletStore
    @Binding var selectedTab: Int

    @State private var balance: Balance?
    @State private var height: Int64 = -1
    @State private var peers: Int64 = 0
    @State private var online = false
    @State private var recent: [HistoryEntry] = []
    @State private var errorText: String?

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                PhxCard {
                    VStack(alignment: .leading, spacing: 6) {
                        PhxSectionTitle(text: "Balance")
                        Text(balance.map { "\(Amounts.format($0.atoms)) PHX" } ?? "0 PHX")
                            .font(.system(size: 34, weight: .bold))
                            .foregroundStyle(PhxTheme.text)
                        Text("Spendable \(Amounts.format(balance?.spendableAtoms ?? 0)) PHX · Immature \(Amounts.format(balance?.immatureAtoms ?? 0)) PHX")
                            .font(.footnote)
                            .foregroundStyle(PhxTheme.textMuted)

                        Divider().overlay(PhxTheme.border).padding(.vertical, 10)

                        PhxSectionTitle(text: "Address")
                        HStack {
                            Text(middleEllipsis(store.address ?? "No wallet", left: 12, right: 8))
                                .font(.phxMono(13))
                                .foregroundStyle(PhxTheme.text)
                                .lineLimit(1)
                            Spacer()
                            Button {
                                UIPasteboard.general.string = store.address
                            } label: {
                                Image(systemName: "doc.on.doc")
                            }
                            .buttonStyle(.borderless)
                        }
                    }
                }

                HStack(spacing: 12) {
                    Button {
                        selectedTab = 1
                    } label: {
                        Label("Receive", systemImage: "arrow.down.left")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.bordered)

                    Button {
                        selectedTab = 2
                    } label: {
                        Label("Send", systemImage: "arrow.up.right")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                }

                PhxCard {
                    VStack(alignment: .leading, spacing: 10) {
                        PhxSectionTitle(text: "Wallet status")
                        PhxStatusRow(
                            label: "Node",
                            value: online ? "Online" : "Offline",
                            valueColor: online ? PhxTheme.success : PhxTheme.error
                        )
                        PhxStatusRow(label: "Block height", value: height >= 0 ? "\(height)" : "—")
                        PhxStatusRow(label: "Peers", value: "\(peers)")
                        PhxStatusRow(label: "Network", value: store.network.displayName, valueColor: PhxTheme.accent)
                    }
                }

                HStack {
                    Text("Recent activity")
                        .font(.headline)
                        .foregroundStyle(PhxTheme.text)
                    Spacer()
                    Button("View all") { selectedTab = 3 }
                        .buttonStyle(.borderless)
                }

                if recent.isEmpty {
                    Text("No transactions yet")
                        .font(.footnote)
                        .foregroundStyle(PhxTheme.textMuted)
                        .frame(maxWidth: .infinity, alignment: .leading)
                } else {
                    ForEach(recent) { entry in
                        HistoryRow(entry: entry)
                    }
                }

                if let errorText {
                    Text(errorText)
                        .font(.caption)
                        .foregroundStyle(PhxTheme.error)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
            }
            .padding(16)
            .frame(maxWidth: 640)
            .frame(maxWidth: .infinity)
        }
        .background(PhxTheme.bg)
        .refreshable { await refresh() }
        .task { await refresh() }
    }

    @MainActor
    private func refresh() async {
        guard let publicKey = store.repository.publicKey() else { return }
        let publicHex = Hex.encode(publicKey)
        do {
            let rpc = PhantomXRpc(baseUrl: { store.config.nodeUrl }, token: { store.config.rpcToken })
            let wallet = WalletRpc(rpc: rpc)
            balance = try await wallet.balance(publicKeyHex: publicHex)
            height = try await rpc.blockCount()
            peers = try await rpc.connectionCount()
            recent = Array(try await wallet.history(publicKeyHex: publicHex).prefix(3))
            online = true
            errorText = nil
        } catch {
            online = false
            errorText = error.localizedDescription
        }
    }
}
