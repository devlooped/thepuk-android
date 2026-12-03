package bot.puk.android

import android.app.AlarmManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.wifi.WifiManager
import android.os.Process
import android.util.Log
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.FlowPreview
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.debounce
import kotlinx.coroutines.launch
import java.io.File
import java.net.Inet4Address
import java.util.concurrent.atomic.AtomicBoolean

/**
 * thepuk in an app: starts libthepuk.so ([ThePuk]) once per process, tells it about Android's network, and keeps the
 * state the composables show ([status], [settingsOpen]). [ThePukWidget] starts it the first time it is shown; it then
 * runs as long as the process does, so an answer that comes late is still heard.
 */
object ThePukHost {
    sealed interface Status {
        data object Starting : Status
        data object Running : Status
        data class Failed(val message: String) : Status
    }

    /** The settings page's port, on 127.0.0.1 only. Set before the first [start] to change it. */
    @Volatile var port = 8080
    val settingsUrl: String get() = "http://127.0.0.1:$port/"

    /**
     * What the settings page's Restart does (the puk reboots there): by default the app restarts. Set before the first
     * [start] to do something else.
     */
    @Volatile var onRestart: (Context) -> Unit = ::restartApp

    private val _status = MutableStateFlow<Status>(Status.Starting)
    val status: StateFlow<Status> = _status

    /** The settings page full screen: thepuk asks for it (press and hold the circle); [closeSettings] or back closes it. */
    private val _settingsOpen = MutableStateFlow(false)
    val settingsOpen: StateFlow<Boolean> = _settingsOpen
    fun openSettings() { _settingsOpen.value = true }
    fun closeSettings() { _settingsOpen.value = false }

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val started = AtomicBoolean(false)
    // replay = 1: the first notice can arrive before the collector subscribes.
    private val networkChanged = MutableSharedFlow<Unit>(replay = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST)

    /** Starts thepuk (once; later calls do nothing). Its settings, bots and sign-ins are kept in filesDir/thepuk. */
    fun start(context: Context) {
        if (!started.compareAndSet(false, true)) return
        val app = context.applicationContext
        ThePuk.onOpenSettings = { openSettings() }
        ThePuk.onRestart = { onRestart(app) }
        scope.launch {
            val dir = File(app.filesDir, "thepuk").apply { mkdirs() }
            _status.value = if (ThePuk.start(dir.path, port)) Status.Running
                else Status.Failed(ThePuk.error ?: "the puk didn't start")
            if (_status.value == Status.Running) watchNetwork(app)
            else Log.e(TAG, "thepuk: ${(_status.value as Status.Failed).message}")
        }
    }

    /** The network is Android's: thepuk learns here whether there is one (without it, it says so and doesn't call). */
    @OptIn(FlowPreview::class)
    private fun watchNetwork(context: Context) {
        val connectivity = context.getSystemService(ConnectivityManager::class.java)
        scope.launch {
            networkChanged.debounce(500).collect {  // the signal changes often: half a second's notices as one
                val n = readNetwork(context, connectivity)
                ThePuk.network(n.connected, n.ip, n.ssid, n.rssi)
            }
        }
        networkChanged.tryEmit(Unit)
        connectivity.registerDefaultNetworkCallback(object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) { networkChanged.tryEmit(Unit) }
            override fun onCapabilitiesChanged(network: Network, capabilities: NetworkCapabilities) { networkChanged.tryEmit(Unit) }
            override fun onLost(network: Network) { networkChanged.tryEmit(Unit) }
        })
    }

    private data class NetworkState(val connected: Boolean, val ip: String, val ssid: String, val rssi: Int)

    // The default network: its IPv4 address, and on Wi-Fi its name and signal (the name only where the app may read
    // it; thepuk shows "Wi-Fi" otherwise). Ethernet and mobile data count as a strong signal.
    private fun readNetwork(context: Context, connectivity: ConnectivityManager): NetworkState {
        val network = connectivity.activeNetwork
        val caps = network?.let { connectivity.getNetworkCapabilities(it) }
        val online = caps?.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) == true
        if (!online) return NetworkState(false, "", "", 0)
        val ip = connectivity.getLinkProperties(network)?.linkAddresses
            ?.map { it.address }?.firstOrNull { it is Inet4Address }?.hostAddress.orEmpty()
        if (!caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) return NetworkState(true, ip, "", -40)
        @Suppress("DEPRECATION")
        val info = runCatching { context.getSystemService(WifiManager::class.java).connectionInfo }.getOrNull()
        val ssid = info?.ssid?.removeSurrounding("\"")?.takeIf { it.isNotBlank() && it != "<unknown ssid>" }.orEmpty()
        val rssi = info?.rssi?.takeIf { it in -110..-1 } ?: -60
        return NetworkState(true, ip, ssid, rssi)
    }

    /** The default [onRestart]: the app starts again a moment after its process ends. */
    fun restartApp(context: Context) {
        scope.launch {
            delay(1_000)  // the page's answer goes out first
            val intent = context.packageManager.getLaunchIntentForPackage(context.packageName)
                ?.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
            if (intent != null) {
                val pending = PendingIntent.getActivity(context, 0, intent, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_CANCEL_CURRENT)
                context.getSystemService(AlarmManager::class.java).set(AlarmManager.RTC, System.currentTimeMillis() + 1_500, pending)
            }
            Log.i(TAG, "the settings page asked for a restart: restarting the app")
            Process.killProcess(Process.myPid())
        }
    }

    private const val TAG = "thepuk"
}
