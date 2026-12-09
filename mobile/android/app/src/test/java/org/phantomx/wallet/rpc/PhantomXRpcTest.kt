package org.phantomx.wallet.rpc

import java.util.concurrent.TimeUnit
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class PhantomXRpcTest {
    @Test
    fun `calls method with basic auth and parses result`() {
        val server = MockWebServer()
        server.enqueue(
            MockResponse().setBody("""{"id":"android","result":{"block_count":"42"},"error":null}""")
        )
        server.start()
        try {
            val rpc = PhantomXRpc({ server.url("/").toString() }, { "secret-token" })
            assertEquals(42L, rpc.blockCount())

            val recorded = server.takeRequest(5, TimeUnit.SECONDS)!!
            val auth = recorded.getHeader("Authorization")!!
            assertTrue(auth.startsWith("Basic "))
            val decoded = String(java.util.Base64.getDecoder().decode(auth.removePrefix("Basic ")))
            assertEquals("admin:secret-token", decoded)
            val body = JSONObject(recorded.body.readUtf8())
            assertEquals("getblockcount", body.getString("method"))
        } finally {
            server.shutdown()
        }
    }

    @Test
    fun `throws rpc error from node`() {
        val server = MockWebServer()
        server.enqueue(
            MockResponse().setBody("""{"id":"android","result":null,"error":{"code":-32602,"message":"missing param public_key_hex"}}""")
        )
        server.start()
        try {
            val rpc = PhantomXRpc({ server.url("/").toString() }, { "t" })
            val error = assertThrows(RpcException::class.java) { rpc.call("getbalance") }
            assertEquals(-32602, error.code)
            assertEquals("missing param public_key_hex", error.message)
        } finally {
            server.shutdown()
        }
    }
}
