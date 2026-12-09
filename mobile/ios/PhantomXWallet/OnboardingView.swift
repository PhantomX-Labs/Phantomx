import SwiftUI
import UIKit

/// First-run flow: create a wallet (one-time hex backup) or import an
/// existing 64-byte secret hex.
struct OnboardingView: View {
    @EnvironmentObject private var store: WalletStore
    @State private var backupHex: String?
    @State private var showImport = false
    @State private var importHex = ""
    @State private var saved = false
    @State private var copied = false
    @State private var error: String?

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Image(systemName: "creditcard.fill")
                    .font(.system(size: 52))
                    .foregroundStyle(PhxTheme.accent)
                    .padding(.top, 24)

                Text("Welcome to PhantomX Wallet")
                    .font(.title2.weight(.bold))
                    .foregroundStyle(PhxTheme.text)

                Text("Create a new wallet or import an existing backup. Your keys stay on this device.")
                    .font(.subheadline)
                    .foregroundStyle(PhxTheme.textMuted)
                    .multilineTextAlignment(.center)

                if let backupHex {
                    backupSection(backupHex)
                } else if showImport {
                    importSection
                } else {
                    choiceSection
                }
            }
            .padding(24)
            .frame(maxWidth: 560)
            .frame(maxWidth: .infinity)
        }
        .background(PhxTheme.bg)
    }

    private var choiceSection: some View {
        VStack(spacing: 12) {
            Button {
                do {
                    backupHex = try store.repository.create()
                } catch {
                        self.error = error.localizedDescription
                }
            } label: {
                Text("Create new wallet")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)

            Button {
                showImport = true
            } label: {
                Text("Import from hex backup")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.bordered)
            .controlSize(.large)

            if let error {
                Text(error).font(.footnote).foregroundStyle(PhxTheme.error)
            }
        }
        .padding(.top, 16)
    }

    private func backupSection(_ secret: String) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            PhxCard {
                HStack(alignment: .top, spacing: 12) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundStyle(PhxTheme.warning)
                    Text("Write down this 64-byte secret hex and keep it offline. Anyone with it can spend your funds. It will not be shown again.")
                        .font(.footnote)
                        .foregroundStyle(PhxTheme.textMuted)
                }
            }

            PhxCard {
                VStack(alignment: .leading, spacing: 8) {
                    PhxSectionTitle(text: "Your backup")
                    Text(secret)
                        .font(.phxMono(13))
                        .foregroundStyle(PhxTheme.text)
                        .textSelection(.enabled)
                    Button {
                        UIPasteboard.general.string = secret
                        copied = true
                    } label: {
                        Label(copied ? "Copied" : "Copy", systemImage: "doc.on.doc")
                    }
                    .buttonStyle(.borderless)
                }
            }

            Toggle("I have saved my backup somewhere safe", isOn: $saved)
                .foregroundStyle(PhxTheme.text)

            Button {
                store.refresh()
            } label: {
                Text("Continue").frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
            .disabled(!saved)
        }
        .padding(.top, 16)
    }

    private var importSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            PhxCard {
                VStack(alignment: .leading, spacing: 8) {
                    PhxSectionTitle(text: "Secret hex")
                    TextEditor(text: $importHex)
                        .font(.phxMono(13))
                        .frame(minHeight: 96)
                        .scrollContentBackground(.hidden)
                        .foregroundStyle(PhxTheme.text)
                    if let error {
                        Text(error).font(.footnote).foregroundStyle(PhxTheme.error)
                    }
                }
            }

            Button {
                error = nil
                do {
                    try store.repository.importSecretHex(importHex)
                    store.refresh()
                } catch {
                    self.error = error.localizedDescription
                }
            } label: {
                Text("Import wallet").frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
        }
        .padding(.top, 16)
    }
}
