package bot.puk.android

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.os.SystemClock
import android.view.InputDevice
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.PointerInputScope
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** How often the screen is checked for a change (~30 pictures a second while it animates). */
private const val FRAME_MS = 33L

/**
 * The puk: its 466x466 screen in a circle, as large as fits in [modifier]. Used as the puk is: tap to talk, swipe to
 * change bot, press and hold for its settings (show [ThePukSettings] somewhere above it). Starts thepuk the first time
 * it is shown ([ThePukHost.start]). What thepuk draws is copied off the main thread into two alternating Bitmaps, and
 * the circle is only redrawn when it changes.
 */
@Composable
fun ThePukWidget(modifier: Modifier = Modifier, textColor: Color = Color.White) {
    val context = LocalContext.current
    LaunchedEffect(Unit) { ThePukHost.start(context) }
    when (val status = ThePukHost.status.collectAsState().value) {
        ThePukHost.Status.Starting -> ThePukMessage("the puk is starting…", textColor, modifier)
        is ThePukHost.Status.Failed -> ThePukMessage(status.message, textColor, modifier)
        ThePukHost.Status.Running -> BoxWithConstraints(modifier, contentAlignment = Alignment.Center) {
            ThePukScreen(Modifier.size(min(maxWidth, maxHeight)))
        }
    }
}

@Composable
private fun ThePukMessage(text: String, color: Color, modifier: Modifier) {
    Box(modifier, contentAlignment = Alignment.Center) {
        BasicText(text, Modifier.padding(16.dp), style = TextStyle(color = color, fontSize = 18.sp, textAlign = TextAlign.Center))
    }
}

@Composable
private fun ThePukScreen(modifier: Modifier) {
    val bitmaps = remember { Array(2) { Bitmap.createBitmap(ThePuk.SIZE, ThePuk.SIZE, Bitmap.Config.RGB_565) } }
    val images = remember { bitmaps.map { it.asImageBitmap() } }
    var shown by remember { mutableIntStateOf(-1) }  // the Bitmap on show; -1 until the first picture
    var serial by remember { mutableIntStateOf(0) }  // changes with each new picture (redraws even on the same index)
    val lifecycle = LocalLifecycleOwner.current.lifecycle

    LaunchedEffect(Unit) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            withContext(Dispatchers.Default) {
                var force = true  // the first time, copy even if nothing changed (the Bitmap is empty)
                while (isActive) {
                    val back = if (shown == 0) 1 else 0
                    if (ThePuk.render(bitmaps[back], force)) {
                        force = false
                        shown = back
                        serial++
                    }
                    delay(FRAME_MS)
                }
            }
        }
    }

    val keys = rememberCoroutineScope()
    val focus = remember { FocusRequester() }
    // The remote's keys come here while the settings are closed: at the start, and again each time they close (they
    // take the focus while open, see ThePukSettings).
    val settingsOpen by ThePukHost.settingsOpen.collectAsState()
    LaunchedEffect(settingsOpen) { if (!settingsOpen) runCatching { focus.requestFocus() } }
    Canvas(
        modifier
            .clip(CircleShape)
            .background(Color.Black)
            .semantics { contentDescription = "the puk" }
            .pointerInput(Unit) { forwardTouches() }
            .focusRequester(focus)
            .onKeyEvent { remoteKey(it, keys) }
            .focusable()
    ) {
        serial  // read here so each new picture redraws only the drawing
        val i = shown
        if (i >= 0) drawImage(
            images[i],
            dstOffset = IntOffset.Zero,
            dstSize = IntSize(size.width.toInt(), size.height.toInt()),
            filterQuality = FilterQuality.Medium
        )
    }
}

private var downIsButton = false  // the down key held went to the top button

// The centre button held in a conversation hangs up, as the puk's top button does (core/main/app.cpp, BOOT_HANG_MS):
// a press shorter than HOLD_SHOWN_MS is a tap; from then the call's red half fills, and at HANG_UP_MS it hangs up.
// Let go before, nothing happens.
private const val HOLD_SHOWN_MS = 300L
private const val HANG_UP_MS = 2000L
private var hangUp: Job? = null      // the centre button held in a conversation
private var hangUpShown = false      // its red half has started to fill: letting go is no tap

/**
 * A TV remote or a keyboard, for devices without a touch screen: the centre button (or Enter) is a finger on the middle
 * of the screen, so a press taps and holding it opens the settings; left and right swipe between the bots. In a
 * conversation, holding the centre button 2 s hangs up instead, and down is the puk's top button: a press mutes, a 1 s
 * hold hangs up (ThePuk.button).
 */
private fun remoteKey(e: KeyEvent, scope: CoroutineScope): Boolean {
    val c = ThePuk.SIZE / 2
    return when (e.key) {
        Key.DirectionCenter, Key.Enter, Key.NumPadEnter -> {
            if (e.type == KeyEventType.KeyDown && e.nativeKeyEvent.repeatCount == 0) {
                if (ThePuk.inCall) {
                    hangUpShown = false
                    hangUp = scope.launch { holdToHangUp() }
                } else ThePuk.touch(ThePuk.TOUCH_DOWN, c, c)
            } else if (e.type == KeyEventType.KeyUp) {
                val held = hangUp
                hangUp = null
                when {
                    held == null -> ThePuk.touch(ThePuk.TOUCH_UP, c, c)
                    held.isCompleted -> {}  // hung up
                    else -> {
                        held.cancel()
                        if (hangUpShown) ThePuk.hangUpHold(-1f)  // let go before hanging up
                        else {
                            ThePuk.touch(ThePuk.TOUCH_DOWN, c, c)
                            ThePuk.touch(ThePuk.TOUCH_UP, c, c)
                        }
                    }
                }
            }
            true
        }
        Key.DirectionLeft, Key.DirectionRight -> {
            if (e.type == KeyEventType.KeyDown && e.nativeKeyEvent.repeatCount == 0) {
                val dir = if (e.key == Key.DirectionLeft) 1 else -1  // left: as a finger that moves right
                scope.launch {
                    ThePuk.touch(ThePuk.TOUCH_DOWN, c, c)
                    for (i in 1..6) {
                        delay(25)
                        ThePuk.touch(ThePuk.TOUCH_MOVE, c + dir * i * 30, c)
                    }
                    delay(25)
                    ThePuk.touch(ThePuk.TOUCH_UP, c + dir * 180, c)
                }
            }
            true
        }
        Key.DirectionDown -> when {
            e.type == KeyEventType.KeyDown && e.nativeKeyEvent.repeatCount == 0 -> ThePuk.button(true).also { downIsButton = it }
            e.type == KeyEventType.KeyUp -> ThePuk.button(false).also { downIsButton = false }
            else -> downIsButton  // its repeats while held
        }
        else -> false
    }
}

/** The centre button held in a conversation: the call's red half fills from HOLD_SHOWN_MS, and at HANG_UP_MS it hangs up. */
private suspend fun holdToHangUp() {
    delay(HOLD_SHOWN_MS)
    hangUpShown = true
    val from = SystemClock.uptimeMillis()
    while (true) {
        val p = (SystemClock.uptimeMillis() - from).toFloat() / (HANG_UP_MS - HOLD_SHOWN_MS)
        ThePuk.hangUpHold(p.coerceAtMost(1f))
        if (p >= 1f) return
        delay(FRAME_MS)
    }
}

/** Touches inside the circle go to thepuk, in its screen's pixels; outside the circle they don't count. */
private suspend fun PointerInputScope.forwardTouches() {
    fun send(action: Int, p: Offset) = ThePuk.touch(
        action,
        (p.x / size.width * ThePuk.SIZE).toInt(),
        (p.y / size.height * ThePuk.SIZE).toInt()
    )
    awaitEachGesture {
        val down = awaitFirstDown(requireUnconsumed = false)
        val r = size.width / 2f
        if ((down.position - Offset(r, size.height / 2f)).getDistance() > r) return@awaitEachGesture
        down.consume()
        send(ThePuk.TOUCH_DOWN, down.position)
        var last = down.position
        try {
            while (true) {
                val change = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                last = change.position
                change.consume()
                if (!change.pressed) break
                send(ThePuk.TOUCH_MOVE, last)
            }
        } finally {
            send(ThePuk.TOUCH_UP, last)  // also when the gesture is cut short (the widget leaves the screen)
        }
    }
}

/**
 * A WebView a TV remote moves through: the remote's down and up go to the page's next and previous control, as Tab and
 * Shift+Tab, and its centre button clicks the one in focus. Android's WebView only scrolls on them, so the centre button
 * had nothing to click. A keyboard's arrows (not a D-pad) and left and right (a text field's cursor, the page's tabs)
 * stay as they are.
 */
private class RemoteWebView(context: Context) : WebView(context) {
    override fun dispatchKeyEvent(e: android.view.KeyEvent): Boolean {
        val meta = when (e.keyCode) {
            android.view.KeyEvent.KEYCODE_DPAD_DOWN -> 0
            android.view.KeyEvent.KEYCODE_DPAD_UP -> android.view.KeyEvent.META_SHIFT_ON
            else -> return super.dispatchKeyEvent(e)
        }
        if (!e.isFromSource(InputDevice.SOURCE_DPAD)) return super.dispatchKeyEvent(e)
        return super.dispatchKeyEvent(
            android.view.KeyEvent(e.downTime, e.eventTime, e.action, android.view.KeyEvent.KEYCODE_TAB, e.repeatCount, meta)
        )
    }
}

/**
 * thepuk's settings (its own page, served by the library) full screen, while [ThePukHost.settingsOpen]: place it
 * above everything else. The X or back closes it. It stays on its own page: links elsewhere (Grok Bot's sign-in) are
 * not opened here; you sign in by scanning the QR code the page shows.
 */
@SuppressLint("SetJavaScriptEnabled")
@Composable
fun ThePukSettings(background: Color = Color(0xFF0E0E10), buttonColor: Color = Color(0xFF26262B), iconColor: Color = Color.White) {
    val open by ThePukHost.settingsOpen.collectAsState()
    if (!open) return
    BackHandler { ThePukHost.closeSettings() }
    // The page takes the focus, so a TV remote moves through it and its centre button clicks there; otherwise the
    // circle underneath keeps the focus and takes those keys as taps.
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { focus.requestFocus() } }
    Box(Modifier.fillMaxSize().background(background)) {
        AndroidView(
            factory = { ctx ->
                RemoteWebView(ctx).apply {
                    settings.javaScriptEnabled = true
                    settings.domStorageEnabled = true
                    setBackgroundColor(background.toArgb())  // no white flash while it loads
                    webViewClient = object : WebViewClient() {
                        override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean =
                            request.url.host != "127.0.0.1"
                    }
                    loadUrl(ThePukHost.settingsUrl)
                }
            },
            onRelease = { it.destroy() },
            modifier = Modifier.fillMaxSize().focusRequester(focus)
        )
        Box(
            contentAlignment = Alignment.Center,
            modifier = Modifier
                .align(Alignment.TopEnd)
                .padding(16.dp)
                .size(56.dp)
                .background(buttonColor, CircleShape)
                .semantics { contentDescription = "Close the puk's settings" }
                .clickable { ThePukHost.closeSettings() }
        ) {
            Canvas(Modifier.size(22.dp)) {
                val w = 2.5.dp.toPx()
                drawLine(iconColor, Offset.Zero, Offset(size.width, size.height), w, StrokeCap.Round)
                drawLine(iconColor, Offset(size.width, 0f), Offset(0f, size.height), w, StrokeCap.Round)
            }
        }
    }
}
