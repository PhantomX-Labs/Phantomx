package org.phantomx.wallet.data

data class Balance(
    val atoms: Long,
    val spendableAtoms: Long,
    val immatureAtoms: Long
)

data class HistoryEntry(
    val txid: String,
    val vout: Int,
    val amountAtoms: Long,
    val feeAtoms: Long,
    val height: Int,
    val confirmations: Int,
    val spent: Boolean,
    val inMempool: Boolean
)

data class Utxo(
    val txid: String,
    val vout: Int,
    val amountAtoms: Long,
    val scriptPubkeyHex: String,
    val height: Int,
    val immature: Boolean,
    val confirmations: Int
)
