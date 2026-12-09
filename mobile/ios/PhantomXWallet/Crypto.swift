import CryptoKit
import Foundation

// MARK: - Hex

enum Hex {
    static func encode(_ bytes: [UInt8]) -> String {
        bytes.map { String(format: "%02x", $0) }.joined()
    }

    static func decode(_ text: String) -> [UInt8]? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.count % 2 == 0 else { return nil }
        var out: [UInt8] = []
        out.reserveCapacity(trimmed.count / 2)
        var index = trimmed.startIndex
        while index < trimmed.endIndex {
            let next = trimmed.index(index, offsetBy: 2)
            guard let byte = UInt8(trimmed[index..<next], radix: 16) else { return nil }
            out.append(byte)
            index = next
        }
        return out
    }
}

// MARK: - Ed25519 (CryptoKit, libsodium-compatible 64-byte secret)

enum Ed25519 {
    static let seedBytes = 32
    static let publicKeyBytes = 32
    static let secretKeyBytes = 64

    struct KeyPair {
        let secretKey: [UInt8]
        let publicKey: [UInt8]
    }

    static func generateKeyPair() -> KeyPair {
        let privateKey = Curve25519.Signing.PrivateKey()
        let seed = [UInt8](privateKey.rawRepresentation)
        let publicKey = [UInt8](privateKey.publicKey.rawRepresentation)
        return KeyPair(secretKey: seed + publicKey, publicKey: publicKey)
    }

    static func publicKey(fromSeed seed: [UInt8]) -> [UInt8]? {
        guard seed.count == seedBytes,
              let key = try? Curve25519.Signing.PrivateKey(rawRepresentation: Data(seed))
        else { return nil }
        return [UInt8](key.publicKey.rawRepresentation)
    }

    static func secretKey(seed: [UInt8], publicKey: [UInt8]) -> [UInt8] {
        seed + publicKey
    }

    static func seed(fromSecretKey secretKey: [UInt8]) -> [UInt8] {
        Array(secretKey.prefix(seedBytes))
    }

    static func publicKey(fromSecretKey secretKey: [UInt8]) -> [UInt8] {
        Array(secretKey.suffix(publicKeyBytes))
    }

    static func sign(message: [UInt8], secretKey: [UInt8]) -> [UInt8]? {
        guard secretKey.count == secretKeyBytes,
              let key = try? Curve25519.Signing.PrivateKey(rawRepresentation: Data(seed(fromSecretKey: secretKey)))
        else { return nil }
        return (try? key.signature(for: Data(message))).map { [UInt8]($0) }
    }

    static func verify(message: [UInt8], signature: [UInt8], publicKey: [UInt8]) -> Bool {
        guard signature.count == 64, publicKey.count == publicKeyBytes,
              let key = try? Curve25519.Signing.PublicKey(rawRepresentation: Data(publicKey))
        else { return false }
        return key.isValidSignature(Data(signature), for: Data(message))
    }
}

// MARK: - SHA-256

enum Hash {
    static func sha256(_ data: [UInt8]) -> [UInt8] {
        [UInt8](SHA256.hash(data: Data(data)))
    }

    static func sha256d(_ data: [UInt8]) -> [UInt8] {
        sha256(sha256(data))
    }
}

// MARK: - Bech32m (ported from the PhantomX core)

enum Bech32m {
    private static let charset = Array("qpzry9x8gf2tvdw0s3jn54khce6mua7l")
    private static let bech32mConst: UInt32 = 0x2bc830a3

    private static func polymod(_ values: [UInt8]) -> UInt32 {
        var chk: UInt32 = 1
        for value in values {
            let top = chk >> 25
            chk = ((chk & 0x1ffffff) << 5) ^ UInt32(value)
            if top & 1 != 0 { chk ^= 0x3b6a57b2 }
            if top & 2 != 0 { chk ^= 0x26508e6d }
            if top & 4 != 0 { chk ^= 0x1ea119fa }
            if top & 8 != 0 { chk ^= 0x3d4233dd }
            if top & 16 != 0 { chk ^= 0x2a1462b3 }
        }
        return chk
    }

    private static func hrpExpand(_ hrp: String) -> [UInt8] {
        var out: [UInt8] = hrp.utf8.map { $0 >> 5 }
        out.append(0)
        out.append(contentsOf: hrp.utf8.map { $0 & 31 })
        return out
    }

    private static func verifyChecksum(hrp: String, data: [UInt8]) -> Bool {
        polymod(hrpExpand(hrp) + data) == bech32mConst
    }

    private static func createChecksum(hrp: String, data: [UInt8]) -> [UInt8] {
        let values = hrpExpand(hrp) + data + [0, 0, 0, 0, 0, 0]
        let pm = polymod(values) ^ bech32mConst
        return (0..<6).map { UInt8((pm >> (5 * (5 - UInt32($0)))) & 31) }
    }

    static func convertBits(_ input: [UInt8], from: Int, to: Int, pad: Bool) -> [UInt8]? {
        var acc = 0
        var bits = 0
        let maxv = (1 << to) - 1
        var out: [UInt8] = []
        for value in input {
            if Int(value) >> from != 0 { return nil }
            acc = (acc << from) | Int(value)
            bits += from
            while bits >= to {
                bits -= to
                out.append(UInt8((acc >> bits) & maxv))
            }
        }
        if pad {
            if bits > 0 { out.append(UInt8((acc << (to - bits)) & maxv)) }
        } else if bits >= from || ((acc << (to - bits)) & maxv) != 0 {
            return nil
        }
        return out
    }

    static func encode(hrp: String, data5: [UInt8]) -> String? {
        let lower = hrp.lowercased()
        guard !lower.isEmpty, lower.count <= 83,
              lower.utf8.allSatisfy({ $0 >= 33 && $0 <= 126 }),
              data5.allSatisfy({ $0 <= 31 })
        else { return nil }
        let checksum = createChecksum(hrp: lower, data: data5)
        var result = lower + "1"
        for value in data5 + checksum { result.append(charset[Int(value)]) }
        return result
    }

    static func decode(_ address: String) -> (hrp: String, data: [UInt8])? {
        var hasLower = false
        var hasUpper = false
        for scalar in address.unicodeScalars {
            guard scalar.value >= 33, scalar.value <= 126 else { return nil }
            if scalar.value >= 97, scalar.value <= 122 { hasLower = true }
            if scalar.value >= 65, scalar.value <= 90 { hasUpper = true }
        }
        if hasLower && hasUpper { return nil }
        let lower = address.lowercased()
        guard let separator = lower.lastIndex(of: "1") else { return nil }
        let hrp = String(lower[..<separator])
        guard !hrp.isEmpty else { return nil }
        let dataPart = lower[lower.index(after: separator)...]
        guard dataPart.count >= 6 else { return nil }
        var data: [UInt8] = []
        for character in dataPart {
            guard let index = charset.firstIndex(of: character) else { return nil }
            data.append(UInt8(index))
        }
        guard verifyChecksum(hrp: hrp, data: data) else { return nil }
        return (hrp, Array(data.dropLast(6)))
    }
}

// MARK: - PhantomX address

enum PhxAddress {
    static let version: UInt8 = 0

    static func encode(network: PhantomXNetwork, publicKey: [UInt8]) -> String? {
        guard publicKey.count == Ed25519.publicKeyBytes,
              let converted = Bech32m.convertBits(publicKey, from: 8, to: 5, pad: true)
        else { return nil }
        return Bech32m.encode(hrp: network.addressHrp, data5: [version] + converted)
    }

    static func decode(network: PhantomXNetwork, address: String) -> [UInt8]? {
        guard let decoded = Bech32m.decode(address),
              decoded.hrp == network.addressHrp,
              decoded.data.first == version,
              let payload = Bech32m.convertBits(Array(decoded.data.dropFirst()), from: 5, to: 8, pad: false),
              payload.count == Ed25519.publicKeyBytes
        else { return nil }
        return payload
    }

    static func scriptPubkey(publicKey: [UInt8]) -> [UInt8] {
        [0x01, 0x20] + Hash.sha256(publicKey)
    }

    static func scriptPubkey(network: PhantomXNetwork, address: String) -> [UInt8]? {
        guard let publicKey = decode(network: network, address: address) else { return nil }
        return scriptPubkey(publicKey: publicKey)
    }
}
