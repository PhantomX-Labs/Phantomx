package org.phantomx.wallet.tx

import org.junit.Assert.assertEquals
import org.junit.Test
import org.phantomx.wallet.config.PhantomXNetwork
import org.phantomx.wallet.crypto.Address
import org.phantomx.wallet.crypto.Ed25519
import org.phantomx.wallet.crypto.Hex

/**
 * Golden vector generated with the C++ core:
 * `c++ -std=c++20 -I include vector_gen.cpp build/libphantomx_common.a -lsodium ...`
 * using seed = 0x42 * 32, one input (0x11 * 32, vout 2), outputs
 * 90,000,000 atoms to pubkey 0x22 * 32 and 9,000,000 atoms back to self.
 */
class TxCodecTest {
    private val seed = ByteArray(32) { 0x42 }
    private val publicKey = Ed25519.publicKeyFromSeed(seed)
    private val secretKey = Ed25519.secretKey(seed, publicKey)
    private val ownScript = Address.scriptPubkey(publicKey)
    private val destinationScript = Address.scriptPubkey(ByteArray(32) { 0x22 })

    @Test
    fun `matches C++ golden vector`() {
        assertEquals("2152f8d19b791d24453242e15f2eab6cb7cffa7b6a5ed30097960e069881db12", Hex.encode(publicKey))
        assertEquals(
            "rphx1qy9f035vm0ywjg3fjgts47t4tdjmul7nmdf0dxqyhjc8qdxypmvfqgd6vcc",
            Address.encode(PhantomXNetwork.REGTEST, publicKey)
        )
        assertEquals(
            "01203097e2dee2cb4a34b53840cdb705aed71067c36f68db0e0f559c3f3fa043315f",
            Hex.encode(ownScript)
        )
        assertEquals(
            "01209f72ea0cf49536e3c66c787f705186df9a4378083753ae9536d65b3ad7fcddc4",
            Hex.encode(destinationScript)
        )

        val input = TxInput(txid = ByteArray(32) { 0x11 }, vout = 2)
        val tx = Tx(
            inputs = listOf(input),
            outputs = listOf(
                TxOutput(90_000_000, destinationScript),
                TxOutput(9_000_000, ownScript)
            )
        )

        val sighash = TxCodec.sighashV1(tx, 0, ownScript)
        assertEquals(
            "26fd8589a60054a77540545b0bf2dc0302dcd1fa512cdf4bbf84299ed78dd82b",
            Hex.encode(sighash)
        )

        val signature = Ed25519.sign(sighash, secretKey)
        assertEquals(
            "85ed1498ec9a85eeb8ff4fc9c53aefbf40e3af76f5d34876a422a365022e5745" +
                "2522e4d8c94f17b976eb88ec2f4ebcd8d93a1c772f15e00c9a873bd0cdc16b04",
            Hex.encode(signature)
        )

        input.scriptSig = signature + publicKey
        assertEquals(
            "01000000000100000020000000000000001111111111111111111111111111111111111111111111111111111111111111020000006000000000000000" +
                "85ed1498ec9a85eeb8ff4fc9c53aefbf40e3af76f5d34876a422a365022e57452522e4d8c94f17b976eb88ec2f4ebcd8d93a1c772f15e00c9a873bd0cdc16b04" +
                "2152f8d19b791d24453242e15f2eab6cb7cffa7b6a5ed30097960e069881db12ffffffff02000000804a5d0500000000220000000000000001209f72ea0cf49536e3c66c787f705186df9a4378083753ae9536d65b3ad7fcddc4" +
                "4054890000000000220000000000000001203097e2dee2cb4a34b53840cdb705aed71067c36f68db0e0f559c3f3fa043315f00000000",
            Hex.encode(TxCodec.serialize(tx))
        )
        assertEquals(
            "9fbf69a5e4e5e98015c4c82a67f0c161389fcadf60305753c46a072adf72e7ec",
            Hex.encode(TxCodec.txid(tx))
        )
    }

    @Test
    fun `wallet builder creates change output`() {
        val utxo = org.phantomx.wallet.data.Utxo(
            txid = "11".repeat(32),
            vout = 2,
            amountAtoms = 100_000_000,
            scriptPubkeyHex = Hex.encode(ownScript),
            height = 10,
            immature = false,
            confirmations = 5
        )
        val built = WalletTxBuilder.build(
            utxos = listOf(utxo),
            destinationScript = destinationScript,
            amountAtoms = 90_000_000,
            feeAtoms = 100_000,
            ownScript = ownScript,
            secretKey = secretKey
        )
        assertEquals(9_900_000L, built.changeAtoms)
        assertEquals(100_000L, built.feeAtoms)
        assertEquals(true, built.rawHex.length > 200)
        assertEquals(true, built.txidHex.matches(Regex("[0-9a-f]{64}")))
    }

    @Test(expected = IllegalArgumentException::class)
    fun `wallet builder rejects insufficient funds`() {
        WalletTxBuilder.build(
            utxos = emptyList(),
            destinationScript = destinationScript,
            amountAtoms = 1,
            feeAtoms = 1,
            ownScript = ownScript,
            secretKey = secretKey
        )
    }
}
