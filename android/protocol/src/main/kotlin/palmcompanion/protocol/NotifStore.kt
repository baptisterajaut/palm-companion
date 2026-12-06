package palmcompanion.protocol

/** One notification item as the Palm sees it (one NOTIF line). Strings are Android text, not yet converted. */
data class Notif(
    val app: String,
    val conversation: String,
    val sender: String,
    val posted: Long, // unix seconds
    val canReply: Boolean,
    val body: String,
)

/**
 * Maps Android notifications to Palm ids. One Android notification (its key) can hold several items:
 * a messaging notification gives one item per message, so the Palm keeps each message in its history.
 * Items are keyed by (notification key, item key); an item keeps its id for as long as its notification lives.
 * Not thread-safe: the caller serialises access.
 */
class NotifStore(nextId: Long) {
    /** Next id to hand out; the caller persists it so ids never repeat across restarts. */
    var nextId = nextId
        private set

    private class Entry(val id: Long, var notif: Notif)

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

    /** The Android notification key behind Palm id [id], if still active. */
    fun keyOf(id: Long): String? = keyById[id]

    /** Every active item, oldest notification first. */
    fun snapshot(): List<Pair<Long, Notif>> = byKey.values.flatMap { m -> m.values.map { it.id to it.notif } }
}
