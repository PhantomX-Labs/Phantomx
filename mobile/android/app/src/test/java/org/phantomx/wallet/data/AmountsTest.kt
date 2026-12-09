package org.phantomx.wallet.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class AmountsTest {
    @Test
    fun `formats atoms as PHX`() {
        assertEquals("0", formatPhx(0))
        assertEquals("1", formatPhx(100_000_000))
        assertEquals("1.23456789", formatPhx(123_456_789))
        assertEquals("0.00000001", formatPhx(1))
        assertEquals("-1.5", formatPhx(-150_000_000))
    }

    @Test
    fun `parses PHX to atoms`() {
        assertEquals(100_000_000L, parsePhxToAtoms("1"))
        assertEquals(150_000_000L, parsePhxToAtoms("1.5"))
        assertEquals(1L, parsePhxToAtoms("0.00000001"))
        assertEquals(-150_000_000L, parsePhxToAtoms("-1.5"))
    }

    @Test
    fun `rejects malformed amounts`() {
        assertNull(parsePhxToAtoms(""))
        assertNull(parsePhxToAtoms("abc"))
        assertNull(parsePhxToAtoms("1.123456789"))
        assertNull(parsePhxToAtoms("1,5"))
    }
}
