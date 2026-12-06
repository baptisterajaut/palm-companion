package palmcompanion.app

import android.content.Context
import android.content.SharedPreferences
import android.util.Log
import palmcompanion.protocol.Notif
import palmcompanion.protocol.NotifStore
import palmcompanion.protocol.PhoneSession

/**
 * Process-wide state shared by the notification listener, the Bluetooth service and the settings screen.
 * Every access to [store] and [session] goes through [lock].
 */
object Hub {
    const val TAG = "PalmCompanion"

    val lock = Any()
    private lateinit var prefs: SharedPreferences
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

    /** Last connection state, for the settings screen. */
    @Volatile
    var status: String = "Palm non connecté"

    /** Called on a status change, from any thread; set by the visible settings screen. */
    @Volatile
    var onStatus: (() -> Unit)? = null

    fun init(ctx: Context) {
        synchronized(lock) {
            if (::prefs.isInitialized) return
            prefs = ctx.applicationContext.getSharedPreferences("state", Context.MODE_PRIVATE)
            // First run, or data wiped: start ids at the current Unix time, above any id handed out before.
            store = NotifStore(prefs.getLong("nextId", System.currentTimeMillis() / 1000))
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
        if (changed.isNotEmpty()) prefs.edit().putLong("nextId", store.nextId).apply()
        changed.forEach { (id, n) -> session?.posted(id, n) }
    }

    fun remove(key: String) = synchronized(lock) {
        store.remove(key).forEach { session?.removed(it) }
    }

    fun log(msg: String) {
        Log.i(TAG, msg)
    }
}
