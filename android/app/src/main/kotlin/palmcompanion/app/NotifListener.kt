package palmcompanion.app

import android.app.Notification
import android.app.PendingIntent
import android.app.Person
import android.app.RemoteInput
import android.content.ComponentName
import android.content.Intent
import android.os.Bundle
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import palmcompanion.protocol.Notif

/** Reads the phone's notifications (the user grants access once) and carries out the Palm's replies and dismissals. */
class NotifListener : NotificationListenerService() {
    override fun onListenerConnected() {
        Hub.init(this)
        Hub.listener = this
        Hub.log("notification listener connected")
        // Notifications already on screen when we (re)start: they keep their stored ids.
        val active = activeNotifications ?: return
        active.forEach { onNotificationPosted(it) }
        // Then forget those removed while we were not listening (app restart, rebind).
        Hub.prune(active.mapTo(HashSet()) { it.key })
    }

    override fun onListenerDisconnected() {
        if (Hub.listener === this) Hub.listener = null
        if (Hub.rebindPending) { // see Hub.rebindListener
            Hub.rebindPending = false
            requestRebind(ComponentName(this, NotifListener::class.java))
        }
    }

    /**
     * Reply actions by notification key, kept after the notification goes (Hub.keyOf): an app may cancel its
     * notification once replied to while its action still works. CBA: memory only, the last 32.
     */
    private val replyActions = object : LinkedHashMap<String, Notification.Action>(16, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, Notification.Action>?) = size > 32
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        if (!relayed(sbn)) return
        replyAction(sbn.notification)?.let { synchronized(replyActions) { replyActions[sbn.key] = it } }
        val items = extract(sbn)
        if (items.isNotEmpty()) Hub.update(sbn.key, items)
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification) {
        Hub.remove(sbn.key)
    }

    private fun relayed(sbn: StatusBarNotification): Boolean {
        val n = sbn.notification
        // Our own test notification always goes through: it is there to test, whatever apps are picked.
        val test = sbn.packageName == packageName && n.channelId == TestNotif.CHANNEL
        // CATEGORY_PROGRESS: uploads and downloads (WhatsApp's media sends are not flagged ongoing)
        return n.flags and (Notification.FLAG_ONGOING_EVENT or Notification.FLAG_GROUP_SUMMARY) == 0 &&
            n.category != Notification.CATEGORY_PROGRESS &&
            (test || sbn.packageName != packageName && Hub.relays(sbn.packageName))
    }

    private fun appLabel(pkg: String): String = try {
        packageManager.getApplicationLabel(packageManager.getApplicationInfo(pkg, 0)).toString()
    } catch (e: Exception) {
        pkg
    }

    /** One item per message for messaging notifications, else one item for the whole notification. */
    private fun extract(sbn: StatusBarNotification): List<Pair<String, Notif>> {
        val n = sbn.notification
        val x = n.extras
        val app = appLabel(sbn.packageName)
        val canReply = replyAction(n) != null
        val title = x.getCharSequence(Notification.EXTRA_TITLE)?.toString() ?: ""
        @Suppress("DEPRECATION") // the typed overload needs API 33+, which minSdk is; kept simple
        val messages = x.getParcelableArray(Notification.EXTRA_MESSAGES)
        val thread = threadId(sbn)
        if (messages != null) {
            val conversation = x.getCharSequence(Notification.EXTRA_CONVERSATION_TITLE)?.toString() ?: title
            val list = Notification.MessagingStyle.Message.getMessagesFromBundleArray(messages)
            // A message with no sender is the phone owner's own (e.g. a reply sent from the Palm).
            val self = x.getParcelable(Notification.EXTRA_MESSAGING_PERSON, Person::class.java)?.name?.toString() ?: ""
            return list.map { m ->
                val sender = m.senderPerson?.name?.toString() ?: self
                // Persisted (Hub): a hash, so neither the sender nor the text lands on disk. toString(): a Spanned
                // text's hashCode may cover its spans, not stable across processes.
                "${m.timestamp}/${(sender + "\u0000" + m.text?.toString()).hashCode()}" to
                    Notif(app, conversation, sender, m.timestamp / 1000, canReply, m.text?.toString() ?: "",
                        mine = m.senderPerson == null, thread = thread)
            }
        }
        val body = (x.getCharSequence(Notification.EXTRA_BIG_TEXT) ?: x.getCharSequence(Notification.EXTRA_TEXT))
            ?.toString() ?: ""
        if (title.isEmpty() && body.isEmpty()) return emptyList()
        return listOf("" to Notif(app, "", title, sbn.postTime / 1000, canReply, body, thread = thread))
    }

    private val threadSourceLogged = HashSet<String>()

    /**
     * A conversation id that survives title changes (mentions, "X vous a cité", message counts), hashed so no
     * chat id leaves the phone: the conversation shortcut, Android's standard for messaging apps. 0 without one:
     * the Palm groups by title. Not the notification's tag and id: an app reusing one notification for all its
     * chats would merge them, and a reply could go to the wrong person.
     */
    private fun threadId(sbn: StatusBarNotification): Long {
        val shortcut = sbn.notification.shortcutId
        if (threadSourceLogged.add(sbn.packageName))
            Hub.log("threads of ${sbn.packageName}: ${if (shortcut != null) "shortcut" else "title"}")
        if (shortcut == null) return 0
        val h = (sbn.packageName + "\u0000" + shortcut).hashCode().toLong() and 0xFFFFFFFFL
        return if (h == 0L) 1 else h
    }

    private fun replyAction(n: Notification): Notification.Action? =
        n.actions?.firstOrNull { a -> a.remoteInputs?.any { it.allowFreeFormInput } == true }

    private fun find(key: String): StatusBarNotification? = getActiveNotifications(arrayOf(key))?.firstOrNull()

    /** Sends [text] through the notification's quick-reply action. */
    fun reply(key: String, text: String) {
        val live = find(key)?.let { replyAction(it.notification) }
        val action = live ?: synchronized(replyActions) { replyActions[key] }
            ?: return Hub.log("reply: no reply action")
        val inputs = action.remoteInputs
        val results = Bundle().apply { inputs.filter { it.allowFreeFormInput }.forEach { putCharSequence(it.resultKey, text) } }
        val intent = Intent().addFlags(Intent.FLAG_RECEIVER_FOREGROUND)
        RemoteInput.addResultsToIntent(inputs, intent, results)
        try {
            action.actionIntent.send(this, 0, intent)
            Hub.log(if (live != null) "reply sent" else "reply sent with the kept action (notification gone)")
        } catch (e: PendingIntent.CanceledException) {
            Hub.log(if (live != null) "reply: intent cancelled" else "reply: kept action refused (notification gone)")
        }
    }

    fun dismiss(key: String) = cancelNotification(key)
}
