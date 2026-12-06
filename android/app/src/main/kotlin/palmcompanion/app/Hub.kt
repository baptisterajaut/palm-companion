package palmcompanion.app

import android.content.Context
import android.content.SharedPreferences
import android.util.AtomicFile
import android.util.Log
import palmcompanion.protocol.Notif
import palmcompanion.protocol.NotifStore
import palmcompanion.protocol.PhoneSession
import java.io.File
import java.io.FileOutputStream
import java.io.IOException

/**
 * Process-wide state shared by the notification listener, the Bluetooth service and the settings screen.
 * Every access to [store] and [session] goes through [lock].
 */
object Hub {
    const val TAG = "PalmCompanion"

    val lock = Any()
    private lateinit var prefs: SharedPreferences
    private lateinit var storeFile: AtomicFile
    lateinit var store: NotifStore
        private set

    /** The live SPP session, if the Palm is connected. */
    var session: PhoneSession? = null

    /** Notification listener, while Android has it bound: it carries out replies and dismissals. */
    @Volatile
    var listener: NotifListener? = null

    @Volatile
    var rebindPending = false

    /**
     * Unbinds then rebinds the notification listener. Android decides whether a listener may see one-time
     * codes when it binds, so a new companion association only takes effect after a rebind.
     */
    fun rebindListener() {
        val l = listener ?: return
        rebindPending = true
        l.requestUnbind()
    }

    /**
     * Last connection state, for the settings screen, in the UI language (set from init on).
     * CBA: resolved when set, so a language change shows from the next link event; keep a resource id if that matters.
     */
    @Volatile
    var status: String = ""

    /** Called on a status change, from any thread; set by the visible settings screen. */
    @Volatile
    var onStatus: (() -> Unit)? = null

    fun init(ctx: Context) {
        synchronized(lock) {
            if (::prefs.isInitialized) return
            status = ctx.getString(R.string.palm_not_connected)
            prefs = ctx.applicationContext.getSharedPreferences("state", Context.MODE_PRIVATE)
            // The store survives restarts so an item keeps its Palm id while its notification lives.
            storeFile = AtomicFile(File(ctx.applicationContext.filesDir, "notifs.bin"))
            store = try {
                NotifStore.import(storeFile.readFully())
            } catch (e: Exception) { // no file yet, or unreadable
                // First run, or data wiped: start ids at the current Unix time, above any id handed out before.
                // "nextId" is where builds before the store file kept it.
                NotifStore(prefs.getLong("nextId", System.currentTimeMillis() / 1000))
            }
        }
    }

    /** Highest action seq carried out, per Palm (Bluetooth address): each Palm numbers its own actions. */
    fun lastSeq(address: String) = prefs.getLong("lastSeq/$address", 0)

    fun setLastSeq(address: String, v: Long) = prefs.edit().putLong("lastSeq/$address", v).apply()

    /** Relay every app (test mode), or only [allowed]. */
    var forwardAll: Boolean
        get() = prefs.getBoolean("forwardAll", true)
        set(v) = prefs.edit().putBoolean("forwardAll", v).apply()

    var allowed: Set<String>
        get() = prefs.getStringSet("allowed", emptySet())!!.toSet()
        set(v) = prefs.edit().putStringSet("allowed", v).apply()

    fun relays(pkg: String) = forwardAll || pkg in allowed

    /** Notification [key] now holds [items]: record them and tell the Palm. */
    fun update(key: String, items: List<Pair<String, Notif>>) = synchronized(lock) {
        val changed = store.update(key, items)
        if (changed.isNotEmpty()) save()
        changed.forEach { (id, n) -> session?.posted(id, n) }
    }

    fun remove(key: String) = synchronized(lock) {
        val ids = store.remove(key)
        ids.forEach { goneKeys[it] = key }
        removed(ids)
    }

    /**
     * Ids of notifications gone from the phone, with their key: a Palm reply to one can still use the reply action
     * NotifListener kept (WhatsApp cancels its notification once replied to). CBA: memory only, the last 256.
     */
    private val goneKeys = object : LinkedHashMap<Long, String>() {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Long, String>?) = size > 256
    }

    /** The Android notification key behind Palm id [id], the notification still there or gone. */
    fun keyOf(id: Long): String? = synchronized(lock) { store.keyOf(id) ?: goneKeys[id] }

    /** [activeKeys] are all the phone's active notifications: forget the others, gone while we were not listening. */
    fun prune(activeKeys: Set<String>) = synchronized(lock) {
        removed(store.prune(activeKeys))
    }

    private fun removed(ids: List<Long>) {
        if (ids.isNotEmpty()) save()
        ids.forEach { session?.removed(it) }
    }

    /** CBA: rewrites the whole store on every change, on the caller's thread; fine for a few dozen notifications. */
    private fun save() {
        var out: FileOutputStream? = null
        try {
            out = storeFile.startWrite()
            out.write(store.export())
            storeFile.finishWrite(out)
        } catch (e: IOException) {
            out?.let { storeFile.failWrite(it) }
            log("store not saved: ${e.message}")
        }
    }

    fun log(msg: String) {
        Log.i(TAG, msg)
    }
}
