package org.phantomx.wallet.rpc

import org.json.JSONArray
import org.phantomx.wallet.data.Balance
import org.phantomx.wallet.data.HistoryEntry
import org.phantomx.wallet.data.Utxo

/** Typed wallet-facing calls on top of [PhantomXRpc]. */
class WalletRpc(private val rpc: PhantomXRpc) {
    fun balance(publicKeyHex: String): Balance {
        val result = rpc.call("getbalance", mapOf("public_key_hex" to publicKeyHex))
        return Balance(
            atoms = result.optString("atoms").toLongOrNull() ?: 0L,
            spendableAtoms = result.optString("spendable_atoms").toLongOrNull() ?: 0L,
            immatureAtoms = result.optString("immature_atoms").toLongOrNull() ?: 0L
        )
    }

    fun history(publicKeyHex: String): List<HistoryEntry> {
        val result = rpc.call("listtransactions", mapOf("public_key_hex" to publicKeyHex))
        val items = JSONArray(result.optString("history_json", "[]"))
        return List(items.length()) { i ->
            val item = items.getJSONObject(i)
            HistoryEntry(
                txid = item.optString("txid"),
                vout = item.optInt("vout"),
                amountAtoms = item.optString("amount").toLongOrNull() ?: 0L,
                feeAtoms = item.optString("fee").toLongOrNull() ?: 0L,
                height = item.optInt("height"),
                confirmations = item.optInt("confirmations"),
                spent = item.optBoolean("spent"),
                inMempool = item.optBoolean("in_mempool")
            )
        }
    }

    fun utxos(publicKeyHex: String): List<Utxo> {
        val result = rpc.call("getutxos", mapOf("public_key_hex" to publicKeyHex))
        val items = JSONArray(result.optString("utxos_json", "[]"))
        return List(items.length()) { i ->
            val item = items.getJSONObject(i)
            Utxo(
                txid = item.optString("txid"),
                vout = item.optInt("vout"),
                amountAtoms = item.optString("amount").toLongOrNull() ?: 0L,
                scriptPubkeyHex = item.optString("script_pubkey_hex"),
                height = item.optInt("height"),
                immature = item.optBoolean("immature"),
                confirmations = item.optInt("confirmations")
            )
        }
    }
}
