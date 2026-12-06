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

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        if (!relayed(sbn)) return
        val items = extract(sbn)
        if (items.isNotEmpty()) Hub.update(sbn.key, items)
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification) {
        Hub.remove(sbn.key)
    }

    private fun relayed(sbn: StatusBarNotification): Boolean {
        val n = sbn.notification
        return (sbn.packageName != packageName || n.channelId == TestNotif.CHANNEL) &&
            n.flags and (Notification.FLAG_ONGOING_EVENT or Notification.FLAG_GROUP_SUMMARY) == 0 &&
            Hub.relays(sbn.packageName)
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
        if (messages != null) {
            val conversation = x.getCharSequence(Notification.EXTRA_CONVERSATION_TITLE)?.toString() ?: title
            val list = Notification.MessagingStyle.Message.getMessagesFromBundleArray(messages)
            // A message with no sender is the phone owner's own (e.g. a reply sent from the Palm).
            val self = x.getParcelable(Notification.EXTRA_MESSAGING_PERSON, Person::class.java)?.name?.toString() ?: ""
            // Seen with WhatsApp's "X vous a cité": a message with no text. Its notification text stands in.
            // CBA: the log describes such notifications (keys, types, lengths; no content) until we know their shape.
            val fallback = (x.getCharSequence(Notification.EXTRA_BIG_TEXT) ?: x.getCharSequence(Notification.EXTRA_TEXT))
                ?.toString() ?: ""
            if (list.any { it.text.isNullOrBlank() }) Hub.log("blank message from ${sbn.packageName}: ${shape(x, list)}")
            return list.map { m ->
                val sender = m.senderPerson?.name?.toString() ?: self
                // Persisted (Hub): a hash, so neither the sender nor the text lands on disk. toString(): a Spanned
                // text's hashCode may cover its spans, not stable across processes.
                "${m.timestamp}/${(sender + "\u0000" + m.text?.toString()).hashCode()}" to
                    Notif(app, conversation, sender, m.timestamp / 1000, canReply,
                        m.text?.toString()?.takeIf { it.isNotBlank() } ?: fallback, mine = m.senderPerson == null)
            }
        }
        val body = (x.getCharSequence(Notification.EXTRA_BIG_TEXT) ?: x.getCharSequence(Notification.EXTRA_TEXT))
            ?.toString() ?: ""
        if (title.isEmpty() && body.isEmpty()) return emptyList()
        return listOf("" to Notif(app, "", title, sbn.postTime / 1000, canReply, body))
    }

    /** The notification's extras and messages as keys, types and lengths only: no text leaves the phone's log. */
    private fun shape(x: Bundle, list: List<Notification.MessagingStyle.Message>): String {
        fun describe(b: Bundle?): String = b?.keySet()?.sorted()?.joinToString(",") { k ->
            @Suppress("DEPRECATION") val v = b.get(k)
            "$k=" + when (v) {
                is CharSequence -> "cs${v.length}"
                null -> "null"
                else -> v.javaClass.simpleName
            }
        } ?: "-"
        val msgs = list.joinToString(" | ") { m ->
            "text=${m.text?.length ?: "null"} mime=${m.dataMimeType} sender=${m.senderPerson != null} extras{${describe(m.extras)}}"
        }
        return "extras{${describe(x)}} messages[$msgs]"
    }

    private fun replyAction(n: Notification): Notification.Action? =
        n.actions?.firstOrNull { a -> a.remoteInputs?.any { it.allowFreeFormInput } == true }

    private fun find(key: String): StatusBarNotification? = getActiveNotifications(arrayOf(key))?.firstOrNull()

    /** Sends [text] through the notification's quick-reply action. */
    fun reply(key: String, text: String) {
        val sbn = find(key) ?: return Hub.log("reply: notification gone")
        val action = replyAction(sbn.notification) ?: return Hub.log("reply: no reply action")
        val inputs = action.remoteInputs
        val results = Bundle().apply { inputs.filter { it.allowFreeFormInput }.forEach { putCharSequence(it.resultKey, text) } }
        val intent = Intent().addFlags(Intent.FLAG_RECEIVER_FOREGROUND)
        RemoteInput.addResultsToIntent(inputs, intent, results)
        try {
            action.actionIntent.send(this, 0, intent)
            Hub.log("reply sent")
        } catch (e: PendingIntent.CanceledException) {
            Hub.log("reply: intent cancelled")
        }
    }

    fun dismiss(key: String) = cancelNotification(key)
}
