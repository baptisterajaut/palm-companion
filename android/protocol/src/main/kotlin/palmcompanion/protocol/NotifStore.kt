package palmcompanion.protocol

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.IOException

/** One notification item as the Palm sees it (one NOTIF line). Strings are Android text, not yet converted. */
data class Notif(
    val app: String,
    val conversation: String,
    val sender: String,
    val posted: Long, // unix seconds
    val canReply: Boolean,
    val body: String,
    val mine: Boolean = false, // the phone owner's own message (a reply), NOTIF flag "m"
    val thread: Long = 0, // stable conversation id (NOTIF thread), 0 = none: the Palm groups by app and conversation
)

/**
 * Maps Android notifications to Palm ids. One Android notification (its key) can hold several items:
 * a messaging notification gives one item per message, so the Palm keeps each message in its history.
 * Items are keyed by (notification key, item key); an item keeps its id for as long as its notification lives,
 * across app restarts too when the caller persists [export] and restores it with [import]. Only keys and ids are
 * persisted, never notification content: a restored item gets its content back when Android re-posts it.
 * Not thread-safe: the caller serialises access.
 */
class NotifStore(nextId: Long) {
    /** Next id to hand out; the caller persists it so ids never repeat across restarts. */
    var nextId = nextId
        private set

    private class Entry(val id: Long, var notif: Notif?) // null: restored by import, content not known yet

    private val byKey = LinkedHashMap<String, LinkedHashMap<String, Entry>>()
    private val keyById = HashMap<Long, String>()

    /**
     * Applies the current content of notification [key]. Returns the items to send (new or changed).
     * Items missing from [items] are kept: messaging apps drop old messages from the notification
     * while the conversation is still unread, and those stay active until the notification goes.
     */
    fun update(key: String, items: List<Pair<String, Notif>>): List<Pair<Long, Notif>> {
        val entries = byKey.getOrPut(key) { LinkedHashMap() }
        val changed = ArrayList<Pair<Long, Notif>>()
        for ((itemKey, notif) in items) {
            val e = entries[itemKey]
            if (e == null) {
                val id = nextId
                nextId = if (nextId == 0xFFFF_FFFFL) 1 else nextId + 1 // CBA: wraps after 4 billion items
                entries[itemKey] = Entry(id, notif)
                keyById[id] = key
                changed += id to notif
            } else if (e.notif != notif) {
                e.notif = notif
                changed += e.id to notif
            }
        }
        return changed
    }

    /** Notification [key] is gone from the phone. Returns the ids to delete on the Palm. */
    fun remove(key: String): List<Long> {
        val entries = byKey.remove(key) ?: return emptyList()
        return entries.values.map { keyById.remove(it.id); it.id }
    }

    /**
     * Drops every notification whose key is not in [activeKeys] (the phone's full list of active notifications):
     * after a restart, the ones removed while the app was not running. Returns the ids to delete on the Palm.
     */
    fun prune(activeKeys: Set<String>): List<Long> =
        byKey.keys.filter { it !in activeKeys }.flatMap { remove(it) }

    /** The Android notification key behind Palm id [id], if still active. */
    fun keyOf(id: Long): String? = keyById[id]

    /** Every active item whose content is known, oldest notification first. */
    fun snapshot(): List<Pair<Long, Notif>> =
        byKey.values.flatMap { m -> m.values.mapNotNull { e -> e.notif?.let { e.id to it } } }

    /** [nextId] and every (notification key, item key, id), without content, for the caller to persist. */
    fun export(): ByteArray {
        val bytes = ByteArrayOutputStream()
        DataOutputStream(bytes).run {
            writeLong(nextId)
            writeInt(byKey.size)
            for ((key, entries) in byKey) {
                writeStr(key)
                writeInt(entries.size)
                for ((itemKey, e) in entries) {
                    writeStr(itemKey)
                    writeLong(e.id)
                }
            }
        }
        return bytes.toByteArray()
    }

    companion object {
        /** Restores a store from [export]'s output. Throws on truncated or corrupt data. */
        fun import(data: ByteArray): NotifStore = DataInputStream(ByteArrayInputStream(data)).run {
            val store = NotifStore(readLong())
            repeat(readInt()) {
                val key = readStr()
                val entries = store.byKey.getOrPut(key) { LinkedHashMap() }
                repeat(readInt()) {
                    val itemKey = readStr()
                    val id = readLong()
                    entries[itemKey] = Entry(id, null)
                    store.keyById[id] = key
                }
            }
            store
        }

        // Length-prefixed UTF-8 (writeUTF caps strings at 64 KB).
        private fun DataOutputStream.writeStr(s: String) {
            val b = s.toByteArray()
            writeInt(b.size)
            write(b)
        }

        private fun DataInputStream.readStr(): String {
            val n = readInt()
            if (n !in 0..available()) throw IOException("corrupt store") // not an out-of-memory crash loop
            return String(ByteArray(n).also { readFully(it) })
        }
    }
}
