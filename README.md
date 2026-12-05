<p align="center">
  <img src="doc/media/logo.svg" alt="thepuk for Android" width="256">
</p>

<p align="center">
  <a href="osmfeula.txt"><img src="https://img.shields.io/badge/EULA-OSMF-blue?labelColor=black&color=C9FF30" alt="EULA"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License"></a>
</p>

**thepuk for Android: the open-source voice puk we affectionately call the puk, on any Android screen.** The same code as the [ESP32-S3 firmware](https://github.com/devlooped/thepuk), running as a round widget on a tablet, a TV or a photo frame: swipe to pick a bot, tap to talk, and it answers out loud in its own voice while the words stream on screen.

Part of **[open puk](https://puk.bot/open/)**, the puk's open-source side: the [firmware](https://github.com/devlooped/thepuk) and thepuk for Android. More about the puk at [puk.bot](https://puk.bot).

<p align="center">
  <img src="doc/media/jarvis.png" width="220" alt="Jarvis mode: one chief bot behind a HUD ring">
  <img src="doc/media/bot.png" width="220" alt="A bot with its own avatar shape and colour">
</p>

> [!IMPORTANT]
> **Unofficial.** *The puk* is a hobby project, not affiliated with or endorsed by xAI or the makers of the Grok Bot app. It talks to Grok Bot through the desktop app's **private** protocol, which can change without notice and may not be allowed by the service's terms. Use it at your own risk, with your own account.

## What it does

- **Your bots, synced.** Sign in to your Grok Bot account (QR code on *the puk*) and your bots appear with their names, avatars, custom photos, and voices.
- **Real voice calls.** Tap and talk: speech-to-speech on xAI's realtime API, in the bot's voice and with its instructions. Tap to stop it.
- **Real work.** Ask for something that needs tools (web, mail, another bot) and it is handed to the bot's own chat, with its memory and tools. *The puk* speaks the result when it lands.
- **Wake words.** Say **"Hey Jarvis"** to start talking without touching the screen, or [train a word of your own](#your-own-wake-word).
- **Jarvis mode.** Optional HUD ring instead of avatars, where every tap talks to one chief bot ([details](https://github.com/devlooped/thepuk/blob/main/doc/usage.md#jarvis-mode)).
- **Touch or a TV remote.** On a TV, the remote's centre button taps, left and right change bot, and in a call down mutes and holding the centre button hangs up.
- **A widget for your own app.** `ThePukWidget` is a Jetpack Compose widget you can put in a dashboard, a launcher or a kiosk app.
- **No server of your own.** *The puk* talks straight to Grok Bot and xAI.
- **The same code as the puk.** The core is used unchanged, so a fix to the Grok Bot protocol reaches Android with the next build.

## What it needs

One Android device, nothing to solder:

| | Notes |
|---|---|
| **Android 10 or later** (API 29) | A tablet, an Android TV or a photo frame. ARM, 32 or 64-bit; x86_64 for the emulator. |
| **A microphone and a speaker** | Ones that apps can use. Many Android TV boxes have **no microphone apps can use**: the remote's voice button goes to Google's assistant only. A USB microphone, where the box supports one, works. |
| **A Grok Bot account** | With at least one bot. You sign in once by scanning the QR code *the puk* shows. |

## Quick start

1. **Clone and build** (Android SDK with an NDK and its CMake package, which Android Studio installs; JDK 17 or later; Git; PowerShell 7):

   ```powershell
   git clone https://github.com/devlooped/thepuk-android
   cd thepuk-android
   git submodule update --init core       # not --recursive: the core's ESP-IDF isn't needed
   ./gradlew :app:assembleDebug
   ```

   Gradle runs `port/build.ps1` first, which builds `libthepuk.so` for `armeabi-v7a` and `arm64-v8a`. The first time it also fetches and builds BoringSSL and curl, which takes a few minutes.

2. **Install the sample app** on a device with USB debugging on:

   ```powershell
   adb install app/build/outputs/apk/debug/app-debug.apk
   ```

3. **Set it up:** open **thepuk for Android** (it is in the launcher of tablets and frames, and in Android TV's), allow the microphone, then sign in to Grok Bot by tapping the screen.

Build options, as `-P<name>=<value>`:

| Property | What it does |
|---|---|
| `thepuk.abis` | ABIs to build, comma-separated (add `x86_64` for the emulator) |
| `thepuk.core` | Build from another checkout of the core, or of a project that embeds it with its own `cmake/thepuk_core.cmake` |
| `thepuk.noun` | What the settings page calls the device ("device" by default) |
| `thepuk.wakeword` | Wake words: their manifests, separated by `;` ("Hey Jarvis" by default; `off` for none; [your own](#your-own-wake-word)) |
| `thepuk.native=skip` | Don't build `libthepuk.so`; pack what `port/build/out` already has |

The native library on its own: `pwsh port/build.ps1`. The library as an AAR: `./gradlew :library:assembleRelease`.

## Your own wake word

*The puk* listens for **"Hey Jarvis"** out of the box: [ESPHome's model](https://github.com/esphome/micro-wake-word-models)
(Apache 2.0, weights included; [notice](port/wakeword/NOTICE-hey_jarvis)). To have it answer to a word of your own:

1. **Train it** with the recipe in [port/wakeword/train](port/wakeword/train/README.md): synthetic voices only, nobody
   records anything. It ends with two files, `my_word.tflite` and `my_word.json` (the manifest: name, cutoff, window).
   Any other microWakeWord model works too, such as ESPHome's "Okay Nabu" or "Alexa".
2. **Build with it**, alone or next to "Hey Jarvis" (each word in the list starts a conversation):

   ```powershell
   ./gradlew :app:assembleDebug "-Pthepuk.wakeword=words/my_word.json;port/wakeword/hey_jarvis.json"
   ```

   Paths are relative to the root project. With `pwsh port/build.ps1`, it is `-WakeWord "a.json;b.json"`.
3. **Tune it on the device**, without rebuilding: `adb shell setprop debug.thepuk.wakeword "my=0.8"` sets its cutoff
   (by the first word of its name), and `adb logcat -s thepuk | grep wakeword` shows each time it was heard, with its
   score, and the near misses. Put the cutoff that works in the manifest.

The data the recipe downloads comes with its own licenses, some of them non-commercial: see
[Data and licenses](port/wakeword/train/README.md#data-and-licenses) before shipping a model.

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

- **Permissions:** the library declares `INTERNET`, `ACCESS_NETWORK_STATE`, `ACCESS_WIFI_STATE` and `RECORD_AUDIO`. Ask for `RECORD_AUDIO` at run time (the sample app shows how); until it is granted, *the puk* hears silence.
- **The settings page** is served by the library on `http://127.0.0.1:8080` and shown in a WebView. Android blocks plain HTTP unless the app allows it: use the library's `@xml/thepuk_network_security` as the app's `android:networkSecurityConfig`, or allow cleartext for `127.0.0.1` in your own.
- **One puk per process.** It keeps running while the process lives (an answer that comes late is still heard), and keeps its settings, bots and Grok Bot sign-in in `filesDir/thepuk`. Leave that folder out of backups.
- **Options:** `ThePukHost.port` (the settings page's port), `ThePukHost.onRestart` (what the page's Restart does; by default the app restarts), `ThePuk.audioDevices(input, output)` (a particular microphone or speaker; by default Android's choice, which follows a USB or headset one while it is plugged in).
- R8 keeps what the native library looks up by name (the library's consumer rules).

## Documentation

| | |
|---|---|
| [The port](port/README.md) | How the core runs on Android: screen, audio, network, wake words, what differs from *the puk* |
| [Train your own wake word](port/wakeword/train/README.md) | The recipe for "Che puk", "Hey puk" or a word of your own (synthetic voices only) |
| [Using *the puk*](https://github.com/devlooped/thepuk/blob/main/doc/usage.md) | Gestures, normal & Jarvis modes, settings (the core's guide) |
| [Architecture](https://github.com/devlooped/thepuk/blob/main/doc/architecture.md) | Core modules, provider interface, audio & UI pipeline (the core's) |
| [Security](SECURITY.md) | Where secrets live on Android, threat model, reporting vulnerabilities |

## Gestures

| Touch | TV remote | Action |
|---|---|---|
| Swipe left/right | Left / Right | Change bot |
| Tap | Centre button | Idle: start listening. Listening: send now. Thinking/speaking: stop the bot and listen. |
| Press and hold | Hold the centre button | Settings |
| Mute / Hang up (the bar at the bottom, in a call) | Down / Hold the centre button 2 s (or down 1 s) | Mute the mic for the call / end the call (the red half fills as you hold; let go early and nothing happens) |
| Say "Hey puk" or "Che puk" | | Start listening, when idle |

## Repository layout

```
core/            git submodule: devlooped/thepuk, the open firmware core (app, screen, Grok Bot, voice calls)
port/            the native port: Android's board, audio (AAudio), network and JNI layers, wake words, and the host
                 layer (port/host) the core's code runs on outside the ESP32; builds libthepuk.so
library/         the Android library (AAR): ThePuk (the JNI bridge), ThePukHost, and the Compose widget
app/             the sample app
third_party/tflm TensorFlow Lite Micro, for the wake words
doc/             media
```

The pin follows the core by itself: once a day the `core` workflow takes the core's latest commit, builds with it, and commits the new pin to `main` only if everything builds. By hand: `git -C core pull origin main`, build, then commit the new pin.

<!-- include https://github.com/devlooped/.github/raw/main/osmf.md -->
## Open Source Maintenance Fee

To ensure the long-term sustainability of this project, users of this package who generate
revenue must pay an [Open Source Maintenance Fee](https://opensourcemaintenancefee.org).
While the source code is freely available under the terms of the [License](LICENSE),
this package and other aspects of the project require [adherence to the Maintenance Fee](osmfeula.txt).

To pay the Maintenance Fee, [become a Sponsor](https://github.com/sponsors/devlooped) at the proper
OSMF tier. A single fee covers all of [Devlooped packages](https://www.nuget.org/profiles/Devlooped).
<!-- https://github.com/devlooped/.github/raw/main/osmf.md -->

## License

[MIT](LICENSE) · [OSMF EULA](osmfeula.txt), as the core. Third-party components keep their own licenses: TensorFlow Lite Micro and the audio microfrontend in `third_party/tflm` are Apache 2.0 (kissfft BSD, flatbuffers Apache 2.0), LVGL, cJSON and curl are MIT-style, BoringSSL is under its own (OpenSSL/ISC-style) license, and Mbed TLS is Apache 2.0. The host layer in `port/host` comes from devlooped/puk.bot (MIT). "Grok" and "xAI" are trademarks of their owners; this project only uses the names to say what it works with.

<!-- include https://github.com/devlooped/sponsors/raw/main/footer.md -->
---

# Sponsors

[![Clarius Org](https://avatars.githubusercontent.com/u/71888636?v=4&s=39 "Clarius Org")](https://github.com/clarius)
[![MFB Technologies, Inc.](https://avatars.githubusercontent.com/u/87181630?v=4&s=39 "MFB Technologies, Inc.")](https://github.com/MFB-Technologies-Inc)
[![SandRock](https://avatars.githubusercontent.com/u/321868?u=99e50a714276c43ae820632f1da88cb71632ec97&v=4&s=39 "SandRock")](https://github.com/sandrock)
[![DRIVE.NET, Inc.](https://avatars.githubusercontent.com/u/15047123?v=4&s=39 "DRIVE.NET, Inc.")](https://github.com/drivenet)
[![Keith Pickford](https://avatars.githubusercontent.com/u/16598898?u=64416b80caf7092a885f60bb31612270bffc9598&v=4&s=39 "Keith Pickford")](https://github.com/Keflon)
[![Thomas Bolon](https://avatars.githubusercontent.com/u/127185?u=7f50babfc888675e37feb80851a4e9708f573386&v=4&s=39 "Thomas Bolon")](https://github.com/tbolon)
[![Jacob Foshee](https://avatars.githubusercontent.com/u/480334?v=4&s=39 "Jacob Foshee")](https://github.com/jfoshee)
[![](https://avatars.githubusercontent.com/u/33566379?u=bf62e2b46435a267fa246a64537870fd2449410f&v=4&s=39 "")](https://github.com/Mrxx99)
[![Eric Johnson](https://avatars.githubusercontent.com/u/26369281?u=41b560c2bc493149b32d384b960e0948c78767ab&v=4&s=39 "Eric Johnson")](https://github.com/eajhnsn1)
[![Jonathan ](https://avatars.githubusercontent.com/u/5510103?u=98dcfbef3f32de629d30f1f418a095bf09e14891&v=4&s=39 "Jonathan ")](https://github.com/Jonathan-Hickey)
[![Ken Bonny](https://avatars.githubusercontent.com/u/6417376?u=569af445b6f387917029ffb5129e9cf9f6f68421&v=4&s=39 "Ken Bonny")](https://github.com/KenBonny)
[![Simon Cropp](https://avatars.githubusercontent.com/u/122666?v=4&s=39 "Simon Cropp")](https://github.com/SimonCropp)
[![agileworks-eu](https://avatars.githubusercontent.com/u/5989304?v=4&s=39 "agileworks-eu")](https://github.com/agileworks-eu)
[![Zheyu Shen](https://avatars.githubusercontent.com/u/4067473?v=4&s=39 "Zheyu Shen")](https://github.com/arsdragonfly)
[![Vezel](https://avatars.githubusercontent.com/u/87844133?v=4&s=39 "Vezel")](https://github.com/vezel-dev)
[![ChilliCream](https://avatars.githubusercontent.com/u/16239022?v=4&s=39 "ChilliCream")](https://github.com/ChilliCream)
[![4OTC](https://avatars.githubusercontent.com/u/68428092?v=4&s=39 "4OTC")](https://github.com/4OTC)
[![domischell](https://avatars.githubusercontent.com/u/66068846?u=0a5c5e2e7d90f15ea657bc660f175605935c5bea&v=4&s=39 "domischell")](https://github.com/DominicSchell)
[![Adrian Alonso](https://avatars.githubusercontent.com/u/2027083?u=129cf516d99f5cb2fd0f4a0787a069f3446b7522&v=4&s=39 "Adrian Alonso")](https://github.com/adalon)
[![torutek](https://avatars.githubusercontent.com/u/33917059?v=4&s=39 "torutek")](https://github.com/torutek)
[![Ryan McCaffery](https://avatars.githubusercontent.com/u/16667079?u=c0daa64bb5c1b572130e05ae2b6f609ecc912d4d&v=4&s=39 "Ryan McCaffery")](https://github.com/mccaffers)
[![Seika Logiciel](https://avatars.githubusercontent.com/u/2564602?v=4&s=39 "Seika Logiciel")](https://github.com/SeikaLogiciel)
[![Andrew Grant](https://avatars.githubusercontent.com/devlooped-user?s=39 "Andrew Grant")](https://github.com/wizardness)
[![eska-gmbh](https://avatars.githubusercontent.com/devlooped-team?s=39 "eska-gmbh")](https://github.com/eska-gmbh)
[![Geodata AS](https://avatars.githubusercontent.com/u/5946299?v=4&s=39 "Geodata AS")](https://github.com/geodata-no)
[![Röbbek Capital](https://avatars.githubusercontent.com/u/116765313?v=4&s=39 "Röbbek Capital")](https://github.com/Roebbek-Capital)
[![Schüco](https://avatars.githubusercontent.com/u/125355474?v=4&s=39 "Schüco")](https://github.com/schueco)
[![Vertica Open Source Fund](https://avatars.githubusercontent.com/u/359072813?v=4&s=39 "Vertica Open Source Fund")](https://github.com/Vertica-Open-Source-Fund)
[![codefortynine](https://avatars.githubusercontent.com/devlooped-team?s=39 "codefortynine")](https://github.com/codefortynine)

[![Sponsor this project](https://avatars.githubusercontent.com/devlooped-sponsor?s=118 "Sponsor this project")](https://github.com/sponsors/devlooped)

[Learn more about GitHub Sponsors](https://github.com/sponsors)
<!-- https://github.com/devlooped/sponsors/raw/main/footer.md -->
