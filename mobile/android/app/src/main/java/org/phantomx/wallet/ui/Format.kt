package org.phantomx.wallet.ui

/** Shortens long identifiers in the middle, matching the Qt wallet style. */
fun middleEllipsis(text: String, left: Int, right: Int): String {
    if (text.length <= left + right + 3) return text
    return text.substring(0, left) + "…" + text.substring(text.length - right)
}
