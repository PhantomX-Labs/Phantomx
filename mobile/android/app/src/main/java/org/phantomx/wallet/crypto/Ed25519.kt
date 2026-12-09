package org.phantomx.wallet.crypto

import java.security.SecureRandom
import org.bouncycastle.crypto.params.Ed25519PrivateKeyParameters
import org.bouncycastle.crypto.params.Ed25519PublicKeyParameters
import org.bouncycastle.crypto.signers.Ed25519Signer

/**
 * Ed25519 helpers compatible with the PhantomX core keystore.
 *
 * The core stores the libsodium 64-byte secret key: 32-byte seed followed by
 * the 32-byte public key. Backups use that same 64-byte hex form.
 */
object Ed25519 {
    const val SEED_BYTES = 32
    const val PUBLIC_KEY_BYTES = 32
    const val SECRET_KEY_BYTES = 64

    data class KeyPair(val secretKey: ByteArray, val publicKey: ByteArray)

    fun generateKeyPair(): KeyPair {
        val privateKey = Ed25519PrivateKeyParameters(SecureRandom())
        val publicKey = privateKey.generatePublicKey()
        return KeyPair(secretKey(privateKey.encoded, publicKey.encoded), publicKey.encoded)
    }

    fun publicKeyFromSeed(seed: ByteArray): ByteArray {
        require(seed.size == SEED_BYTES) { "seed must be $SEED_BYTES bytes" }
        return Ed25519PrivateKeyParameters(seed, 0).generatePublicKey().encoded
    }

    /** Combines a seed and its public key into the 64-byte libsodium secret key. */
    fun secretKey(seed: ByteArray, publicKey: ByteArray): ByteArray {
        require(seed.size == SEED_BYTES) { "seed must be $SEED_BYTES bytes" }
        require(publicKey.size == PUBLIC_KEY_BYTES) { "public key must be $PUBLIC_KEY_BYTES bytes" }
        return seed + publicKey
    }

    fun seedFromSecretKey(secretKey: ByteArray): ByteArray {
        require(secretKey.size == SECRET_KEY_BYTES) { "secret key must be $SECRET_KEY_BYTES bytes" }
        return secretKey.copyOfRange(0, SEED_BYTES)
    }

    fun publicKeyFromSecretKey(secretKey: ByteArray): ByteArray {
        require(secretKey.size == SECRET_KEY_BYTES) { "secret key must be $SECRET_KEY_BYTES bytes" }
        return secretKey.copyOfRange(SEED_BYTES, SECRET_KEY_BYTES)
    }

    fun sign(message: ByteArray, secretKey: ByteArray): ByteArray {
        val privateKey = Ed25519PrivateKeyParameters(seedFromSecretKey(secretKey), 0)
        val signer = Ed25519Signer()
        signer.init(true, privateKey)
        signer.update(message, 0, message.size)
        return signer.generateSignature()
    }

    fun verify(message: ByteArray, signature: ByteArray, publicKey: ByteArray): Boolean {
        if (signature.size != 64 || publicKey.size != PUBLIC_KEY_BYTES) return false
        return try {
            val signer = Ed25519Signer()
            signer.init(false, Ed25519PublicKeyParameters(publicKey, 0))
            signer.update(message, 0, message.size)
            signer.verifySignature(signature)
        } catch (_: Exception) {
            false
        }
    }
}
