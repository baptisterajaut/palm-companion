package palmcompanion.protocol

import java.nio.charset.Charset
import java.text.Normalizer

/**
 * Text conversion between Android strings and the Palm character set (Windows-1252, see PROTOCOL.md).
 * The Palm never converts: everything it cannot show is replaced here.
 */
object PalmText {
    private val CP1252: Charset = Charset.forName("windows-1252")

    /** Emoji and symbols outside cp1252 that have a readable ASCII stand-in. */
    // CBA: short hand-picked list; anything else becomes '?'. Grow it from what shows up in real messages.
    private val STANDINS: Map<Int, String> = mapOf(
        0x1F600 to ":D", 0x1F603 to ":D", 0x1F604 to ":D", 0x1F601 to ":D", 0x1F602 to "xD", 0x1F923 to "xD",
        0x1F642 to ":)", 0x1F60A to ":)", 0x263A to ":)", 0x1F609 to ";)", 0x1F61B to ":P", 0x1F61C to ";P",
        0x1F641 to ":(", 0x2639 to ":(", 0x1F622 to ":'(", 0x1F62D to ":'(", 0x1F62E to ":o", 0x1F631 to ":O",
        0x1F610 to ":|", 0x1F618 to ":*", 0x1F60D to "<3", 0x2764 to "<3", 0x1F495 to "<3", 0x1F494 to "</3",
        0x1F44D to "(y)", 0x1F44E to "(n)", 0x1F44C to "(ok)", 0x1F64F to "(merci)", 0x1F44B to "(salut)",
        0x2705 to "[v]", 0x2714 to "[v]", 0x274C to "[x]", 0x2192 to "->", 0x2190 to "<-", 0x2212 to "-",
        0x2010 to "-", 0x2011 to "-", 0x00A0 to " ", 0x202F to " ", 0x2009 to " ",
    )

    /** Code points dropped without trace: emoji joiners, variation selectors, skin tones, NUL. */
    private fun invisible(cp: Int) =
        // FORMAT: zero-width and bidi marks (Telegram inserts some); CONTROL but tab and line breaks
        Character.getType(cp) == Character.FORMAT.toInt() ||
            (Character.getType(cp) == Character.CONTROL.toInt() && cp != 9 && cp != 10 && cp != 13) ||
            cp in 0xFE00..0xFE0F || cp in 0x1F3FB..0x1F3FF ||
            Character.getType(cp) == Character.NON_SPACING_MARK.toInt() // a mark NFC could not attach

    /** Converts to Palm bytes: cp1252 when possible, else accents stripped, else a stand-in, else '?'. */
    fun encode(text: String): ByteArray {
        val s = Normalizer.normalize(text, Normalizer.Form.NFC) // "e" + U+0301 -> "é"
        val enc = CP1252.newEncoder()
        val out = StringBuilder()
        var i = 0
        while (i < s.length) {
            val cp = s.codePointAt(i)
            i += Character.charCount(cp)
            if (invisible(cp)) continue
            val str = String(Character.toChars(cp))
            when {
                cp in STANDINS -> out.append(STANDINS.getValue(cp))
                enc.canEncode(str) -> out.append(str)
                else -> {
                    val bare = Normalizer.normalize(str, Normalizer.Form.NFD)
                        .filter { Character.getType(it) != Character.NON_SPACING_MARK.toInt() }
                    out.append(if (bare.isNotEmpty() && enc.canEncode(bare)) bare else "?")
                }
            }
        }
        return out.toString().toByteArray(CP1252)
    }

    /** Palm bytes to a string. Bytes cp1252 leaves undefined become U+FFFD. */
    fun decode(b: ByteArray): String = String(b, CP1252)

    /** Escaped size of one byte on the wire (see Proto.format). */
    private fun wireSize(b: Byte) = when (b) {
        0x5C.toByte(), 0x09.toByte(), 0x0A.toByte(), 0x0D.toByte() -> 2
        else -> 1
    }

    fun wireSize(b: ByteArray) = b.sumOf { wireSize(it) }

    /** Cuts [b] so its escaped size is at most [max], ending with '…' (0x85) when cut. */
    fun truncate(b: ByteArray, max: Int): ByteArray {
        if (wireSize(b) <= max) return b
        var size = 0
        var n = 0
        while (n < b.size && size + wireSize(b[n]) <= max - 1) {
            size += wireSize(b[n])
            n++
        }
        return b.copyOf(n) + 0x85.toByte()
    }
}
