package org.phantomx.wallet.rpc

import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class WalletRpcTest {
    private fun rpcFor(server: MockWebServer): WalletRpc =
        WalletRpc(PhantomXRpc({ server.url("/").toString() }, { "t" }))

    @Test
    fun `parses balance`() {
        val server = MockWebServer()
        server.enqueue(
            MockResponse().setBody(
                """{"id":"android","result":{"atoms":"150000000","spendable_atoms":"100000000","immature_atoms":"50000000"},"error":null}"""
            )
        )
        server.start()
        try {
            val balance = rpcFor(server).balance("aa")
            assertEquals(150_000_000L, balance.atoms)
            assertEquals(100_000_000L, balance.spendableAtoms)
            assertEquals(50_000_000L, balance.immatureAtoms)
        } finally {
            server.shutdown()
        }
    }

    @Test
    fun `parses history`() {
        val historyJson = """[{"txid":"ab12","vout":1,"amount":"250000000","fee":"10000","height":7,"confirmations":3,"spent":false,"in_mempool":false,"account_index":0}]"""
        val server = MockWebServer()
        server.enqueue(
            MockResponse().setBody(
                """{"id":"android","result":{"history_json":${org.json.JSONObject.quote(historyJson)}},"error":null}"""
            )
        )
        server.start()
        try {
            val entries = rpcFor(server).history("aa")
            assertEquals(1, entries.size)
            val entry = entries.first()
            assertEquals("ab12", entry.txid)
            assertEquals(250_000_000L, entry.amountAtoms)
            assertEquals(3, entry.confirmations)
            assertEquals(false, entry.spent)
        } finally {
            server.shutdown()
        }
    }

    @Test
    fun `parses utxos`() {
        val utxosJson = """[{"txid":"cd34","vout":0,"amount":"100000000","script_pubkey_hex":"0120aa","height":5,"coinbase":false,"immature":false,"confirmations":2}]"""
        val server = MockWebServer()
        server.enqueue(
            MockResponse().setBody(
                """{"id":"android","result":{"utxos_json":${org.json.JSONObject.quote(utxosJson)}},"error":null}"""
            )
        )
        server.start()
        try {
            val utxos = rpcFor(server).utxos("aa")
            assertEquals(1, utxos.size)
            assertEquals(100_000_000L, utxos.first().amountAtoms)
            assertTrue(utxos.first().scriptPubkeyHex == "0120aa")
        } finally {
            server.shutdown()
        }
    }
}
