package org.phantomx.wallet.tx

import java.io.ByteArrayOutputStream
import java.security.MessageDigest

/**
 * Canonical transaction serialization, txid, and v1 sighash, ported from
 * `src/primitives/transaction.cpp` and `src/utxo/validation.cpp`.
 *
 * sighash = SHA256d("PHX/sighash/v1" || serialize(tx with all script_sigs
 * cleared except the input being signed, which carries its prevout script)).
 */
object TxCodec {
    const val SIGHASH_DOMAIN = "PHX/sighash/v1"

    fun serialize(tx: Tx): ByteArray {
        val writer = ByteWriter()
        writer.u32(tx.version)
        writer.u8(tx.kind)
        writer.u32(tx.inputs.size.toLong())
        for (input in tx.inputs) {
            writer.bytes(input.txid)
            writer.u32(input.vout.toLong())
            writer.bytes(input.scriptSig)
            writer.u32(input.sequence)
        }
        writer.u32(tx.outputs.size.toLong())
        for (output in tx.outputs) {
            writer.u64(output.amountAtoms)
            writer.bytes(output.scriptPubkey)
        }
        writer.u32(tx.locktime)
        return writer.toByteArray()
    }

    fun sha256d(data: ByteArray): ByteArray {
        val digest = MessageDigest.getInstance("SHA-256")
        return digest.digest(digest.digest(data))
    }

    fun txid(tx: Tx): ByteArray = sha256d(serialize(tx))

    fun sighashV1(tx: Tx, inputIndex: Int, prevoutScript: ByteArray): ByteArray {
        val inputs = tx.inputs.mapIndexed { index, input ->
            input.copy(
                scriptSig = if (index == inputIndex) prevoutScript else ByteArray(0)
            )
        }
        val preimage = SIGHASH_DOMAIN.toByteArray(Charsets.US_ASCII) +
            serialize(tx.copy(inputs = inputs))
        return sha256d(preimage)
    }

    private class ByteWriter {
        private val out = ByteArrayOutputStream()

        fun u8(value: Int) {
            out.write(value and 0xFF)
        }

        fun u32(value: Long) {
            for (i in 0..3) u8((value shr (8 * i)).toInt())
        }

        fun u64(value: Long) {
            for (i in 0..7) u8((value shr (8 * i)).toInt())
        }

        fun bytes(value: ByteArray) {
            u64(value.size.toLong())
            out.write(value)
        }

        fun toByteArray(): ByteArray = out.toByteArray()
    }
}
