package palmcompanion.protocol

import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals

class PalmTextTest {
    private fun bytes(vararg b: Int) = ByteArray(b.size) { b[it].toByte() }

    @Test
    fun cp1252Direct() {
        assertContentEquals(bytes(0xE9, 0xE8, 0xE0, 0xE7, 0x80, 0x9C, 0x92), PalmText.encode("éèàç€œ’"))
        assertContentEquals("abc\tdef\n".toByteArray(), PalmText.encode("abc\tdef\n"))
    }

    @Test
    fun accentsStrippedWhenMissing() {
        // ő ł: not in cp1252; ő decomposes to o + mark, ł has no decomposition
        assertEquals("o?", PalmText.decode(PalmText.encode("őł")))
        assertEquals("Andr\u00E9", PalmText.decode(PalmText.encode("Andre\u0301"))) // decomposed é
        assertEquals("x", PalmText.decode(PalmText.encode("x\u0308"))) // x + diaeresis: no precomposed form, mark dropped
    }

    @Test
    fun invisibleDropped() {
        // bidi marks, isolates and zero-width chars (Telegram), stray controls; tab and line breaks stay
        assertEquals("ab\tc\r\nd", PalmText.decode(PalmText.encode("\u200Fa\u2068b\u2069\t\u200Bc\r\n\u0007d")))
    }

    @Test
    fun emoji() {
        assertEquals("ok :) <3 (y)", PalmText.decode(PalmText.encode("ok 🙂 ❤️ 👍🏽")))
        assertEquals("?", PalmText.decode(PalmText.encode("🦖")))
        assertEquals("a b", PalmText.decode(PalmText.encode("a b"))) // nbsp is cp1252 0xA0; Palm shows a space anyway
    }

    @Test
    fun nulDropped() {
        assertContentEquals("ab".toByteArray(), PalmText.encode("a\u0000b"))
    }

    @Test
    fun truncate() {
        val b = "abcdef".toByteArray()
        assertContentEquals(b, PalmText.truncate(b, 6))
        assertContentEquals("abcd".toByteArray() + 0x85.toByte(), PalmText.truncate(b, 5))
        // escaped bytes count double: "a\tb" is 4 on the wire
        assertContentEquals("a".toByteArray() + 0x85.toByte(), PalmText.truncate("a\tb".toByteArray(), 3))
    }
}
