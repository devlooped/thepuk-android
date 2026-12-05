package bot.puk.android.sample

import android.Manifest
import android.content.pm.PackageManager
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import bot.puk.android.ThePukSettings
import bot.puk.android.ThePukWidget

/**
 * The puk full screen: tap it to talk, swipe for another bot, press and hold for its settings (on a TV remote: the
 * centre button, left and right, and holding the centre button; in a call, down mutes and holding the centre button hangs up). The microphone is asked for once; without it the puk
 * still shows and its settings work, but it hears nothing.
 */
class MainActivity : ComponentActivity() {
    private var micDenied by mutableStateOf(false)

    private val askMic = registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        micDenied = !granted
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            askMic.launch(Manifest.permission.RECORD_AUDIO)
        }
        setContent {
            Box(Modifier.fillMaxSize().background(Color.Black)) {
                ThePukWidget(Modifier.fillMaxSize().safeDrawingPadding().padding(16.dp))
                if (micDenied) {
                    BasicText(
                        "No microphone permission: the puk can't hear you. Allow it in Android's settings for this app.",
                        Modifier.align(Alignment.BottomCenter).safeDrawingPadding().padding(16.dp),
                        style = TextStyle(color = Color(0xFFB0B0B8), fontSize = 14.sp, textAlign = TextAlign.Center)
                    )
                }
                ThePukSettings()
            }
        }
    }
}
