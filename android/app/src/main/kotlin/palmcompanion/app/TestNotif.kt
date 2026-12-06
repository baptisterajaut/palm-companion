package palmcompanion.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Person
import android.app.RemoteInput
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * A test conversation notification with a quick-reply action, wired like a messaging app's, so the whole
 * relay path (NOTIF, REPLY through RemoteInput, DISMISS) can be tried without messaging a real contact.
 * Post it from the settings screen, or: adb shell am start --activity-single-top -n palmcompanion.app/.MainActivity --ez test true
 */
object TestNotif {
    const val CHANNEL = "test"
    private const val ID = 42
    private const val KEY = "reply"
    private var start = 0L // CBA: lost if the process dies between post and reply; fine for a test notification

    /** Posts the test conversation: the tester's message, then the user's [reply] if there is one. */
    fun post(ctx: Context, reply: String? = null) {
        val nm = ctx.getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, ctx.getString(R.string.test_channel), NotificationManager.IMPORTANCE_DEFAULT))
        val me = Person.Builder().setName(ctx.getString(R.string.test_me)).build()
        val style = Notification.MessagingStyle(me).setConversationTitle(ctx.getString(R.string.test_title))
        if (reply == null) start = System.currentTimeMillis() // a fresh conversation
        // Stable timestamps: a messaging app keeps each message's time when it re-posts the conversation.
        style.addMessage(ctx.getString(R.string.test_message), start, Person.Builder().setName(ctx.getString(R.string.test_sender)).build())
        if (reply != null) style.addMessage(reply, start + 1000L, null as Person?) // no sender: the user
        val replyIntent = PendingIntent.getBroadcast(
            ctx, 0, Intent(ctx, TestReplyReceiver::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE, // mutable: RemoteInput fills it in
        )
        val action = Notification.Action.Builder(null, ctx.getString(R.string.test_reply_action), replyIntent)
            .addRemoteInput(RemoteInput.Builder(KEY).setLabel(ctx.getString(R.string.test_reply_label)).build())
            .build()
        Hub.log("posting test notification (${if (reply == null) 1 else 2} messages)")
        nm.notify(
            ID,
            Notification.Builder(ctx, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_chat)
                .setStyle(style)
                .addAction(action)
                .build(),
        )
    }

    /** Receives the quick reply, logs it and shows it in the conversation. */
    class TestReplyReceiver : BroadcastReceiver() {
        override fun onReceive(ctx: Context, intent: Intent) {
            val text = RemoteInput.getResultsFromIntent(intent)?.getCharSequence(KEY)?.toString() ?: return
            Hub.log("test reply received: $text")
            post(ctx, text)
        }
    }
}
