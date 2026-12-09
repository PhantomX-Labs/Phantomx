package org.phantomx.wallet.tx

import org.phantomx.wallet.crypto.Ed25519
import org.phantomx.wallet.crypto.Hex
import org.phantomx.wallet.data.Utxo

/**
 * Builds and signs a single-account send transaction, mirroring
 * `TransactionBuilder::build_and_sign` from the core.
 */
object WalletTxBuilder {
    data class BuiltTx(
        val rawHex: String,
        val txidHex: String,
        val feeAtoms: Long,
        val changeAtoms: Long
    )

    fun build(
        utxos: List<Utxo>,
        destinationScript: ByteArray,
        amountAtoms: Long,
        feeAtoms: Long,
        ownScript: ByteArray,
        secretKey: ByteArray
    ): BuiltTx {
        require(amountAtoms > 0) { "Amount must be greater than zero" }
        require(feeAtoms > 0) { "Fee must be greater than zero" }
        val target = amountAtoms + feeAtoms
        require(target > 0) { "Amount overflow" }

        val spendable = utxos
            .filter { !it.immature }
            .sortedWith(compareBy({ it.height }, { it.txid }, { it.vout }))

        val selected = ArrayList<Utxo>()
        var total = 0L
        for (utxo in spendable) {
            selected.add(utxo)
            total += utxo.amountAtoms
            if (total >= target) break
        }
        require(total >= target) { "Insufficient funds" }

        val inputs = selected.map {
            TxInput(txid = Hex.decode(it.txid) ?: throw IllegalArgumentException("Invalid UTXO txid"), vout = it.vout)
        }.toMutableList()
        val change = total - target
        val outputs = buildList {
            add(TxOutput(amountAtoms, destinationScript))
            if (change > 0) add(TxOutput(change, ownScript))
        }
        val tx = Tx(inputs = inputs, outputs = outputs)

        val publicKey = Ed25519.publicKeyFromSecretKey(secretKey)
        for (index in inputs.indices) {
            val sighash = TxCodec.sighashV1(tx, index, ownScript)
            val signature = Ed25519.sign(sighash, secretKey)
            inputs[index].scriptSig = signature + publicKey
        }

        return BuiltTx(
            rawHex = Hex.encode(TxCodec.serialize(tx)),
            txidHex = Hex.encode(TxCodec.txid(tx)),
            feeAtoms = feeAtoms,
            changeAtoms = change
        )
    }
}
