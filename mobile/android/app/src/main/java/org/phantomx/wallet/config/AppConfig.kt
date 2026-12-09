package org.phantomx.wallet.config

import android.content.Context

/**
 * Network the wallet talks to. Address HRP must match the node network:
 * regtest `rphx`, testnet `tphx`, mainnet `phantomx`.
 */
enum class PhantomXNetwork(val displayName: String, val addressHrp: String) {
    REGTEST("Regtest", "rphx"),
    TESTNET("Testnet", "tphx"),
    MAINNET("Mainnet", "phantomx");

    companion object {
        fun fromName(name: String?): PhantomXNetwork =
            entries.firstOrNull { it.name == name } ?: REGTEST
    }
}

/** Small persistent app configuration shared by the wallet and the RPC client. */
class AppConfig(context: Context) {
    private val prefs = context.getSharedPreferences("phantomx_config", Context.MODE_PRIVATE)

    var network: PhantomXNetwork
        get() = PhantomXNetwork.fromName(prefs.getString(KEY_NETWORK, null))
        set(value) = prefs.edit().putString(KEY_NETWORK, value.name).apply()

    var nodeUrl: String
        get() = prefs.getString(KEY_NODE_URL, DEFAULT_NODE_URL) ?: DEFAULT_NODE_URL
        set(value) = prefs.edit().putString(KEY_NODE_URL, value.trim()).apply()

    var rpcToken: String
        get() = prefs.getString(KEY_RPC_TOKEN, DEFAULT_RPC_TOKEN) ?: DEFAULT_RPC_TOKEN
        set(value) = prefs.edit().putString(KEY_RPC_TOKEN, value).apply()

    companion object {
        // Emulator -> host loopback. The node listens on regtest RPC 28740.
        const val DEFAULT_NODE_URL = "http://10.0.2.2:28740"
        const val DEFAULT_RPC_TOKEN = "local-dev-token"
        private const val KEY_NETWORK = "network"
        private const val KEY_NODE_URL = "node_url"
        private const val KEY_RPC_TOKEN = "rpc_token"
    }
}
