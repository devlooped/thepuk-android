# The native port: libthepuk.so

This folder builds thepuk's shared code (the firmware's app, screen, Grok Bot client and voice calls, from the core in
`../core`) with Android's own layers into `libthepuk.so`, which the library module (`../library`) packs into its AAR
and loads through JNI.

## Where the thepuk code comes from

- **`../core`:** a git submodule pinned to a commit of [devlooped/thepuk](https://github.com/devlooped/thepuk), the
  open firmware core (Grok Bot only). A fresh clone needs `git submodule update --init core` (not `--recursive`: that
  would also fetch the core's ESP-IDF, with ~27 submodules of its own, which Android doesn't need). To take a newer
  core: `git -C core pull origin main`, build, test, and commit the new pin (`git add core`).
- **`build.ps1 -Core <path>`** (Gradle: `-Pthepuk.core=<path>`): another checkout to build from instead, such as a
  working copy of the core, or a project that embeds the core and has its own `cmake/thepuk_core.cmake` (its recipe
  and its extension hooks are used then, with whatever assistants it adds).

The core builds for the ESP32 with ESP-IDF. For a host, `cmake/thepuk_core.cmake` here lists the core's sources (from
its own `main/thepuk_sources.cmake` and `providers/providers.cmake`, so a file added to the core needs nothing here)
and builds them on the host layer in `host/`:

| `host/` | What it stands in for |
|---|---|
| `shim/` | ESP-IDF and FreeRTOS: logging, timers, NVS in a file, the HTTP server, tasks and queues on threads |
| `linux/sim_httpc_curl.cpp`, `linux/sim_ws_openssl.cpp` | `esp_http_client` and the WebSocket client: curl and OpenSSL (BoringSSL here) |
| `sim_echo.cpp`, `sim_photos_store.cpp`, `sim_portal_peer.cpp`, `sim_secret_key.cpp` | esp-sr's echo canceller (none), SPIFFS (a folder), the socket's peer, the eFuse key (a fixed one) |
| `lv_conf.h` | LVGL's configuration for a host |

`host/` is the desktop simulator's layer from devlooped/puk.bot (MIT), with nothing of its other assistants.
`ext_android.cpp` is the core's extension hooks (`core/main/ext.h`) for an app: thepuk is hosted (`THEPUK_HOSTED`: no
Wi-Fi, volume, brightness or firmware of its own; press and hold opens the settings page) and the settings page calls
the device `THEPUK_DEVICE_NOUN` (`build.ps1 -DeviceNoun`, "device" by default). `thepuk_android.cpp` sends thepuk's
log to logcat through the host layer's `g_sim_log_sink`.

## What differs from the puk

| | Puk | Android |
|---|---|---|
| Screen | 1.43″ AMOLED | The same 466×466 screen, drawn into a Bitmap and shown as a circle widget |
| Tap, swipe | Talk, change bot | The same; on a TV remote, the centre button and left/right |
| Top button | In a call: a press mutes, a hold hangs up | On a TV remote, down, in a call only; holding the centre button 2 s also hangs up |
| Press and hold | Info card (volume, battery), swipe for the setup QR | The settings page, full screen |
| Wi-Fi | Its own, with a setup hotspot | Android's (the library reports it); no setup mode |
| Volume, brightness | Settings | The device's own controls (thepuk's volume setting is ignored) |
| Settings page | `http://<puk-ip>/` | `http://127.0.0.1:8080/` in a full-screen WebView; its X or back closes it |
| Updates | Over the air | A new APK with a new `libthepuk.so` |
| Audio | ES7210 / ES8311 | AAudio: the device's microphone and speaker (or a USB or headset one), 24 kHz mono |
| TLS / HTTP | mbedTLS, `esp_http_client` | BoringSSL and curl |

The protocol code (`grokbot.cpp`, `voicecall.cpp`, `botlink.cpp`) is the same file on both, so a compatibility fix
reaches Android with its next build.

## Building

The library's Gradle build runs it by itself (`buildThepuk`, before every build). By hand:

```powershell
pwsh port\build.ps1                       # port\build\out\armeabi-v7a and arm64-v8a\libthepuk.so
pwsh port\build.ps1 -Abi x86_64           # for an emulator
pwsh port\build.ps1 -Core D:\src\thepuk   # from a working copy of the core
```

Needs the Android SDK with an NDK and its CMake package (Android Studio installs them), git and PowerShell 7. The
first run fetches and builds BoringSSL and curl (pinned in `build.ps1`), and CMake downloads LVGL, cJSON and Mbed TLS
(put a copy in `build\fetch\<name>` to build offline); later runs only rebuild thepuk. The library links the C++
runtime statically and needs nothing beyond Android's own libraries, so it is the only file the app ships.

Logs go to logcat: `adb logcat -s thepuk`.

## The bridge

| File | Side |
|---|---|
| `thepuk_android.cpp` | C++: JNI methods, boot sequence, callbacks into Kotlin |
| `../library/src/main/kotlin/bot/puk/android/ThePuk.kt` | Kotlin: the bridge's other half |
| `../library/consumer-rules.pro` | R8 keep rules for the names the library looks up (applied to apps automatically) |

Both halves carry `BRIDGE_VERSION`. `ThePuk.start()` checks them and refuses to run a mismatched library (with
`ThePuk.error` saying why) instead of crashing. Change both files and bump both numbers together.

| Kotlin | What it does |
|---|---|
| `ThePuk.start(dataDir, port = 8080)` | Loads and starts the library once per process. `dataDir` keeps settings, bots and the Grok Bot sign-in. |
| `ThePuk.render(bitmap, force)` | Copies the screen into a 466×466 `RGB_565` Bitmap if it changed. Returns whether it did. |
| `ThePuk.touch(action, x, y)` | `TOUCH_DOWN` / `TOUCH_MOVE` / `TOUCH_UP`, in screen pixels |
| `ThePuk.network(connected, ip, ssid, rssi)` | Android's network state, on every change |
| `ThePuk.audioDevices(input, output)` | The microphone and speaker (`AudioDeviceInfo` ids); 0 = Android's choice |
| `ThePuk.onOpenSettings` | Callback: show the settings page full screen |
| `ThePuk.onRestart` | Callback: the settings page's Restart |

The settings page knows it is hosted from `/api/state` (`net.hosted`, and `net.device`): it hides the Network tab,
volume, brightness, sleep and the locks, calls the device by `net.device`, and shows sign-in links as QR codes to scan
with a phone.

## Wake word

Saying a wake word starts a conversation, as a tap would: «Hey Jarvis» by default (`wakeword/hey_jarvis.*`,
[ESPHome's model](https://github.com/esphome/micro-wake-word-models), Apache 2.0 with its weights:
`wakeword/NOTICE-hey_jarvis`), or words of your own, trained with the recipe in
[`wakeword/train`](wakeword/train/README.md) (`-WakeWord`, below). It is all on the Android side, in this folder;
thepuk's own code doesn't change:

- `wakeword.cpp` gets every chunk of the mic stream that thepuk already reads (`audio_aaudio.cpp` hands them over),
  so nothing opens the mic twice. On its own thread (`wakeword`) it resamples to 16 kHz and makes the features
  microWakeWord models are trained on (TensorFlow's audio microfrontend: 30 ms windows, 40 channels), once, and feeds
  them to every word's model, each with its own TensorFlow Lite Micro interpreter, cutoff and sliding window. One word
  took about 5% of one core of a 32-bit ARM photo frame, mostly the resampling and features; each more word adds only
  its model (two: an estimated 6 to 7%).
- When the average of a word's last few scores passes its cutoff and the puk is idle (`app::phase_name()` is "idle",
  and `audio::capturing()` and `audio::playing()` are false: a tap during a conversation would end it), it taps the
  middle of the screen through `frame_touch`. If thepuk sets the brightness right after (`frame_brightness_calls()`),
  that tap only woke its dimmed screen or closed a notice, so it taps once more. Every word's window then starts over,
  so the other word can't fire on the same utterance.
- The models are built into the library (`wakeword_model.S`). Each has a manifest next to its `.tflite` (name,
  cutoff, sliding window, feature step, arena: what the recipe's `export.py` writes); CMake reads them into
  `wakeword_models.inc` in the build folder, so nothing about a model is in the C++. The words must share the feature
  step. `build.ps1 -WakeWord "a.json;b.json"` (one manifest works too; Gradle: `thepuk.wakeword`). A manifest that
  isn't there stops the build. `-WakeWord off`: `wakeword_off.cpp`, no wake word.
- `adb shell setprop debug.thepuk.wakeword off` turns them all off; a number between 0 and 1 replaces every cutoff
  (e.g. `0.9`); `hey=0.95,my=off` sets one word (by the first word of its name, lowercase) and leaves the others at
  their manifest's. Read every 3 s, no restart. The log says which word was heard and its score (`heard "Hey Jarvis"
  (0.98): tapped`), and near misses (scores above 0.5) to tune it: `adb logcat -s thepuk | grep wakeword`.
- The recipe trains with microWakeWord on synthetic Piper speech only: the puk's «Che puk» and «Hey puk» (not in
  this repository), or a word of your own.
  Mind the licenses of the data it downloads ([Data and licenses](wakeword/train/README.md#data-and-licenses)).
- TensorFlow Lite Micro is in `../third_party/tflm`: the tree its `create_tflm_tree.py` exports (tflite-micro 8efacb0,
  2026-11-24, with flatbuffers and kissfft; `signal/` only for its headers), plus `microfrontend/lib` from
  tensorflow cbdced2 (2026-11-26), which tflite-micro no longer carries. All Apache 2.0 (kissfft BSD).

## Still to do

- **A selftest:** the end-to-end selftest against the Android build, before a release.
- **Settings from another device:** the page listens on 127.0.0.1 only for now.
