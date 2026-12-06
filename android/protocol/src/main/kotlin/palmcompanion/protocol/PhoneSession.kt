package palmcompanion.protocol

/**
 * Phone side of one SPP session (PROTOCOL.md, "Session"). Transport-free: lines come in through
 * [onLine], go out through [Host.send]. Thread-safe: the socket reader and the notification
 * listener call it from different threads.
 */
class PhoneSession(private val host: Host) {
    interface Host {
        fun send(line: ByteArray)
        fun close(reason: String)
        fun log(msg: String)

        /** Current phone state for the dump that follows HELLO. */
        fun nowSeconds(): Long
        fun tzOffsetMinutes(): Int
        fun activeNotifs(): List<Pair<Long, Notif>>

        /** Palm actions. Each must be carried out or definitively refused when it returns. */
        fun reply(id: Long, text: String)
        fun dismiss(id: Long)
        fun callAction(action: String)

        /** Highest action seq this Palm had carried out, persisted across restarts. One counter per Palm. */
        var lastSeq: Long
    }

    private var open = false

    @Synchronized
    fun onLine(line: ByteArray) {
        if (line.isEmpty()) return // keepalive
        val msg = when (val r = Proto.parse(line)) {
            is Proto.Result.Ok -> r
            is Proto.Result.Err -> return host.log("dropped line: ${r.code}")
        }
        val f = msg.fields
        when (msg.type) {
            "HELLO" -> hello(f)
            "REPLY" -> action(f[1]) { host.reply(uint(f[2]) ?: return@action, PalmText.decode(f[3])) }
            "DISMISS" -> action(f[1]) { host.dismiss(uint(f[2]) ?: return@action) }
            "CALL_ACT" -> action(f[1]) { host.callAction(PalmText.decode(f[2])) }
            else -> host.log("ignored ${msg.type}")
        }
    }

    /** A notification item appeared or changed on the phone. */
    @Synchronized
    fun posted(id: Long, n: Notif) {
        if (open) sendBytes(notifLine(id, n))
    }

    /** A notification item is gone from the phone. */
    @Synchronized
    fun removed(id: Long) {
        if (open) send(listOf("NOTIF_DEL", id.toString()))
    }

    private fun hello(f: List<ByteArray>) {
        val version = uint(f[1])
        if (version != VERSION) return host.close("Palm speaks protocol version ${PalmText.decode(f[1])}, phone speaks $VERSION")
        open = true
        send(listOf("HELLO", VERSION.toString(), "Android", "0"))
        send(listOf("TIME", host.nowSeconds().toString(), host.tzOffsetMinutes().toString()))
        for ((id, n) in host.activeNotifs()) sendBytes(notifLine(id, n))
        // CBA: no CALL in the dump until phase 5 (calls)
        send(listOf("STATE_END"))
    }

    /** Runs a Palm action once per seq, then ACKs it (also when repeated). Before HELLO: ignored. */
    private inline fun action(seqField: ByteArray, run: () -> Unit) {
        if (!open) return host.log("action before HELLO ignored")
        val seq = uint(seqField) ?: return host.log("bad seq")
        if (seq > host.lastSeq) {
            run()
            host.lastSeq = seq
        }
        send(listOf("ACK", seq.toString()))
    }

    private fun uint(b: ByteArray) = Proto.parseUint(String(b, Charsets.US_ASCII))

    private fun send(fields: List<String>) = sendBytes(fields.map { PalmText.encode(it) })

    private fun sendBytes(fields: List<ByteArray>) {
        host.send(Proto.format(fields) ?: error("line too long: ${String(fields[0])}"))
    }

    companion object {
        /** PROTOCOL.md: 2 added NOTIF's thread field. */
        const val VERSION = 2L

        /** Cap on app, conversation and sender, so the body keeps most of the line. */
        const val SHORT_FIELD = 96

        /** Builds a NOTIF line's fields, cutting text so the line fits (PROTOCOL.md: phone truncates). */
        fun notifLine(id: Long, n: Notif): List<ByteArray> {
            val head = listOf(
                PalmText.encode("NOTIF"), PalmText.encode(id.toString()),
                PalmText.truncate(PalmText.encode(n.app), SHORT_FIELD),
                PalmText.truncate(PalmText.encode(n.conversation), SHORT_FIELD),
                PalmText.truncate(PalmText.encode(n.sender), SHORT_FIELD),
                PalmText.encode(n.posted.toString()),
                PalmText.encode((if (n.canReply) "r" else "") + (if (n.mine) "m" else "")),
                PalmText.encode(n.thread.toString()),
            )
            val room = Proto.MAX_LINE - 1 - head.sumOf { PalmText.wireSize(it) } - head.size // tabs
            return head + PalmText.truncate(PalmText.encode(n.body), room)
        }
    }
}
