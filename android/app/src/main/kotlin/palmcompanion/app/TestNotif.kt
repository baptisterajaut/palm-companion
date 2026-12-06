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

    fun post(ctx: Context, lines: List<Pair<String, String>> = listOf("Testeur" to "Ceci est un test. Réponds-moi depuis le Palm !")) {
        val nm = ctx.getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Test", NotificationManager.IMPORTANCE_DEFAULT))
        val me = Person.Builder().setName("Moi").build()
        val style = Notification.MessagingStyle(me).setConversationTitle("Test Palm Companion")
        if (lines.size == 1) start = System.currentTimeMillis() // a fresh conversation
        lines.forEachIndexed { i, (who, text) ->
            // Stable timestamps: a messaging app keeps each message's time when it re-posts the conversation.
            style.addMessage(text, start + i * 1000L, if (who == "Moi") null else Person.Builder().setName(who).build())
        }
        val reply = PendingIntent.getBroadcast(
            ctx, 0, Intent(ctx, TestReplyReceiver::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE, // mutable: RemoteInput fills it in
        )
        val action = Notification.Action.Builder(null, "Répondre", reply)
            .addRemoteInput(RemoteInput.Builder(KEY).setLabel("Réponse").build())
            .build()
        Hub.log("posting test notification (${lines.size} messages)")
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
            post(ctx, listOf("Testeur" to "Ceci est un test. Réponds-moi depuis le Palm !", "Moi" to text))
        }
    }
}
