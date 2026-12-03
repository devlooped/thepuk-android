package bot.puk.android

import android.graphics.Bitmap

/**
 * The Kotlin half of libthepuk.so's JNI bridge (port/thepuk_android.cpp). BRIDGE_VERSION must equal the library's.
 * Most apps use [ThePukHost] and the [ThePukWidget] composable instead of this object directly.
 *
 * The library runs the puk's whole app: Grok Bot sign-in and bots, voice calls, the 466x466 screen (avatars, word
 * pill, Jarvis ring) and the settings page on http://127.0.0.1:<port>. The host shows the screen as a circle, passes
 * the touches on, and reacts to the callbacks.
 */
object ThePuk {
    const val BRIDGE_VERSION = 2
    const val SIZE = 466  // the screen is SIZE x SIZE pixels, RGB_565
    const val TOUCH_DOWN = 0
    const val TOUCH_MOVE = 1
    const val TOUCH_UP = 2

    /** Long press on the circle (the puk's info card): show the settings page full screen. Any thread. */
    @Volatile var onOpenSettings: () -> Unit = {}

    /** The settings page's Restart (the puk reboots): restart the app, or ignore it. Any thread. */
    @Volatile var onRestart: () -> Unit = {}

    /** Why the library isn't running, or null when it is. */
    var error: String? = null
        private set

    private var started = false

    /**
     * Loads and starts the library once per process: dataDir keeps its settings, bots and Grok Bot sign-in; port is
     * the settings page's. Needs RECORD_AUDIO for the mic (without it the mic hears silence until granted). Returns
     * whether thepuk is running.
     */
    @Synchronized
    fun start(dataDir: String, port: Int = 8080): Boolean {
        if (started) return error == null
        started = true
        error = try {
            System.loadLibrary("thepuk")
            val lib = nativeBridgeVersion()
            when {
                lib != BRIDGE_VERSION -> "libthepuk.so speaks bridge $lib, this app $BRIDGE_VERSION: update both together"
                nativeStart(dataDir, port) != 0 -> "thepuk failed to start (see logcat, tag thepuk)"
                else -> null
            }
        } catch (e: UnsatisfiedLinkError) {
            "libthepuk.so missing or broken: ${e.message}"
        }
        return error == null
    }

    val running: Boolean get() = started && error == null

    /** Copies the screen into bitmap (SIZE x SIZE, RGB_565) if it changed (or force); returns whether it did. */
    fun render(bitmap: Bitmap, force: Boolean = false): Boolean = running && nativeRender(bitmap, force)

    /** A touch on the circle, in screen pixels (0 until SIZE). action: TOUCH_DOWN, TOUCH_MOVE or TOUCH_UP. */
    fun touch(action: Int, x: Int, y: Int) {
        if (running) nativeTouch(action, x, y)
    }

    /** Android's network state, whenever it changes: thepuk shows "No Wi-Fi" and holds calls while offline. */
    fun network(connected: Boolean, ip: String = "", ssid: String = "", rssi: Int = 0) {
        if (running) nativeNetwork(connected, ip, ssid, rssi)
    }

    /**
     * The microphone and speaker to use, as [android.media.AudioDeviceInfo.getId]; 0 (the default) leaves it to
     * Android: the device's own microphone and speaker, or a USB or headset one while it is plugged in.
     */
    fun audioDevices(input: Int = 0, output: Int = 0) {
        if (running) nativeAudioDevices(input, output)
    }

    // Called by the library (any thread).
    @JvmStatic private fun onOpenSettings() = onOpenSettings.invoke()
    @JvmStatic private fun onRestart() = onRestart.invoke()

    @JvmStatic private external fun nativeBridgeVersion(): Int
    @JvmStatic private external fun nativeStart(dataDir: String, port: Int): Int
    @JvmStatic private external fun nativeRender(bitmap: Bitmap, force: Boolean): Boolean
    @JvmStatic private external fun nativeTouch(action: Int, x: Int, y: Int)
    @JvmStatic private external fun nativeNetwork(connected: Boolean, ip: String, ssid: String, rssi: Int)
    @JvmStatic private external fun nativeAudioDevices(input: Int, output: Int)
}
