package palmcompanion.protocol

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNotNull
import kotlin.test.assertNull
import kotlin.test.assertTrue

class PhoneSessionTest {
    private val msg = Notif("WhatsApp", "Famille", "Maman", 1_700_000_000, true, "Tu viens dîner ?")

    private class FakeHost : PhoneSession.Host {
        val out = ArrayList<String>()
        val done = ArrayList<String>()
        var closed: String? = null
        val notifs = ArrayList<Pair<Long, Notif>>()
        override var lastSeq = 0L

        override fun send(line: ByteArray) {
            assertTrue(line.last() == 0x0A.toByte())
            out += PalmText.decode(line.copyOf(line.size - 1))
        }

        override fun close(reason: String) { closed = reason }
        override fun log(msg: String) {}
        override fun nowSeconds() = 1_800_000_000L
        override fun tzOffsetMinutes() = 60
        override fun activeNotifs() = notifs
        override fun reply(id: Long, text: String) { done += "reply $id $text" }
        override fun dismiss(id: Long) { done += "dismiss $id" }
        override fun callAction(action: String) { done += "call $action" }
    }

    private fun PhoneSession.palm(line: String) = onLine(PalmText.encode(line))

    @Test
    fun helloDumpsState() {
        val h = FakeHost().apply { notifs += 7L to Notif("Signal", "", "Léa", 1_700_000_001, false, "a\tb") }
        val s = PhoneSession(h)
        s.posted(1, msg) // before HELLO: nothing goes out
        s.palm("HELLO\t2\tTreo 650\t0")
        assertEquals(
            listOf(
                "HELLO\t2\tAndroid\t0", "TIME\t1800000000\t60",
                "NOTIF\t7\tSignal\t\tLéa\t1700000001\t\t0\ta\\tb", "STATE_END",
            ),
            h.out,
        )
        s.posted(8, msg)
        s.removed(7)
        assertEquals(listOf("NOTIF\t8\tWhatsApp\tFamille\tMaman\t1700000000\tr\t0\tTu viens dîner ?", "NOTIF_DEL\t7"), h.out.drop(4))
        assertEquals("rm", String(PhoneSession.notifLine(9, msg.copy(mine = true))[6]))
        assertEquals("4000000000", String(PhoneSession.notifLine(9, msg.copy(thread = 4_000_000_000))[7]))
    }

    @Test
    fun actionsRunOncePerSeq() {
        val h = FakeHost()
        val s = PhoneSession(h)
        s.palm("REPLY\t1\t8\tavant hello") // ignored, no ACK: the Palm resends it after the dump
        s.palm("HELLO\t2\tTreo\t0")
        h.out.clear()
        s.palm("REPLY\t1\t8\tOui j'arrive")
        s.palm("REPLY\t1\t8\tOui j'arrive") // resent after a lost ACK
        s.palm("DISMISS\t2\t9")
        s.palm("CALL_ACT\t3\treject")
        assertEquals(listOf("reply 8 Oui j'arrive", "dismiss 9", "call reject"), h.done)
        assertEquals(listOf("ACK\t1", "ACK\t1", "ACK\t2", "ACK\t3"), h.out)
        assertEquals(3, h.lastSeq)
    }

    @Test
    fun badInputIsDropped() {
        val h = FakeHost()
        val s = PhoneSession(h)
        s.palm("HELLO\t2\tTreo\t0")
        h.out.clear()
        s.palm("REPLY\t01\t8\tx") // bad seq: no ACK possible
        s.palm("garbage")
        s.palm("FUTURE_THING\t1")
        s.onLine(ByteArray(0))
        s.palm("DISMISS\t4\tnope") // bad id: refused for good, still ACKed
        assertEquals(listOf("ACK\t4"), h.out)
        assertEquals(emptyList(), h.done)
    }

    @Test
    fun wrongVersionCloses() {
        val h = FakeHost()
        PhoneSession(h).palm("HELLO\t1\tTreo\t0")
        assertNotNull(h.closed)
        assertEquals(emptyList(), h.out)
    }

    @Test
    fun longNotifIsCut() {
        val n = msg.copy(sender = "S".repeat(500), body = "\\".repeat(2000))
        val line = Proto.format(PhoneSession.notifLine(1, n))
        assertNotNull(line)
        assertTrue(line.size in Proto.MAX_LINE - 2..Proto.MAX_LINE) // a 2-byte escape may not fit the last slot
        val parsed = Proto.parse(line.copyOf(line.size - 1)) as Proto.Result.Ok
        assertEquals(PhoneSession.SHORT_FIELD, parsed.fields[4].size)
        assertEquals(0x85.toByte(), parsed.fields[8].last())
    }
}

class NotifStoreTest {
    private fun n(body: String) = Notif("WhatsApp", "Famille", "Maman", 1, true, body)

    @Test
    fun itemsKeepIdsAndOnlyChangesAreSent() {
        val st = NotifStore(100)
        assertEquals(listOf(100L to n("a"), 101L to n("b")), st.update("k1", listOf("m1" to n("a"), "m2" to n("b"))))
        // the app re-posts with the oldest message dropped and a new one: m1 is kept, only m3 is new
        assertEquals(listOf(102L to n("c")), st.update("k1", listOf("m2" to n("b"), "m3" to n("c"))))
        assertEquals(listOf(103L to n("x")), st.update("k2", listOf("" to n("x"))))
        assertEquals(listOf(103L to n("y")), st.update("k2", listOf("" to n("y")))) // plain notif edited in place
        assertEquals("k1", st.keyOf(101))
        assertEquals(listOf(100L, 101L, 102L, 103L), st.snapshot().map { it.first })
        assertEquals(listOf(100L, 101L, 102L), st.remove("k1"))
        assertNull(st.keyOf(101))
        assertEquals(emptyList(), st.remove("k1"))
        assertEquals(104, st.nextId)
    }

    private val m1 = Notif("WhatsApp", "Famille", "Maman", 1_700_000_000, true, "Tu viens dîner ?\tligne\n2")
    private val m2 = Notif("WhatsApp", "Famille", "Papa", 1_700_000_060, true, "Oui")
    private val mail = Notif("Gmail", "", "Banque", 1_700_000_100, false, "x".repeat(70_000)) // past writeUTF's cap
    private val waKey = "0|com.whatsapp|1|null|10123"
    private val mailKey = "0|com.google.android.gm|7|tag|10456"

    private fun filled() = NotifStore(1000).apply {
        update(waKey, listOf("t1/Maman/1" to m1, "t2/Papa/2" to m2))
        update(mailKey, listOf("" to mail))
    }

    @Test
    fun exportImportKeepsIds() {
        val before = filled()
        val bytes = before.export()
        val after = NotifStore.import(bytes)
        assertEquals(before.nextId, after.nextId)
        assertEquals(waKey, after.keyOf(1000))
        assertEquals(waKey, after.keyOf(1001))
        assertEquals(mailKey, after.keyOf(1002))
        // ids only: no content on disk, so nothing to send until Android re-posts
        assertTrue(after.snapshot().isEmpty())
        val text = String(bytes, Charsets.ISO_8859_1)
        assertTrue("Oui" !in text && "Banque" !in text && "xxxx" !in text)
    }

    @Test
    fun itemStillActiveAfterRestartKeepsItsId() {
        val after = NotifStore.import(filled().export())
        // The listener re-posts the notification: the items come back under their old ids, with their content.
        assertEquals(
            listOf(1000L to m1, 1001L to m2),
            after.update(waKey, listOf("t1/Maman/1" to m1, "t2/Papa/2" to m2)),
        )
        assertEquals(emptyList(), after.update(waKey, listOf("t1/Maman/1" to m1, "t2/Papa/2" to m2)))
        // A changed item keeps its id; a new one gets the next id, never a reused one.
        val edited = m2.copy(body = "Oui, j'arrive")
        val m3 = m1.copy(body = "Super")
        assertEquals(
            listOf(1001L to edited, 1003L to m3),
            after.update(waKey, listOf("t1/Maman/1" to m1, "t2/Papa/2" to edited, "t3/Maman/3" to m3)),
        )
    }

    @Test
    fun goneNotificationsArePruned() {
        val store = NotifStore.import(filled().export())
        assertEquals(listOf(1000L, 1001L), store.prune(setOf(mailKey, "0|other|3|null|1")))
        assertNull(store.keyOf(1000))
        assertNull(store.keyOf(1001))
        assertEquals(mailKey, store.keyOf(1002))
        val reloaded = NotifStore.import(store.export())
        assertNull(reloaded.keyOf(1000))
        assertEquals(mailKey, reloaded.keyOf(1002))
        assertTrue(reloaded.prune(setOf(mailKey)).isEmpty())
    }
}
