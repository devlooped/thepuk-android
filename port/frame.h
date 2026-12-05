#pragma once
// What the Android board layer offers the JNI bridge (thepuk_android.cpp), and back. (frame_: the Android host; the
// first one was a wall photo frame, and the names stayed.)
#include <stdint.h>
#include <string>

// board_android.cpp
// Copies the screen (466x466 RGB565) into pixels (stride bytes per row) if it changed since the last call, or if
// force. Returns whether it copied.
bool frame_render(void* pixels, int stride, bool force);
enum FrameTouch { FRAME_TOUCH_DOWN = 0, FRAME_TOUCH_MOVE = 1, FRAME_TOUCH_UP = 2 };
void frame_touch(int action, int x, int y);  // screen coordinates, 0..465
// How many times thepuk has set the brightness: it does when a tap only wakes the screen or closes a notice.
int frame_brightness_calls();
// The puk's top (BOOT) button held down or let go (board::boot_button_down): a TV remote's key, in a conversation.
void frame_button(bool down);

// audio_aaudio.cpp
void frame_audio_close();
// The microphone and speaker to use, as Android's AudioDeviceInfo ids; 0 = Android's own choice (the device's own
// microphone and speaker, or a USB or headset one while it is plugged in). The streams reopen on them.
void frame_audio_devices(int input, int output);

// wakeword.cpp: every mic chunk (24 kHz mono), from the mic thread; it only queues them.
void wakeword_feed(const int16_t* pcm, int n);

// net_android.cpp
void frame_set_network(bool connected, const std::string& ip, const std::string& ssid, int rssi);
void frame_set_portal_port(int port);

// thepuk_android.cpp: calls into Kotlin (any thread).
void frame_host_open_settings();
void frame_host_restart();  // the settings page's Restart: the host restarts the app (the puk reboots)
