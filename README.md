# thepuk for Android

**The puk and Grok Bot on any Android screen: a tablet, a TV or a photo frame.**

*The puk* is a round voice assistant for your Grok Bot bots: swipe to pick a bot, tap to talk, and it answers out
loud in the bot's own voice. It started as a small ESP32 device ([devlooped/thepuk](https://github.com/devlooped/thepuk));
thepuk for Android runs the same code as a round widget on any Android screen that has no Grok Bot app of its own.

> [!IMPORTANT]
> **Unofficial.** Not affiliated with xAI. Grok is a trademark of xAI. *The puk* talks to Grok Bot through the
> desktop app's **private** protocol, which can change without notice and may not be allowed by the service's terms.
> Use it at your own risk, with your own account.

## What it needs

- **Android 10 or later** (API 29), ARM (32 or 64-bit); x86_64 for the emulator.
- **A microphone and a speaker** that apps can use. Many Android TV boxes have **no microphone apps can use**: the
  remote's voice button goes to Google's assistant only. A USB microphone, where the box supports one, works.
- A Grok Bot account with at least one bot. You sign in once by scanning the QR code the puk shows.

## Try it

The sample app (`app/`) shows the puk full screen. It is in the launcher on tablets and frames and in Android TV's
launcher. Tap to talk, swipe for another bot, press and hold for its settings; on a TV remote, press the centre
button to talk, left and right for another bot, and hold the centre button for the settings. It asks for the
microphone the first time.

You can also start talking by saying **"Hey puk"** (English) or **"Che puk"** (Spanish).

## Building

Needs the Android SDK with an NDK and its CMake package (Android Studio installs them), JDK 17 or later, git and
PowerShell 7 (`pwsh`).

```powershell
git clone https://github.com/devlooped/thepuk-android
cd thepuk-android
git submodule update --init core       # not --recursive: the core's ESP-IDF isn't needed
./gradlew :app:assembleDebug           # app/build/outputs/apk/debug/app-debug.apk
./gradlew :library:assembleRelease     # library/build/outputs/aar/library-release.aar
```

Gradle runs `port/build.ps1` first, which builds `libthepuk.so` for `armeabi-v7a` and `arm64-v8a` (the first time it
also fetches and builds BoringSSL and curl, a few minutes). Options, as `-P<name>=<value>`:

| Property | What it does |
|---|---|
| `thepuk.abis` | ABIs to build, comma-separated (add `x86_64` for the emulator) |
| `thepuk.core` | Build from another checkout of the core, or of a project that embeds it with its own `cmake/thepuk_core.cmake` |
| `thepuk.noun` | What the settings page calls the device ("device" by default) |
| `thepuk.native=skip` | Don't build `libthepuk.so`; pack what `port/build/out` already has |

The native library on its own: `pwsh port/build.ps1` ([port/README.md](port/README.md) explains the port).

## Embedding the widget

Add the library (the `library` module, or its AAR) to a Jetpack Compose app:

```kotlin
import bot.puk.android.ThePukSettings
import bot.puk.android.ThePukWidget

setContent {
    Box(Modifier.fillMaxSize()) {
        ThePukWidget(Modifier.size(320.dp))  // the puk, a circle as large as fits; starts thepuk when first shown
        ThePukSettings()                     // its settings page, full screen, when the puk asks for it
    }
}
```

- **Permissions:** the library declares `INTERNET`, `ACCESS_NETWORK_STATE`, `ACCESS_WIFI_STATE` and `RECORD_AUDIO`.
  Ask for `RECORD_AUDIO` at run time (the sample app shows how); until it is granted, the puk hears silence.
- **The settings page** is served by the library on `http://127.0.0.1:8080` and shown in a WebView. Android blocks
  plain HTTP unless the app allows it: use the library's `@xml/thepuk_network_security` as the app's
  `android:networkSecurityConfig`, or allow cleartext for `127.0.0.1` in your own.
- **One puk per process.** It keeps running while the process lives (an answer that comes late is still heard), and
  keeps its settings, bots and Grok Bot sign-in in `filesDir/thepuk`. Leave that folder out of backups.
- **Options:** `ThePukHost.port` (the settings page's port), `ThePukHost.onRestart` (what the page's Restart does;
  by default the app restarts), `ThePuk.audioDevices(input, output)` (a particular microphone or speaker; by default
  Android's choice, which follows a USB or headset one while it is plugged in).
- R8 keeps what the native library looks up by name (the library's consumer rules).

## How it relates to the core

```
core/            git submodule: devlooped/thepuk, the open firmware core (app, screen, Grok Bot, voice calls)
port/            the native port: Android's board, audio (AAudio), network and JNI layers, and the host layer
                 (port/host) the core's code runs on outside the ESP32; builds libthepuk.so
library/         the Android library (AAR): ThePuk (the JNI bridge), ThePukHost, and the Compose widget
app/             the sample app
third_party/tflm TensorFlow Lite Micro, for the wake words ("Hey puk", "Che puk")
```

The core's code is used unchanged: a fix to the Grok Bot protocol in the core reaches Android with the next build
that takes the new core (`git -C core pull origin main`, then commit the new pin).

## License

[MIT](LICENSE) · [OSMF EULA](osmfeula.txt), as the core. Third-party components keep their own licenses: TensorFlow
Lite Micro and the audio microfrontend in `third_party/tflm` are Apache 2.0 (kissfft BSD, flatbuffers Apache 2.0),
LVGL, cJSON and curl are MIT-style, BoringSSL is under its own (OpenSSL/ISC-style) license, and Mbed TLS is Apache 2.0.
The host layer in `port/host` comes from devlooped/puk.bot (MIT).
