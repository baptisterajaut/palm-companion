package palmcompanion.app

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.bluetooth.BluetoothManager
import android.companion.AssociationInfo
import android.companion.AssociationRequest
import android.companion.BluetoothDeviceFilter
import android.companion.CompanionDeviceManager
import android.content.IntentSender
import android.service.notification.NotificationListenerService
import android.content.ComponentName
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Bundle
import android.provider.Settings
import android.view.View
import android.view.WindowInsets
import android.widget.Toast
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.Switch
import android.widget.TextView

/** Settings screen: permissions, Treo association, notification access, which apps to relay, link status. */
class MainActivity : Activity() {
    private lateinit var status: TextView
    private lateinit var apps: ListView
    private var entries: List<Pair<String, String>> = emptyList() // package to label

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Hub.init(this)
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        // Android 15+ draws apps edge to edge: keep the content clear of the status and navigation bars.
        root.setOnApplyWindowInsetsListener { v, insets ->
            val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
            v.setPadding(bars.left + 32, bars.top + 32, bars.right + 32, bars.bottom + 32)
            insets
        }
        status = TextView(this).apply { textSize = 16f }
        root.addView(status)
        root.addView(button(R.string.grant_permissions) {
            requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.POST_NOTIFICATIONS), 1)
        })
        root.addView(button(R.string.associate_palm) { pickTreo() })
        root.addView(button(R.string.notification_access) {
            startActivity(
                Intent(Settings.ACTION_NOTIFICATION_LISTENER_DETAIL_SETTINGS)
                    .putExtra(Settings.EXTRA_NOTIFICATION_LISTENER_COMPONENT_NAME, ComponentName(this, NotifListener::class.java).flattenToString())
            )
        })
        root.addView(button(R.string.start_link) { startForegroundService(Intent(this, LinkService::class.java)) })
        root.addView(button(R.string.test_notification) { TestNotif.post(this) })
        root.addView(Switch(this).apply {
            setText(R.string.relay_all)
            isChecked = Hub.forwardAll
            setOnCheckedChangeListener { _, on -> Hub.forwardAll = on; showApps() }
        })
        apps = ListView(this).apply {
            choiceMode = ListView.CHOICE_MODE_MULTIPLE
            setOnItemClickListener { _, _, pos, _ ->
                val pkg = entries[pos].first
                Hub.allowed = if (isItemChecked(pos)) Hub.allowed + pkg else Hub.allowed - pkg
            }
        }
        root.addView(apps, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
        setContentView(root)
        showApps()
        if (intent.getBooleanExtra("test", false)) TestNotif.post(this)
        // Opening the app (re)starts the link: an app update stops the service.
        if (granted(Manifest.permission.BLUETOOTH_CONNECT)) startForegroundService(Intent(this, LinkService::class.java))
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        if (intent.getBooleanExtra("test", false)) TestNotif.post(this)
    }

    override fun onResume() {
        super.onResume()
        // Access granted but listener not bound (e.g. after an update or a force-stop): ask Android to bind it again.
        val me = ComponentName(this, NotifListener::class.java)
        if (Hub.listener == null && getSystemService(android.app.NotificationManager::class.java).isNotificationListenerAccessGranted(me)) {
            NotificationListenerService.requestRebind(me)
        }
        Hub.onStatus = { runOnUiThread { refresh() } }
        refresh()
    }

    override fun onPause() {
        Hub.onStatus = null
        super.onPause()
    }

    private val cdm get() = getSystemService(CompanionDeviceManager::class.java)

    /**
     * Companion device association with the Treo, as smartwatches do. It exempts the app from the
     * Android 15+ redaction of one-time codes in notifications, and lets the link service start from
     * the background. The Treo must already be paired with the phone.
     */
    private fun pickTreo() {
        val bonded = try {
            getSystemService(BluetoothManager::class.java).adapter.bondedDevices.toList()
        } catch (e: SecurityException) {
            return toastStatus(getString(R.string.allow_bluetooth_first))
        }
        if (bonded.isEmpty()) return toastStatus(getString(R.string.pair_palm_first))
        val names = bonded.map { d -> (try { d.name } catch (e: SecurityException) { null } ?: "?") + "  " + d.address }
        AlertDialog.Builder(this)
            .setTitle(R.string.which_device)
            .setItems(names.toTypedArray()) { _, i -> associate(bonded[i].address) }
            .show()
    }

    private fun associate(address: String) {
        val req = AssociationRequest.Builder()
            .addDeviceFilter(BluetoothDeviceFilter.Builder().setAddress(address).build())
            .setSingleDevice(true) // also matches an already bonded device
            .build()
        cdm.associate(req, mainExecutor, object : CompanionDeviceManager.Callback() {
            override fun onAssociationPending(intentSender: IntentSender) {
                startIntentSenderForResult(intentSender, 2, null, 0, 0, 0)
            }

            override fun onAssociationCreated(info: AssociationInfo) {
                Hub.rebindListener() // the one-time-code exemption only applies from the next bind
                refresh()
            }

            override fun onFailure(error: CharSequence?) = toastStatus(getString(R.string.association_refused, error))
        })
    }

    private fun toastStatus(msg: String) {
        Toast.makeText(this, msg, Toast.LENGTH_LONG).show()
    }

    private fun button(label: Int, onClick: () -> Unit) = Button(this).apply { setText(label); setOnClickListener { onClick() } }

    private fun granted(p: String) = checkSelfPermission(p) == PackageManager.PERMISSION_GRANTED

    private fun refresh() {
        val ok = getString(R.string.granted)
        val no = getString(R.string.not_granted)
        val bt = if (granted(Manifest.permission.BLUETOOTH_CONNECT)) ok else no
        val access = if (Hub.listener != null) ok else no
        val devices = cdm.myAssociations.mapNotNull { it.deviceMacAddress?.toString()?.uppercase() }
        val treo = devices.joinToString().ifEmpty { getString(R.string.no_association) }
        status.text = getString(R.string.status_details, Hub.status, treo, bt, access)
    }

    /** The allowlist: every launchable app, checked when relayed. Hidden while everything is relayed. */
    private fun showApps() {
        apps.visibility = if (Hub.forwardAll) View.GONE else View.VISIBLE
        if (Hub.forwardAll) return
        val launcher = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
        entries = packageManager.queryIntentActivities(launcher, 0)
            .map { it.activityInfo.packageName to it.loadLabel(packageManager).toString() }
            .distinctBy { it.first }
            .sortedBy { it.second.lowercase() }
        apps.adapter = ArrayAdapter(this, android.R.layout.simple_list_item_multiple_choice, entries.map { it.second })
        val allowed = Hub.allowed
        entries.forEachIndexed { i, (pkg, _) -> apps.setItemChecked(i, pkg in allowed) }
    }
}
