package palmcompanion.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothServerSocket
import android.bluetooth.BluetoothSocket
import android.companion.CompanionDeviceManager
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import palmcompanion.protocol.LineSplitter
import palmcompanion.protocol.Notif
import palmcompanion.protocol.PhoneSession
import java.io.IOException
import java.util.TimeZone
import java.util.UUID
import java.util.concurrent.LinkedBlockingQueue

/**
 * Foreground service holding the Bluetooth serial (SPP) server the Palm connects to.
 * One Palm at a time: a new connection replaces the previous one.
 */
class LinkService : Service() {
    @Volatile
    private var server: BluetoothServerSocket? = null

    @Volatile
    private var client: BluetoothSocket? = null
    private var acceptThread: Thread? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        Hub.init(this)
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, getString(R.string.link_channel), NotificationManager.IMPORTANCE_MIN))
        startForeground(1, statusNotification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        acceptThread = Thread(::acceptLoop, "spp-accept").apply { start() }
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int) = START_STICKY

    override fun onDestroy() {
        acceptThread?.interrupt()
        closeQuietly(server)
        closeQuietly(client)
        super.onDestroy()
    }

    private fun statusNotification(): Notification =
        Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(Hub.status)
            .setOngoing(true)
            .build()

    /** [s] is shown (settings screen, ongoing notification), [log] goes to the developer log, in English. */
    private fun setStatus(log: String, s: String) {
        Hub.status = s
        Hub.log(log)
        Hub.onStatus?.invoke()
        getSystemService(NotificationManager::class.java).notify(1, statusNotification())
    }

    private fun acceptLoop() {
        val adapter = getSystemService(BluetoothManager::class.java).adapter
        while (!Thread.currentThread().isInterrupted) {
            try {
                // Secure (authenticated + encrypted) RFCOMM: the Treo 650 accepts it.
                val srv = adapter.listenUsingRfcommWithServiceRecord("Palm Companion", SPP_UUID)
                server = srv
                setStatus("waiting for the Palm", getString(R.string.waiting_for_palm))
                while (true) {
                    val sock = srv.accept()
                    if (!associated(sock.remoteDevice.address)) {
                        // Notifications (one-time codes included) only go to a device the user associated.
                        Hub.log("refused unassociated device ${sock.remoteDevice.address}")
                        closeQuietly(sock)
                        continue
                    }
                    closeQuietly(client) // a new Palm connection replaces the old one
                    client = sock
                    Thread({ serve(sock) }, "spp-session").start()
                }
            } catch (e: IOException) {
                setStatus("Bluetooth unavailable: ${e.message}", getString(R.string.bluetooth_unavailable, e.message))
            } catch (e: SecurityException) {
                setStatus("Bluetooth permission missing", getString(R.string.bluetooth_permission_missing))
            }
            closeQuietly(server)
            try {
                Thread.sleep(10_000) // Bluetooth off or busy: retry later
            } catch (e: InterruptedException) {
                return
            }
        }
    }

    /** Runs one Palm session until the link drops. */
    private fun serve(sock: BluetoothSocket) {
        val address = sock.remoteDevice.address
        val name = try { sock.remoteDevice.name } catch (e: SecurityException) { null } ?: address
        val outbox = LinkedBlockingQueue<ByteArray>()
        val session = PhoneSession(object : PhoneSession.Host {
            override fun send(line: ByteArray) {
                // Never blocks: a sleeping Palm stops reading and RFCOMM writes then block for as long as it sleeps.
                if (outbox.size >= OUTBOX_MAX) {
                    Hub.log("Palm not reading, dropping the link (it resyncs on reconnect)")
                    closeQuietly(sock)
                    return
                }
                outbox.put(line)
            }
            // CBA: the reason is PhoneSession's English text, shown untranslated (only on a protocol version mismatch)
            override fun close(reason: String) { setStatus(reason, reason); closeQuietly(sock) }
            override fun log(msg: String) = Hub.log(msg)
            override fun nowSeconds() = System.currentTimeMillis() / 1000
            override fun tzOffsetMinutes() = TimeZone.getDefault().getOffset(System.currentTimeMillis()) / 60_000
            override fun activeNotifs(): List<Pair<Long, Notif>> = Hub.store.snapshot()
            override fun reply(id: Long, text: String) = withKey(id) { l, k -> l.reply(k, text) }
            override fun dismiss(id: Long) = withKey(id) { l, k -> l.dismiss(k) }
            override fun callAction(action: String) = Hub.log("CBA: call control comes in phase 5 ($action)")
            override var lastSeq: Long
                get() = Hub.lastSeq(address)
                set(v) { Hub.setLastSeq(address, v) }
        })
        val writer = Thread({ write(sock, outbox) }, "spp-writer").apply { start() }
        synchronized(Hub.lock) { Hub.session = session }
        setStatus("Palm connected: $name", getString(R.string.palm_connected, name))
        val lines = LineSplitter()
        val buf = ByteArray(1024)
        try {
            val input = sock.inputStream
            while (true) {
                val n = input.read(buf)
                if (n < 0) break // targetSdk 37: end of stream on disconnect
                for (i in 0 until n) {
                    when (val ev = lines.push(buf[i])) {
                        is LineSplitter.Event.Line -> synchronized(Hub.lock) { session.onLine(ev.bytes) } // lock order: Hub, then session
                        is LineSplitter.Event.Dropped -> Hub.log("dropped overlong line")
                        null -> {}
                    }
                }
            }
        } catch (e: IOException) {
            // link dropped
        } finally {
            synchronized(Hub.lock) { if (Hub.session === session) Hub.session = null }
            closeQuietly(sock)
            writer.interrupt()
            if (client === sock) setStatus("Palm disconnected", getString(R.string.palm_disconnected))
        }
    }

    /** Drains [outbox] to the Palm until the link drops; may block as long as the Palm sleeps. */
    private fun write(sock: BluetoothSocket, outbox: LinkedBlockingQueue<ByteArray>) {
        try {
            val out = sock.outputStream
            while (true) out.write(outbox.take())
        } catch (e: IOException) {
            closeQuietly(sock) // the reader then ends the session
        } catch (e: InterruptedException) {
            // session over
        }
    }

    /** True if [address] is one of this app's companion device associations (the Treo, or a test PC). */
    private fun associated(address: String) =
        getSystemService(CompanionDeviceManager::class.java).myAssociations
            .any { it.deviceMacAddress?.toString().equals(address, ignoreCase = true) }

    /** Runs [act] on the Android notification behind Palm id [id]; refused for good if it is gone. */
    private fun withKey(id: Long, act: (NotifListener, String) -> Unit) {
        val key = Hub.keyOf(id) ?: return Hub.log("action on unknown id $id")
        val l = Hub.listener ?: return Hub.log("notification access not granted")
        act(l, key)
    }

    private fun closeQuietly(c: java.io.Closeable?) {
        try { c?.close() } catch (e: IOException) {}
    }

    companion object {
        const val CHANNEL = "link"
        /** CBA: lines waiting for a Palm that stopped reading; past this, drop the link and let the next state dump resync. */
        const val OUTBOX_MAX = 2000
        val SPP_UUID: UUID = UUID.fromString("00001101-0000-1000-8000-00805f9b34fb")
    }
}
