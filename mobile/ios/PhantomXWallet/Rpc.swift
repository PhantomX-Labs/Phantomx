import Foundation

struct RpcError: LocalizedError {
    let message: String
    let code: Int
    var errorDescription: String? { message }
}

/// Minimal PhantomX JSON-RPC client over HTTP Basic auth (admin:<token>).
final class PhantomXRpc {
    private let baseUrl: () -> String
    private let token: () -> String
    private let session: URLSession

    init(baseUrl: @escaping () -> String,
         token: @escaping () -> String,
         session: URLSession = .shared) {
        self.baseUrl = baseUrl
        self.token = token
        self.session = session
    }

    func call(_ method: String, params: [String: Any] = [:]) async throws -> [String: Any] {
        guard let url = URL(string: baseUrl()) else {
            throw RpcError(message: "Invalid node URL", code: 0)
        }
        var request = URLRequest(url: url)
        request.httpMethod = "POST"
        request.timeoutInterval = 20
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        let credentials = Data("admin:\(token())".utf8).base64EncodedString()
        request.setValue("Basic \(credentials)", forHTTPHeaderField: "Authorization")
        request.httpBody = try JSONSerialization.data(withJSONObject: [
            "id": "ios",
            "method": method,
            "params": params
        ])

        let (data, response) = try await session.data(for: request)
        if let http = response as? HTTPURLResponse, !(200...299).contains(http.statusCode) {
            throw RpcError(message: "HTTP \(http.statusCode)", code: http.statusCode)
        }
        guard let json = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            throw RpcError(message: "Invalid RPC response", code: 0)
        }
        if let error = json["error"] as? [String: Any] {
            throw RpcError(message: error["message"] as? String ?? "RPC error",
                           code: error["code"] as? Int ?? 0)
        }
        return json["result"] as? [String: Any] ?? [:]
    }

    func blockCount() async throws -> Int64 {
        let result = try await call("getblockcount")
        return Int64(result["block_count"] as? String ?? "") ?? -1
    }

    func connectionCount() async throws -> Int64 {
        let result = try await call("getconnectioncount")
        return Int64(result["count"] as? String ?? "") ?? 0
    }
}

// MARK: - Typed wallet models

struct Balance {
    let atoms: Int64
    let spendableAtoms: Int64
    let immatureAtoms: Int64
}

struct HistoryEntry: Identifiable {
    let txid: String
    let vout: Int
    let amountAtoms: Int64
    let feeAtoms: Int64
    let height: Int
    let confirmations: Int
    let spent: Bool
    let inMempool: Bool

    var id: String { "\(txid):\(vout)" }
}

struct Utxo: Identifiable {
    let txid: String
    let vout: Int
    let amountAtoms: Int64
    let scriptPubkeyHex: String
    let height: Int
    let immature: Bool
    let confirmations: Int

    var id: String { "\(txid):\(vout)" }
}

/// Typed wallet-facing calls on top of PhantomXRpc.
final class WalletRpc {
    private let rpc: PhantomXRpc

    init(rpc: PhantomXRpc) { self.rpc = rpc }

    func balance(publicKeyHex: String) async throws -> Balance {
        let result = try await rpc.call("getbalance", params: ["public_key_hex": publicKeyHex])
        return Balance(
            atoms: Int64(result["atoms"] as? String ?? "0") ?? 0,
            spendableAtoms: Int64(result["spendable_atoms"] as? String ?? "0") ?? 0,
            immatureAtoms: Int64(result["immature_atoms"] as? String ?? "0") ?? 0
        )
    }

    func history(publicKeyHex: String) async throws -> [HistoryEntry] {
        let result = try await rpc.call("listtransactions", params: ["public_key_hex": publicKeyHex])
        let items = Self.jsonArray(result["history_json"] as? String)
        return items.map { item in
            HistoryEntry(
                txid: item["txid"] as? String ?? "",
                vout: item["vout"] as? Int ?? 0,
                amountAtoms: Int64(item["amount"] as? String ?? "0") ?? 0,
                feeAtoms: Int64(item["fee"] as? String ?? "0") ?? 0,
                height: item["height"] as? Int ?? 0,
                confirmations: item["confirmations"] as? Int ?? 0,
                spent: item["spent"] as? Bool ?? false,
                inMempool: item["in_mempool"] as? Bool ?? false
            )
        }
    }

    func utxos(publicKeyHex: String) async throws -> [Utxo] {
        let result = try await rpc.call("getutxos", params: ["public_key_hex": publicKeyHex])
        let items = Self.jsonArray(result["utxos_json"] as? String)
        return items.map { item in
            Utxo(
                txid: item["txid"] as? String ?? "",
                vout: item["vout"] as? Int ?? 0,
                amountAtoms: Int64(item["amount"] as? String ?? "0") ?? 0,
                scriptPubkeyHex: item["script_pubkey_hex"] as? String ?? "",
                height: item["height"] as? Int ?? 0,
                immature: item["immature"] as? Bool ?? false,
                confirmations: item["confirmations"] as? Int ?? 0
            )
        }
    }

    private static func jsonArray(_ text: String?) -> [[String: Any]] {
        guard let text, let data = text.data(using: .utf8),
              let parsed = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]]
        else { return [] }
        return parsed
    }
}
