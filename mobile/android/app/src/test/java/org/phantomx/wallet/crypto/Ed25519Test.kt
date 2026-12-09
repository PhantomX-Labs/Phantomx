package org.phantomx.wallet.crypto

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class Ed25519Test {
    // RFC 8032 section 7.1, test vector 1.
    private val seed = Hex.decode("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")!!
    private val publicKey = Hex.decode("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")!!
    private val signature = Hex.decode(
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155" +
            "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"
    )!!

    @Test
    fun `public key derives from seed`() {
        assertArrayEquals(publicKey, Ed25519.publicKeyFromSeed(seed))
    }

    @Test
    fun `signs RFC 8032 vector`() {
        val secret = Ed25519.secretKey(seed, publicKey)
        assertArrayEquals(signature, Ed25519.sign(ByteArray(0), secret))
    }

    @Test
    fun `verifies RFC 8032 vector`() {
        assertEquals(true, Ed25519.verify(ByteArray(0), signature, publicKey))
        assertEquals(false, Ed25519.verify(byteArrayOf(1), signature, publicKey))
    }

    @Test
    fun `generated key roundtrips through 64-byte secret`() {
        val pair = Ed25519.generateKeyPair()
        assertEquals(64, pair.secretKey.size)
        val seed = Ed25519.seedFromSecretKey(pair.secretKey)
        assertArrayEquals(pair.publicKey, Ed25519.publicKeyFromSeed(seed))
        val message = "phantomx".toByteArray()
        val sig = Ed25519.sign(message, pair.secretKey)
        assertEquals(true, Ed25519.verify(message, sig, pair.publicKey))
    }

    @Test
    fun `hex decoder rejects malformed input`() {
        assertNull(Hex.decode("abc"))
        assertNull(Hex.decode("zz"))
        assertNotNull(Hex.decode("0aFF"))
        assertArrayEquals(byteArrayOf(0x0a, 0xff.toByte()), Hex.decode("0aFF"))
    }
}
