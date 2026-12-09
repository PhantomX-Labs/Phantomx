package org.phantomx.wallet.data

import org.phantomx.wallet.config.AppConfig
import org.phantomx.wallet.config.PhantomXNetwork
import org.phantomx.wallet.crypto.Address
import org.phantomx.wallet.crypto.Ed25519
import org.phantomx.wallet.crypto.Hex

/**
 * Single-account mobile wallet. The 64-byte secret (seed || public key) is
 * kept encrypted by [SecureWalletStore] and never leaves the device.
 */
class WalletRepository(
    private val store: SecureWalletStore,
    private val config: AppConfig
) {
    fun hasWallet(): Boolean = store.hasWallet()

    fun network(): PhantomXNetwork = config.network

    /** Creates a wallet and returns the 64-byte secret hex for one-time backup. */
    fun create(): String {
        val keyPair = Ed25519.generateKeyPair()
        val secretHex = Hex.encode(keyPair.secretKey)
        store.save(secretHex)
        return secretHex
    }

    /**
     * Imports a 64-byte libsodium secret key (seed || public key). The public
     * key must match the one derived from the seed.
     */
    fun importSecretHex(input: String): Result<Unit> {
        val bytes = Hex.decode(input) ?: return Result.failure(IllegalArgumentException("Invalid hex"))
        if (bytes.size != Ed25519.SECRET_KEY_BYTES) {
            return Result.failure(IllegalArgumentException("Backup must be 64 bytes (128 hex characters)"))
        }
        val seed = Ed25519.seedFromSecretKey(bytes)
        val providedPublic = Ed25519.publicKeyFromSecretKey(bytes)
        val derivedPublic = Ed25519.publicKeyFromSeed(seed)
        if (!derivedPublic.contentEquals(providedPublic)) {
            return Result.failure(IllegalArgumentException("Public key does not match the seed"))
        }
        store.save(Hex.encode(bytes))
        return Result.success(Unit)
    }

    fun secretHex(): String? = store.load()

    fun publicKey(): ByteArray? {
        val secret = store.load() ?: return null
        val bytes = Hex.decode(secret) ?: return null
        if (bytes.size != Ed25519.SECRET_KEY_BYTES) return null
        return Ed25519.publicKeyFromSecretKey(bytes)
    }

    fun address(): String? {
        val public = publicKey() ?: return null
        return Address.encode(config.network, public)
    }

    fun reset() = store.clear()
}
