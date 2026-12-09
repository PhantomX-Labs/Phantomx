import SwiftUI
import UIKit

/// Settings: node endpoint, token, network, wallet address, and version.
struct SettingsView: View {
    @EnvironmentObject private var store: WalletStore
    @Environment(\.dismiss) private var dismiss

    @State private var nodeUrl = ""
    @State private var token = ""
    @State private var network: PhantomXNetwork = .regtest
    @State private var saved = false
    @State private var errorText: String?

    private var version: String {
        Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0.1.0"
    }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 16) {
                    PhxCard {
                        VStack(alignment: .leading, spacing: 12) {
                            PhxSectionTitle(text: "Node")
                            TextField("Node RPC URL", text: $nodeUrl)
                                .keyboardType(.URL)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .padding(12)
                                .background(PhxTheme.inputBg)
                                .clipShape(RoundedRectangle(cornerRadius: 10))
                            SecureField("RPC token", text: $token)
                                .padding(12)
                                .background(PhxTheme.inputBg)
                                .clipShape(RoundedRectangle(cornerRadius: 10))
                            Picker("Network", selection: $network) {
                                ForEach(PhantomXNetwork.allCases) { item in
                                    Text(item.displayName).tag(item)
                                }
                            }
                            .tint(PhxTheme.accent)

                            Button {
                                save()
                            } label: {
                                Text("Save").frame(maxWidth: .infinity)
                            }
                            .buttonStyle(.borderedProminent)

                            if saved {
                                Text("Settings saved")
                                    .font(.footnote)
                                    .foregroundStyle(PhxTheme.success)
                            }
                            if let errorText {
                                Text(errorText)
                                    .font(.footnote)
                                    .foregroundStyle(PhxTheme.error)
                            }
                        }
                    }

                    PhxCard {
                        VStack(alignment: .leading, spacing: 8) {
                            PhxSectionTitle(text: "Wallet")
                            PhxSectionTitle(text: "Address")
                            HStack {
                                Text(store.address ?? "")
                                    .font(.phxMono(12))
                                    .foregroundStyle(PhxTheme.text)
                                    .lineLimit(1)
                                    .truncationMode(.middle)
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

                    PhxCard {
                        VStack(alignment: .leading, spacing: 8) {
                            PhxSectionTitle(text: "About")
                            PhxStatusRow(label: "Version", value: version)
                        }
                    }
                }
                .padding(16)
                .frame(maxWidth: 640)
                .frame(maxWidth: .infinity)
            }
            .background(PhxTheme.bg)
            .navigationTitle("Settings")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .navigationBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
            .onAppear {
                nodeUrl = store.config.nodeUrl
                token = store.config.rpcToken
                network = store.config.network
            }
        }
    }

    private func save() {
        guard nodeUrl.hasPrefix("http://") || nodeUrl.hasPrefix("https://") else {
            errorText = "URL must start with http:// or https://"
            return
        }
        store.config.nodeUrl = nodeUrl
        store.config.rpcToken = token
        store.config.network = network
        errorText = nil
        saved = true
    }
}
