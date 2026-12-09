import Foundation
import Security

enum PhantomXNetwork: String, CaseIterable, Identifiable {
    case regtest
    case testnet
    case mainnet

    var id: String { rawValue }

    var displayName: String {
        switch self {
        case .regtest: return "Regtest"
        case .testnet: return "Testnet"
        case .mainnet: return "Mainnet"
        }
    }

    /// Must match the node network: rphx / tphx / phantomx.
    var addressHrp: String {
        switch self {
        case .regtest: return "rphx"
        case .testnet: return "tphx"
        case .mainnet: return "phantomx"
        }
    }
}

struct WalletError: LocalizedError {
    let message: String
    init(_ message: String) { self.message = message }
    var errorDescription: String? { message }
}

final class AppConfig {
    private let defaults = UserDefaults.standard
    private enum Keys {
        static let network = "network"
        static let nodeUrl = "node_url"
        static let rpcToken = "rpc_token"
    }

    // iOS simulator reaches the host through localhost.
    static let defaultNodeUrl = "http://127.0.0.1:28740"
    static let defaultRpcToken = "local-dev-token"

    var network: PhantomXNetwork {
        get { PhantomXNetwork(rawValue: defaults.string(forKey: Keys.network) ?? "") ?? .regtest }
        set { defaults.set(newValue.rawValue, forKey: Keys.network) }
    }

    var nodeUrl: String {
        get { defaults.string(forKey: Keys.nodeUrl) ?? Self.defaultNodeUrl }
        set { defaults.set(newValue.trimmingCharacters(in: .whitespaces), forKey: Keys.nodeUrl) }
    }

    var rpcToken: String {
        get { defaults.string(forKey: Keys.rpcToken) ?? Self.defaultRpcToken }
        set { defaults.set(newValue, forKey: Keys.rpcToken) }
    }
}

/// Stores the wallet secret in the Keychain (never in UserDefaults).
final class KeychainWalletStore {
    private let service = "org.phantomx.wallet"
    private let account = "default-secret"

    private func baseQuery() -> [String: Any] {
        [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account
        ]
    }

    func hasWallet() -> Bool { load() != nil }

    func save(_ secretHex: String) throws {
        SecItemDelete(baseQuery() as CFDictionary)
        var query = baseQuery()
        query[kSecValueData as String] = Data(secretHex.utf8)
        query[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
        let status = SecItemAdd(query as CFDictionary, nil)
        guard status == errSecSuccess else {
            throw WalletError("Keychain save failed (\(status))")
        }
    }

    func load() -> String? {
        var query = baseQuery()
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var item: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &item) == errSecSuccess,
              let data = item as? Data,
              let text = String(data: data, encoding: .utf8)
        else { return nil }
        return text
    }

    func clear() {
        SecItemDelete(baseQuery() as CFDictionary)
    }
}

/// Single-account mobile wallet: 64-byte secret (seed || public key).
final class WalletRepository {
    private let store: KeychainWalletStore
    private let config: AppConfig

    init(store: KeychainWalletStore = KeychainWalletStore(), config: AppConfig = AppConfig()) {
        self.store = store
        self.config = config
    }

    var network: PhantomXNetwork { config.network }

    func hasWallet() -> Bool { store.hasWallet() }

    /// Creates a wallet and returns the 64-byte secret hex for one-time backup.
    func create() throws -> String {
        let keyPair = Ed25519.generateKeyPair()
        let secretHex = Hex.encode(keyPair.secretKey)
        try store.save(secretHex)
        return secretHex
    }

    func importSecretHex(_ input: String) throws {
        guard let bytes = Hex.decode(input) else { throw WalletError("Invalid hex") }
        guard bytes.count == Ed25519.secretKeyBytes else {
            throw WalletError("Backup must be 64 bytes (128 hex characters)")
        }
        let seed = Ed25519.seed(fromSecretKey: bytes)
        let provided = Ed25519.publicKey(fromSecretKey: bytes)
        guard let derived = Ed25519.publicKey(fromSeed: seed), derived == provided else {
            throw WalletError("Public key does not match the seed")
        }
        try store.save(Hex.encode(bytes))
    }

    func secretHex() -> String? { store.load() }

    func publicKey() -> [UInt8]? {
        guard let secret = store.load(), let bytes = Hex.decode(secret),
              bytes.count == Ed25519.secretKeyBytes
        else { return nil }
        return Ed25519.publicKey(fromSecretKey: bytes)
    }

    func address() -> String? {
        guard let publicKey = publicKey() else { return nil }
        return PhxAddress.encode(network: config.network, publicKey: publicKey)
    }

    func reset() { store.clear() }
}

// MARK: - Amount helpers

enum Amounts {
    static let atomsPerPhx: Int64 = 100_000_000

    static func format(_ atoms: Int64) -> String {
        let negative = atoms < 0
        let value = negative ? -atoms : atoms
        let whole = value / atomsPerPhx
        let fraction = value % atomsPerPhx
        var fractionText = String(format: "%08lld", fraction)
        while fractionText.hasSuffix("0") { fractionText.removeLast() }
        let body = fractionText.isEmpty ? "\(whole)" : "\(whole).\(fractionText)"
        return negative ? "-\(body)" : body
    }

    static func parse(_ text: String) -> Int64? {
        let trimmed = text.trimmingCharacters(in: .whitespaces)
        guard !trimmed.isEmpty else { return nil }
        let negative = trimmed.hasPrefix("-")
        let unsigned = negative ? String(trimmed.dropFirst()) : trimmed
        let parts = unsigned.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count <= 2, let whole = Int64(parts[0]) else { return nil }
        var fraction: Int64 = 0
        if parts.count == 2 {
            let digits = String(parts[1])
            guard digits.count <= 8, digits.allSatisfy({ $0.isNumber }) else { return nil }
            fraction = Int64(digits.padding(toLength: 8, withPad: "0", startingAt: 0)) ?? 0
        }
        let atoms = whole * atomsPerPhx + fraction
        return negative ? -atoms : atoms
    }
}
