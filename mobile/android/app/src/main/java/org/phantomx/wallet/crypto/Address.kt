package org.phantomx.wallet.crypto

import java.security.MessageDigest
import org.phantomx.wallet.config.PhantomXNetwork

/**
 * PhantomX address format: bech32m with a version byte followed by the
 * 32-byte Ed25519 public key. The locking script is P2PK-Ed25519 v1:
 * `0x01 0x20 sha256(pubkey)`.
 */
object Address {
    const val VERSION: Int = 0
    private const val PUBLIC_KEY_BYTES = 32

    fun encode(network: PhantomXNetwork, publicKey: ByteArray): String {
        require(publicKey.size == PUBLIC_KEY_BYTES) { "public key must be $PUBLIC_KEY_BYTES bytes" }
        val payload = Bech32m.convertBits(publicKey, 8, 5, true)
            ?: throw IllegalArgumentException("payload conversion failed")
        return Bech32m.encode(network.addressHrp, byteArrayOf(VERSION.toByte()) + payload)
    }

    /** Returns the 32-byte public key, or throws when the address is invalid for [network]. */
    fun decode(network: PhantomXNetwork, address: String): ByteArray {
        val (hrp, data5) = Bech32m.decode(address)
            ?: throw IllegalArgumentException("invalid bech32m address")
        require(hrp == network.addressHrp) { "unexpected address hrp" }
        require(data5.isNotEmpty()) { "empty address payload" }
        require((data5[0].toInt() and 0xFF) == VERSION) { "unsupported address version" }
        val payload = Bech32m.convertBits(data5.copyOfRange(1, data5.size), 5, 8, false)
            ?: throw IllegalArgumentException("payload conversion failed")
        require(payload.size == PUBLIC_KEY_BYTES) { "unsupported address payload size" }
        return payload
    }

    fun scriptPubkey(publicKey: ByteArray): ByteArray {
        require(publicKey.size == PUBLIC_KEY_BYTES) { "public key must be $PUBLIC_KEY_BYTES bytes" }
        val hash = MessageDigest.getInstance("SHA-256").digest(publicKey)
        return byteArrayOf(0x01, 0x20) + hash
    }

    fun scriptPubkey(network: PhantomXNetwork, address: String): ByteArray =
        scriptPubkey(decode(network, address))
}
