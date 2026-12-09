import Foundation

// MARK: - Transaction v1 model

struct TxInput {
    let txid: [UInt8]
    let vout: UInt32
    var scriptSig: [UInt8] = []
    let sequence: UInt32 = 0xFFFF_FFFF
}

struct TxOutput {
    let amountAtoms: Int64
    let scriptPubkey: [UInt8]
}

struct Tx {
    var version: UInt32 = 1
    var kind: UInt8 = 0
    var inputs: [TxInput]
    var outputs: [TxOutput]
    var locktime: UInt32 = 0
}

// MARK: - Serialization, txid, sighash

struct ByteWriter {
    private(set) var output: [UInt8] = []

    mutating func u8(_ value: UInt8) { output.append(value) }

    mutating func u32(_ value: UInt32) {
        for index in 0..<4 { u8(UInt8((value >> (8 * UInt32(index))) & 0xFF)) }
    }

    mutating func u64(_ value: UInt64) {
        for index in 0..<8 { u8(UInt8((value >> (8 * UInt64(index))) & 0xFF)) }
    }

    mutating func writeBytes(_ value: [UInt8]) {
        u64(UInt64(value.count))
        output.append(contentsOf: value)
    }
}

enum TxCodec {
    static let sighashDomain = "PHX/sighash/v1"

    static func serialize(_ tx: Tx) -> [UInt8] {
        var writer = ByteWriter()
        writer.u32(tx.version)
        writer.u8(tx.kind)
        writer.u32(UInt32(tx.inputs.count))
        for input in tx.inputs {
            writer.writeBytes(input.txid)
            writer.u32(input.vout)
            writer.writeBytes(input.scriptSig)
            writer.u32(input.sequence)
        }
        writer.u32(UInt32(tx.outputs.count))
        for output in tx.outputs {
            writer.u64(UInt64(output.amountAtoms))
            writer.writeBytes(output.scriptPubkey)
        }
        writer.u32(tx.locktime)
        return writer.output
    }

    static func txid(_ tx: Tx) -> [UInt8] {
        Hash.sha256d(serialize(tx))
    }

    static func sighashV1(_ tx: Tx, inputIndex: Int, prevoutScript: [UInt8]) -> [UInt8] {
        var copy = tx
        copy.inputs = tx.inputs.enumerated().map { index, input in
            var updated = input
            updated.scriptSig = index == inputIndex ? prevoutScript : []
            return updated
        }
        return Hash.sha256d(Array(sighashDomain.utf8) + serialize(copy))
    }
}

// MARK: - Wallet transaction builder

enum WalletTxBuilder {
    struct BuiltTx {
        let rawHex: String
        let txidHex: String
        let feeAtoms: Int64
        let changeAtoms: Int64
    }

    static func build(
        utxos: [Utxo],
        destinationScript: [UInt8],
        amountAtoms: Int64,
        feeAtoms: Int64,
        ownScript: [UInt8],
        secretKey: [UInt8]
    ) throws -> BuiltTx {
        guard amountAtoms > 0 else { throw WalletError("Amount must be greater than zero") }
        guard feeAtoms > 0 else { throw WalletError("Fee must be greater than zero") }
        let target = amountAtoms + feeAtoms

        let spendable = utxos.filter { !$0.immature }.sorted { lhs, rhs in
            if lhs.height != rhs.height { return lhs.height < rhs.height }
            if lhs.txid != rhs.txid { return lhs.txid < rhs.txid }
            return lhs.vout < rhs.vout
        }

        var selected: [Utxo] = []
        var total: Int64 = 0
        for utxo in spendable {
            selected.append(utxo)
            total += utxo.amountAtoms
            if total >= target { break }
        }
        guard total >= target else { throw WalletError("Insufficient funds") }

        let inputs = try selected.map { utxo -> TxInput in
            guard let txid = Hex.decode(utxo.txid) else { throw WalletError("Invalid UTXO txid") }
            return TxInput(txid: txid, vout: UInt32(utxo.vout))
        }
        let change = total - target
        var outputs = [TxOutput(amountAtoms: amountAtoms, scriptPubkey: destinationScript)]
        if change > 0 {
            outputs.append(TxOutput(amountAtoms: change, scriptPubkey: ownScript))
        }

        var tx = Tx(inputs: inputs, outputs: outputs)
        let publicKey = Ed25519.publicKey(fromSecretKey: secretKey)
        for index in tx.inputs.indices {
            let sighash = TxCodec.sighashV1(tx, inputIndex: index, prevoutScript: ownScript)
            guard let signature = Ed25519.sign(message: sighash, secretKey: secretKey) else {
                throw WalletError("Signing failed")
            }
            tx.inputs[index].scriptSig = signature + publicKey
        }

        return BuiltTx(
            rawHex: Hex.encode(TxCodec.serialize(tx)),
            txidHex: Hex.encode(TxCodec.txid(tx)),
            feeAtoms: feeAtoms,
            changeAtoms: change
        )
    }
}
