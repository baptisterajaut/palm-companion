package palmcompanion.protocol

/**
 * Palm Companion protocol v1: line parsing and formatting (see protocol/PROTOCOL.md).
 * Works on raw bytes in the Palm character set; charset conversion is the caller's job.
 */
object Proto {
    const val MAX_LINE = 1024 // bytes on the wire, LF included
    const val MAX_FIELDS = 10

    /** Parse outcome; [code] matches vectors.txt. */
    sealed class Result {
        data class Ok(val fields: List<ByteArray>) : Result() {
            val type: String get() = String(fields[0], Charsets.US_ASCII)
        }

        data class Err(val code: String) : Result()
    }

    /** Field count including the type, per message type. Unknown types are accepted as-is. */
    val ARITY: Map<String, Int> = mapOf(
        "HELLO" to 4, "TIME" to 3, "NOTIF" to 9, "NOTIF_DEL" to 2, "REPLY" to 4,
        "DISMISS" to 3, "CALL" to 4, "CALL_ACT" to 3, "ACK" to 2, "STATE_END" to 1,
    )

    private const val TAB: Byte = 0x09
    private const val LF: Byte = 0x0A
    private const val CR: Byte = 0x0D
    private const val BACKSLASH: Byte = 0x5C

    /** Parses one line (content only, no LF). Checks run in the spec's order. */
    fun parse(line: ByteArray): Result {
        if (line.isEmpty()) return Result.Err("empty")
        if (line.size > MAX_LINE - 1) return Result.Err("too_long")
        if (line.any { it == 0.toByte() || it == CR }) return Result.Err("bad_byte")
        if (line.count { it == TAB } > MAX_FIELDS - 1) return Result.Err("too_many_fields")

        val fields = ArrayList<ByteArray>()
        var cur = java.io.ByteArrayOutputStream()
        var i = 0
        while (i < line.size) {
            val b = line[i]
            when (b) {
                TAB -> {
                    fields.add(cur.toByteArray())
                    cur = java.io.ByteArrayOutputStream()
                }
                BACKSLASH -> {
                    i++
                    if (i == line.size) return Result.Err("bad_escape")
                    cur.write(
                        when (line[i].toInt().toChar()) {
                            '\\' -> 0x5C
                            't' -> 0x09
                            'n' -> 0x0A
                            'r' -> 0x0D
                            else -> return Result.Err("bad_escape")
                        }
                    )
                }
                else -> cur.write(b.toInt())
            }
            i++
        }
        fields.add(cur.toByteArray())

        val type = fields[0]
        if (type.isEmpty() || type.any { !(it in 'A'.code.toByte()..'Z'.code.toByte() || it == '_'.code.toByte()) }) {
            return Result.Err("bad_type")
        }
        val expected = ARITY[String(type, Charsets.US_ASCII)]
        if (expected != null && expected != fields.size) return Result.Err("arity")
        return Result.Ok(fields)
    }

    /** Writes fields as one escaped line, LF included, or null if it would exceed [MAX_LINE]. */
    fun format(fields: List<ByteArray>): ByteArray? {
        require(fields.isNotEmpty() && fields.size <= MAX_FIELDS) { "1..$MAX_FIELDS fields" }
        val out = java.io.ByteArrayOutputStream()
        fields.forEachIndexed { n, field ->
            if (n > 0) out.write(TAB.toInt())
            for (b in field) {
                when (b) {
                    BACKSLASH -> { out.write(0x5C); out.write('\\'.code) }
                    TAB -> { out.write(0x5C); out.write('t'.code) }
                    LF -> { out.write(0x5C); out.write('n'.code) }
                    CR -> { out.write(0x5C); out.write('r'.code) }
                    else -> out.write(b.toInt())
                }
            }
        }
        if (out.size() > MAX_LINE - 1) return null
        out.write(LF.toInt())
        return out.toByteArray()
    }

    /** `uint` field: decimal, 0..4294967295, no sign, no leading zero. */
    fun parseUint(s: String): Long? = parseDigits(s, 0xFFFF_FFFFL)

    /** `int` field: -2147483648..2147483647, optional '-', no leading zero, no "-0". */
    fun parseInt(s: String): Int? {
        if (s.startsWith("-")) {
            val digits = s.substring(1)
            if (digits.startsWith("0")) return null
            return parseDigits(digits, 0x8000_0000L)?.let { (-it).toInt() }
        }
        return parseDigits(s, 0x7FFF_FFFFL)?.toInt()
    }

    private fun parseDigits(s: String, limit: Long): Long? {
        if (s.isEmpty() || (s.length > 1 && s[0] == '0')) return null
        var v = 0L
        for (c in s) {
            if (c !in '0'..'9') return null
            v = v * 10 + (c - '0')
            if (v > limit) return null
        }
        return v
    }
}

/** Splits a byte stream into lines; overlong lines are dropped whole. */
class LineSplitter {
    private val buf = java.io.ByteArrayOutputStream()
    private var overflow = false

    sealed class Event {
        class Line(val bytes: ByteArray) : Event()
        object Dropped : Event()
    }

    /** Feeds one byte; returns an event when a line ends. */
    fun push(b: Byte): Event? {
        if (b == 0x0A.toByte()) {
            val event = if (overflow) Event.Dropped else Event.Line(buf.toByteArray())
            buf.reset()
            overflow = false
            return event
        }
        if (overflow) return null
        if (buf.size() == Proto.MAX_LINE - 1) {
            overflow = true
            buf.reset()
            return null
        }
        buf.write(b.toInt())
        return null
    }
}
