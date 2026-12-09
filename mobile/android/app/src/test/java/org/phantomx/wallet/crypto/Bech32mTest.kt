package org.phantomx.wallet.crypto

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.phantomx.wallet.config.PhantomXNetwork

class Bech32mTest {
    // BIP-350 valid bech32m vectors.
    private val valid = listOf(
        "abcdef1l7aum6echk45nj3s0wdvt2fg8x9yrzpqzd3ryx",
        "split1checkupstagehandshakeupstreamerranterredcaperredlc445v"
    )

    @Test
    fun `decodes and re-encodes BIP-350 vectors`() {
        for (vector in valid) {
            val decoded = Bech32m.decode(vector)
            assertEquals(vector, Bech32m.encode(decoded!!.first, decoded.second))
        }
    }

    @Test
    fun `rejects mixed case and bad checksum`() {
        assertNull(Bech32m.decode("Abcdef1l7aum6echk45nj3s0wdvt2fg8x9yrzpqzd3ryx"))
        assertNull(Bech32m.decode("abcdef1l7aum6echk45nj3s0wdvt2fg8x9yrzpqzd3ryq"))
    }

    @Test
    fun `convert bits roundtrips`() {
        val original = ByteArray(32) { (it * 7).toByte() }
        val five = Bech32m.convertBits(original, 8, 5, true)!!
        assertArrayEquals(original, Bech32m.convertBits(five, 5, 8, false))
    }

    @Test
    fun `phantomx address roundtrips for every network`() {
        val publicKey = ByteArray(32) { (it + 1).toByte() }
        for (network in PhantomXNetwork.entries) {
            val address = Address.encode(network, publicKey)
            val decoded = Address.decode(network, address)
            assertArrayEquals(publicKey, decoded)
        }
    }

    @Test
    fun `script pubkey is p2pk ed25519 v1`() {
        val publicKey = ByteArray(32) { 0x11 }
        val script = Address.scriptPubkey(publicKey)
        assertEquals(34, script.size)
        assertEquals(0x01.toByte(), script[0])
        assertEquals(0x20.toByte(), script[1])
    }
}
