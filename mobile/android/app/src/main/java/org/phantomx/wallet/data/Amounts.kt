package org.phantomx.wallet.data

import java.util.Locale

const val ATOMS_PER_PHX: Long = 100_000_000L

/** Formats integer atoms as a PHX amount with up to 8 decimals. */
fun formatPhx(atoms: Long): String {
    val negative = atoms < 0
    val value = if (negative) -atoms else atoms
    val whole = value / ATOMS_PER_PHX
    val fraction = value % ATOMS_PER_PHX
    val fractionText = String.format(Locale.US, "%08d", fraction).trimEnd('0')
    val body = if (fractionText.isEmpty()) "$whole" else "$whole.$fractionText"
    return if (negative) "-$body" else body
}

/** Parses a PHX amount ("1.5", "0.00000001") into atoms, or null when invalid. */
fun parsePhxToAtoms(text: String): Long? {
    val trimmed = text.trim()
    if (trimmed.isEmpty()) return null
    val negative = trimmed.startsWith("-")
    val unsigned = trimmed.removePrefix("-")
    if (!Regex("^\\d+(\\.\\d{0,8})?$").matches(unsigned)) return null
    val parts = unsigned.split('.')
    val whole = parts[0].toLongOrNull() ?: return null
    val fraction = if (parts.size > 1) parts[1].padEnd(8, '0').toLongOrNull() ?: return null else 0L
    val atoms = whole * ATOMS_PER_PHX + fraction
    return if (negative) -atoms else atoms
}
