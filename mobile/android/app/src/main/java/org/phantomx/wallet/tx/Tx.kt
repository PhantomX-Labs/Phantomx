package org.phantomx.wallet.tx

/**
 * PhantomX transaction v1 model. Field widths follow the core serialization:
 * u32 version/kind counts, length-prefixed byte fields, u64 amounts.
 */
data class TxInput(
    val txid: ByteArray,
    val vout: Int,
    var scriptSig: ByteArray = ByteArray(0),
    val sequence: Long = 0xFFFFFFFFL
) {
    override fun equals(other: Any?): Boolean =
        other is TxInput && txid.contentEquals(other.txid) && vout == other.vout &&
            scriptSig.contentEquals(other.scriptSig) && sequence == other.sequence

    override fun hashCode(): Int =
        listOf(txid.contentHashCode(), vout, scriptSig.contentHashCode(), sequence).hashCode()
}

data class TxOutput(
    val amountAtoms: Long,
    val scriptPubkey: ByteArray
) {
    override fun equals(other: Any?): Boolean =
        other is TxOutput && amountAtoms == other.amountAtoms && scriptPubkey.contentEquals(other.scriptPubkey)

    override fun hashCode(): Int = 31 * amountAtoms.hashCode() + scriptPubkey.contentHashCode()
}

data class Tx(
    val version: Long = 1,
    val kind: Int = 0,
    val inputs: List<TxInput>,
    val outputs: List<TxOutput>,
    val locktime: Long = 0
)
