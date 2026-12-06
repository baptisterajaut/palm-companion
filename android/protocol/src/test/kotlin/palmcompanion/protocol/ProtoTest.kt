package palmcompanion.protocol

import java.io.File
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertIs
import kotlin.test.assertNull
import kotlin.test.assertTrue
import kotlin.test.fail

class ProtoTest {
    private fun unhex(tok: String): ByteArray =
        if (tok == "-") ByteArray(0) else tok.chunked(2).map { it.toInt(16).toByte() }.toByteArray()

    /** Runs every case of protocol/vectors.txt, the cases the Palm C tests run too. */
    @Test
    fun sharedVectors() {
        val path = System.getProperty("vectors") ?: fail("system property 'vectors' not set")
        val failures = mutableListOf<String>()
        var cases = 0
        File(path).readLines().forEachIndexed { idx, raw ->
            val tok = raw.trim().split(' ')
            if (raw.isBlank() || tok[0].startsWith("#")) return@forEachIndexed
            cases++
            val where = "vectors.txt:${idx + 1}"
            when (tok[0]) {
                "ok" -> {
                    val line = unhex(tok[1])
                    val want = tok.drop(2).map(::unhex)
                    when (val r = Proto.parse(line)) {
                        is Proto.Result.Ok -> {
                            if (r.fields.size != want.size || r.fields.zip(want).any { (a, b) -> !a.contentEquals(b) }) {
                                failures += "$where: fields differ"
                            }
                            if (!(Proto.format(want)?.contentEquals(line + 0x0A.toByte()) ?: false)) {
                                failures += "$where: format does not give the line back"
                            }
                        }
                        is Proto.Result.Err -> failures += "$where: parse gave ${r.code}, want ok"
                    }
                }
                "err" -> {
                    val r = Proto.parse(unhex(tok[1]))
                    val got = if (r is Proto.Result.Err) r.code else "ok"
                    if (got != tok[2]) failures += "$where: parse gave $got, want ${tok[2]}"
                }
                "uint", "int" -> {
                    val text = String(unhex(tok[1]), Charsets.US_ASCII)
                    val got = if (tok[0] == "uint") Proto.parseUint(text)?.toString() else Proto.parseInt(text)?.toString()
                    if ((got ?: "bad") != tok[2]) failures += "$where: ${tok[0]}(\"$text\") gave $got, want ${tok[2]}"
                }
                else -> failures += "$where: unknown case"
            }
        }
        assertTrue(cases > 50, "only $cases cases read")
        assertTrue(failures.isEmpty(), failures.joinToString("\n"))
    }

    @Test
    fun lineSplitter() {
        val s = LineSplitter()
        fun feed(bytes: ByteArray) = bytes.asList().mapNotNull { s.push(it) }

        val two = feed("ACK\t1\nAC".toByteArray())
        assertEquals(1, two.size)
        assertContentEquals("ACK\t1".toByteArray(), (two[0] as LineSplitter.Event.Line).bytes)
        val rest = feed("K\t2\n\n".toByteArray())
        assertContentEquals("ACK\t2".toByteArray(), (rest[0] as LineSplitter.Event.Line).bytes)
        assertEquals(0, (rest[1] as LineSplitter.Event.Line).bytes.size) // keepalive

        val longest = feed(ByteArray(Proto.MAX_LINE - 1) { 'a'.code.toByte() } + 0x0A)
        assertEquals(Proto.MAX_LINE - 1, (longest.single() as LineSplitter.Event.Line).bytes.size)
        assertIs<LineSplitter.Event.Dropped>(feed(ByteArray(Proto.MAX_LINE) { 'a'.code.toByte() } + 0x0A).single())
        assertContentEquals("ACK\t3".toByteArray(), (feed("ACK\t3\n".toByteArray()).single() as LineSplitter.Event.Line).bytes)
    }

    @Test
    fun formatLimits() {
        val head = listOf("REPLY", "1", "2").map { it.toByteArray() }
        assertEquals(Proto.MAX_LINE, Proto.format(head + ByteArray(1013) { 'a'.code.toByte() })?.size)
        assertNull(Proto.format(head + ByteArray(1014) { 'a'.code.toByte() }))
    }
}
