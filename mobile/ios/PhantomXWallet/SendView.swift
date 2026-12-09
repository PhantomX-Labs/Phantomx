import SwiftUI
import UIKit

/// Send: destination (scan/paste), amount, confirmation-target fee presets,
/// review sheet, and signed submit.
struct SendView: View {
    @EnvironmentObject private var store: WalletStore

    @State private var destination = ""
    @State private var amountText = ""
    @State private var feeTarget = 1
    @State private var showScanner = false
    @State private var review: WalletTxBuilder.BuiltTx?
    @State private var reviewDetails: (destination: String, amount: Int64, fee: Int64)?
    @State private var showReview = false
    @State private var preparing = false
    @State private var submitting = false
    @State private var resultTxid: String?
    @State private var errorText: String?

    /// App-level presets: the protocol fee is a flat amount, not a rate.
    private let feePresets: [(label: String, atoms: Int64)] = [
        ("2 conf", 200_000),
        ("4 conf", 100_000),
        ("6 conf", 50_000)
    ]

    private var selectedFee: Int64 { feePresets[feeTarget].atoms }

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                PhxCard {
                    VStack(alignment: .leading, spacing: 12) {
                        HStack {
                            TextField("Recipient address", text: $destination)
                                .font(.phxMono(13))
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                            Button {
                                showScanner = true
                            } label: {
                                Image(systemName: "qrcode.viewfinder")
                            }
                            .buttonStyle(.borderless)
                        }
                        .padding(12)
                        .background(PhxTheme.inputBg)
                        .clipShape(RoundedRectangle(cornerRadius: 10))

                        HStack {
                            TextField("Amount (PHX)", text: $amountText)
                                .keyboardType(.decimalPad)
                            Button("MAX") {
                                Task { await fillMax() }
                            }
                            .buttonStyle(.borderless)
                        }
                        .padding(12)
                        .background(PhxTheme.inputBg)
                        .clipShape(RoundedRectangle(cornerRadius: 10))

                        PhxSectionTitle(text: "Fee target")
                        Picker("Fee target", selection: $feeTarget) {
                            ForEach(feePresets.indices, id: \.self) { index in
                                Text(feePresets[index].label).tag(index)
                            }
                        }
                        .pickerStyle(.segmented)

                        Button {
                            Task { await prepare() }
                        } label: {
                            Group {
                                if preparing {
                                    ProgressView()
                                } else {
                                    Text("Review & send")
                                }
                            }
                            .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.large)
                        .disabled(preparing)

                        if let errorText {
                            Text(errorText)
                                .font(.footnote)
                                .foregroundStyle(PhxTheme.error)
                        }
                    }
                }

                if let resultTxid {
                    PhxCard {
                        VStack(alignment: .leading, spacing: 8) {
                            Text("Transaction submitted")
                                .font(.headline)
                                .foregroundStyle(PhxTheme.success)
                            Text(resultTxid)
                                .font(.phxMono(11))
                                .foregroundStyle(PhxTheme.textMuted)
                                .textSelection(.enabled)
                            Button {
                                UIPasteboard.general.string = resultTxid
                            } label: {
                                Label("Copy txid", systemImage: "doc.on.doc")
                            }
                            .buttonStyle(.borderless)
                        }
                    }
                }
            }
            .padding(16)
            .frame(maxWidth: 640)
            .frame(maxWidth: .infinity)
        }
        .background(PhxTheme.bg)
        .sheet(isPresented: $showScanner) {
            QrScannerView { code in
                destination = code
            }
            .ignoresSafeArea()
        }
        .sheet(isPresented: $showReview) {
            if let review, let details = reviewDetails {
                ReviewSheet(
                    destination: details.destination,
                    amount: details.amount,
                    fee: details.fee,
                    submitting: submitting
                ) {
                    submit(review.rawHex)
                }
                .presentationDetents([.medium])
            }
        }
    }

    @MainActor
    private func fillMax() async {
        guard let publicKey = store.repository.publicKey() else { return }
        do {
            let rpc = PhantomXRpc(baseUrl: { store.config.nodeUrl }, token: { store.config.rpcToken })
            let balance = try await WalletRpc(rpc: rpc).balance(publicKeyHex: Hex.encode(publicKey))
            let value = balance.spendableAtoms - selectedFee
            if value > 0 { amountText = Amounts.format(value) }
        } catch {
            errorText = error.localizedDescription
        }
    }

    @MainActor
    private func prepare() async {
        errorText = nil
        guard let amount = Amounts.parse(amountText), amount > 0 else {
            errorText = "Invalid amount"
            return
        }
        guard let script = PhxAddress.scriptPubkey(network: store.network, address: destination) else {
            errorText = "Invalid destination address for this network"
            return
        }
        guard let secretHex = store.repository.secretHex(),
              let secret = Hex.decode(secretHex),
              let publicKey = store.repository.publicKey()
        else {
            errorText = "No wallet available"
            return
        }
        let ownScript = PhxAddress.scriptPubkey(publicKey: publicKey)
        preparing = true
        defer { preparing = false }
        do {
            let rpc = PhantomXRpc(baseUrl: { store.config.nodeUrl }, token: { store.config.rpcToken })
            let utxos = try await WalletRpc(rpc: rpc).utxos(publicKeyHex: Hex.encode(publicKey))
            let built = try WalletTxBuilder.build(
                utxos: utxos,
                destinationScript: script,
                amountAtoms: amount,
                feeAtoms: selectedFee,
                ownScript: ownScript,
                secretKey: secret
            )
            review = built
            reviewDetails = (destination, amount, selectedFee)
            showReview = true
        } catch {
            errorText = error.localizedDescription
        }
    }

    private func submit(_ rawHex: String) {
        submitting = true
        Task { @MainActor in
            defer {
                submitting = false
                showReview = false
            }
            do {
                let rpc = PhantomXRpc(baseUrl: { store.config.nodeUrl }, token: { store.config.rpcToken })
                let result = try await rpc.call("sendrawtransaction", params: ["hex": rawHex])
                resultTxid = result["txid"] as? String
                destination = ""
                amountText = ""
            } catch {
                errorText = error.localizedDescription
            }
        }
    }
}

private struct ReviewSheet: View {
    let destination: String
    let amount: Int64
    let fee: Int64
    let submitting: Bool
    let onConfirm: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Review transaction")
                .font(.title3.weight(.bold))
                .foregroundStyle(PhxTheme.text)
            PhxSectionTitle(text: "To")
            Text(destination)
                .font(.phxMono(12))
                .foregroundStyle(PhxTheme.text)
                .lineLimit(2)
            PhxStatusRow(label: "Amount", value: "\(Amounts.format(amount)) PHX")
            PhxStatusRow(label: "Fee", value: "\(Amounts.format(fee)) PHX")
            Divider().overlay(PhxTheme.border)
            PhxStatusRow(label: "Total", value: "\(Amounts.format(amount + fee)) PHX", valueColor: PhxTheme.accentHover)

            Button {
                onConfirm()
            } label: {
                Group {
                    if submitting {
                        ProgressView()
                    } else {
                        Text("Confirm & send")
                    }
                }
                .frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
            .disabled(submitting)
            .padding(.top, 8)
        }
        .padding(24)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(PhxTheme.surface)
    }
}
