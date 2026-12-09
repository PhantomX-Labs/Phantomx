package org.phantomx.wallet.crypto

/**
 * Bech32m implementation ported from the PhantomX core
 * (`src/primitives/bech32m.cpp`) so addresses match the node exactly.
 */
object Bech32m {
    private const val CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"
    private const val BECH32M_CONST = 0x2bc830a3

    private fun polymod(values: IntArray): Int {
        var chk = 1
        for (v in values) {
            val top = chk ushr 25
            chk = ((chk and 0x1ffffff) shl 5) xor v
            if (top and 1 != 0) chk = chk xor 0x3b6a57b2
            if (top and 2 != 0) chk = chk xor 0x26508e6d
            if (top and 4 != 0) chk = chk xor 0x1ea119fa
            if (top and 8 != 0) chk = chk xor 0x3d4233dd
            if (top and 16 != 0) chk = chk xor 0x2a1462b3
        }
        return chk
    }

    private fun hrpExpand(hrp: String): IntArray {
        val out = IntArray(hrp.length * 2 + 1)
        for ((i, c) in hrp.withIndex()) out[i] = c.code ushr 5
        out[hrp.length] = 0
        for ((i, c) in hrp.withIndex()) out[hrp.length + 1 + i] = c.code and 31
        return out
    }

    private fun verifyChecksum(hrp: String, data: IntArray): Boolean =
        polymod(hrpExpand(hrp) + data) == BECH32M_CONST

    private fun createChecksum(hrp: String, data: IntArray): IntArray {
        val values = hrpExpand(hrp) + data + IntArray(6)
        val pm = polymod(values) xor BECH32M_CONST
        return IntArray(6) { i -> (pm ushr (5 * (5 - i))) and 31 }
    }

    fun convertBits(input: ByteArray, fromBits: Int, toBits: Int, pad: Boolean): ByteArray? {
        var acc = 0
        var bits = 0
        val maxv = (1 shl toBits) - 1
        val out = ArrayList<Byte>()
        for (b in input) {
            val value = b.toInt() and 0xFF
            if (value ushr fromBits != 0) return null
            acc = (acc shl fromBits) or value
            bits += fromBits
            while (bits >= toBits) {
                bits -= toBits
                out.add(((acc ushr bits) and maxv).toByte())
            }
        }
        if (pad) {
            if (bits > 0) out.add(((acc shl (toBits - bits)) and maxv).toByte())
        } else if (bits >= fromBits || ((acc shl (toBits - bits)) and maxv) != 0) {
            return null
        }
        return out.toByteArray()
    }

    fun encode(hrpIn: String, data5: ByteArray): String {
        require(hrpIn.isNotEmpty() && hrpIn.length <= 83) { "invalid hrp length" }
        val hrp = hrpIn.lowercase()
        require(hrp.all { it.code in 33..126 }) { "invalid hrp character" }
        require(data5.all { (it.toInt() and 0xFF) <= 31 }) { "invalid data value" }
        val data = IntArray(data5.size) { data5[it].toInt() and 0xFF }
        val checksum = createChecksum(hrp, data)
        val sb = StringBuilder(hrp).append('1')
        for (v in data + checksum) sb.append(CHARSET[v])
        return sb.toString()
    }

    /** Returns (hrp, data without checksum) or null when invalid. */
    fun decode(address: String): Pair<String, ByteArray>? {
        var hasLower = false
        var hasUpper = false
        for (c in address) {
            if (c.code < 33 || c.code > 126) return null
            if (c in 'a'..'z') hasLower = true
            if (c in 'A'..'Z') hasUpper = true
        }
        if (hasLower && hasUpper) return null
        val lower = address.lowercase()
        val pos = lower.lastIndexOf('1')
        if (pos < 1 || pos + 7 > lower.length) return null
        val hrp = lower.substring(0, pos)
        val data = IntArray(lower.length - pos - 1)
        for (i in data.indices) {
            val idx = CHARSET.indexOf(lower[pos + 1 + i])
            if (idx < 0) return null
            data[i] = idx
        }
        if (!verifyChecksum(hrp, data)) return null
        return hrp to ByteArray(data.size - 6) { data[it].toByte() }
    }
}
