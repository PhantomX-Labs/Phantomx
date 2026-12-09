import SwiftUI
import UIKit

/// Receive: bech32m address with QR code, copy, and share.
struct ReceiveView: View {
    @EnvironmentObject private var store: WalletStore

    var body: some View {
        ScrollView {
            PhxCard {
                VStack(spacing: 16) {
                    PhxSectionTitle(text: "Scan to receive")

                    if let address = store.address, let image = QrCode.image(for: address, size: 240) {
                        Image(uiImage: image)
                            .interpolation(.none)
                            .resizable()
                            .frame(width: 240, height: 240)
                            .padding(12)
                            .background(Color.white)
                            .clipShape(RoundedRectangle(cornerRadius: 12))
                    }

                    Text(store.address ?? "")
                        .font(.phxMono(13))
                        .foregroundStyle(PhxTheme.text)
                        .multilineTextAlignment(.center)

                    Text(store.network.displayName)
                        .font(.caption)
                        .foregroundStyle(PhxTheme.accent)

                    HStack(spacing: 12) {
                        Button {
                            UIPasteboard.general.string = store.address
                        } label: {
                            Label("Copy address", systemImage: "doc.on.doc")
                                .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)

                        ShareLink(item: store.address ?? "") {
                            Label("Share", systemImage: "square.and.arrow.up")
                                .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                    }
                }
                .frame(maxWidth: .infinity)
            }
            .padding(16)
            .frame(maxWidth: 560)
            .frame(maxWidth: .infinity)
        }
        .background(PhxTheme.bg)
    }
}

/// One history row, shared by History and the Overview preview.
struct HistoryRow: View {
    let entry: HistoryEntry

    var body: some View {
        PhxCard {
            HStack(spacing: 12) {
                Image(systemName: entry.spent ? "arrow.up.right" : "arrow.down.left")
                    .font(.headline)
                    .foregroundStyle(entry.spent ? PhxTheme.accentHover : PhxTheme.success)
                    .frame(width: 24)

                VStack(alignment: .leading, spacing: 2) {
                    Text(entry.spent ? "Sent" : "Received")
                        .font(.subheadline.weight(.bold))
                        .foregroundStyle(PhxTheme.text)
                    Text(String(entry.txid.prefix(16)) + "…")
                        .font(.phxMono(11))
                        .foregroundStyle(PhxTheme.textSubtle)
                }

                Spacer()

                VStack(alignment: .trailing, spacing: 2) {
                    Text("\(entry.spent ? "-" : "+")\(Amounts.format(entry.amountAtoms)) PHX")
                        .font(.subheadline.weight(.bold))
                        .foregroundStyle(entry.spent ? PhxTheme.text : PhxTheme.success)
                    Text(entry.inMempool ? "Pending" : "\(entry.confirmations) confirmations")
                        .font(.caption2)
                        .foregroundStyle(PhxTheme.textMuted)
                }
            }
        }
    }
}

/// History: node-reported wallet transactions.
struct HistoryView: View {
    @EnvironmentObject private var store: WalletStore
    @State private var entries: [HistoryEntry] = []
    @State private var errorText: String?

    var body: some View {
        ScrollView {
            VStack(spacing: 8) {
                if entries.isEmpty {
                    VStack(spacing: 12) {
                        Image(systemName: "tray")
                            .font(.system(size: 44))
                            .foregroundStyle(PhxTheme.borderStrong)
                        Text("No transactions yet")
                            .foregroundStyle(PhxTheme.textMuted)
                    }
                    .padding(.top, 80)
                } else {
                    ForEach(entries) { entry in
                        HistoryRow(entry: entry)
                    }
                }
                if let errorText {
                    Text(errorText)
                        .font(.caption)
                        .foregroundStyle(PhxTheme.error)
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
        do {
            let rpc = PhantomXRpc(baseUrl: { store.config.nodeUrl }, token: { store.config.rpcToken })
            entries = try await WalletRpc(rpc: rpc).history(publicKeyHex: Hex.encode(publicKey))
            errorText = nil
        } catch {
            errorText = error.localizedDescription
        }
    }
}
