// libthepuk.so's entry points: the JNI bridge to bot.puk.android.ThePuk (library/src/main/kotlin/.../ThePuk.kt, the
// Kotlin half of this bridge) and the boot sequence (core/main/main.cpp, minus the puk's hardware). BRIDGE_VERSION
// must match ThePuk.kt's: bump both together when a native method or callback changes.
#include <android/bitmap.h>
#include <android/log.h>
#include <dirent.h>
#include <jni.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include "app.h"
#include "audio.h"
#include "board.h"
#include "bots.h"
#include "esp_log.h"
#include "frame.h"
#include "grokbot.h"
#include "photos.h"
#include "settings.h"

static const char* TAG = "thepuk";

constexpr int BRIDGE_VERSION = 3;
constexpr const char* CLASS = "bot/puk/android/ThePuk";

void sim_nvs_set_path(const std::string& path);  // host/shim/sim_nvs.cpp
extern std::string g_sim_ca_file;                // host/linux/sim_httpc_curl.cpp, also read by sim_ws_openssl.cpp

namespace {

JavaVM* s_vm = nullptr;
jclass s_class = nullptr;  // global ref
jmethodID s_open_settings = nullptr, s_restart = nullptr;
std::once_flag s_boot;
std::atomic<int> s_boot_rc{-1};

// Runs fn with a JNIEnv on any thread: native threads are attached for the call and detached after it.
template <class F>
void with_env(F fn) {
    if (!s_vm) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (s_vm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_EDETACHED) {
        if (s_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    fn(env);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    if (attached) s_vm->DetachCurrentThread();
}

void call_static(jmethodID m) {
    if (!m) return;
    with_env([m](JNIEnv* env) { env->CallStaticVoidMethod(s_class, m); });
}

std::string str(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

// Android keeps its trusted CAs as one PEM file per certificate (named by OpenSSL's old subject hash, which current
// OpenSSL and BoringSSL don't look up), so they're gathered into one bundle for curl and the WebSocket client.
std::string build_ca_bundle(const std::string& dir) {
    const std::string out_path = dir + "/cacert.pem";
    std::ostringstream all;
    int n = 0;
    for (const char* src : {"/system/etc/security/cacerts", "/apex/com.android.conscrypt/cacerts"}) {
        DIR* d = opendir(src);
        if (!d) continue;
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::ifstream f(std::string(src) + "/" + e->d_name);
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            const size_t b = text.find("-----BEGIN CERTIFICATE-----");
            const size_t end = text.find("-----END CERTIFICATE-----", b == std::string::npos ? 0 : b);
            if (b == std::string::npos || end == std::string::npos) continue;
            all << text.substr(b, end + 25 - b) << "\n";
            n++;
        }
        closedir(d);
        if (n) break;  // the first store that has certificates (the APEX one is Android 14+)
    }
    if (!n) {
        ESP_LOGE(TAG, "no CA certificates found: HTTPS will fail");
        return {};
    }
    std::ofstream o(out_path, std::ios::trunc);
    o << all.str();
    ESP_LOGI(TAG, "%d CA certificates", n);
    return o ? out_path : std::string();
}

int boot(const std::string& dir, int port) {
    g_sim_ca_file = build_ca_bundle(dir);
    sim_nvs_set_path(dir + "/thepuk_nvs.bin");  // settings, bots and sign-ins
    frame_set_portal_port(port);
    settings::init();
    bots::load();
    ESP_LOGI(TAG, "%d bots, Grok Bot %s", (int)bots::all().size(), grokbot::linked() ? "linked" : "not linked");
    if (board::init() != ESP_OK) return 1;
    const Settings& st = settings::get();
    board::set_brightness(st.brightness);
    if (board::init_audio(st.mic_gain) != ESP_OK || audio::start(st.volume) != ESP_OK) ESP_LOGE(TAG, "audio init failed");
    photos::init(dir + "/photos");  // bots' saved pictures
    app::start(false);
    ESP_LOGI(TAG, "thepuk up (bridge %d)", BRIDGE_VERSION);
    return 0;
}

// --- native methods ------------------------------------------------------------------------------------------

jint n_bridge_version(JNIEnv*, jclass) { return BRIDGE_VERSION; }

// Starts thepuk once per process (later calls return the first result): 0 = running.
jint n_start(JNIEnv* env, jclass, jstring data_dir, jint port) {
    const std::string dir = str(env, data_dir);
    std::call_once(s_boot, [&] { s_boot_rc = boot(dir, port); });
    return s_boot_rc;
}

jboolean n_render(JNIEnv* env, jclass, jobject bitmap, jboolean force) {
    AndroidBitmapInfo info;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGB_565 || (int)info.width != board::LCD_W || (int)info.height != board::LCD_H) {
        ESP_LOGE(TAG, "render: needs a %dx%d RGB_565 bitmap", board::LCD_W, board::LCD_H);
        return JNI_FALSE;
    }
    void* px = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &px) != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;
    const bool copied = frame_render(px, (int)info.stride, force);
    AndroidBitmap_unlockPixels(env, bitmap);
    return copied ? JNI_TRUE : JNI_FALSE;
}

void n_touch(JNIEnv*, jclass, jint action, jint x, jint y) { frame_touch(action, x, y); }

void n_network(JNIEnv* env, jclass, jboolean connected, jstring ip, jstring ssid, jint rssi) {
    frame_set_network(connected, str(env, ip), str(env, ssid), rssi);
}

void n_audio_devices(JNIEnv*, jclass, jint input, jint output) { frame_audio_devices(input, output); }

bool in_call() { return strcmp(app::phase_name(), "idle") != 0; }

jboolean n_in_call(JNIEnv*, jclass) { return in_call() ? JNI_TRUE : JNI_FALSE; }

// The top button from a remote key: held down only in a conversation (there a press mutes and a hold hangs up; idle
// its press would be standby, which a remote has no use for). Returns whether the key went to the button.
std::atomic<bool> s_button_held{false};
jboolean n_button(JNIEnv*, jclass, jboolean down) {
    if (!down) {
        if (!s_button_held.exchange(false)) return JNI_FALSE;
        frame_button(false);
        return JNI_TRUE;
    }
    if (!in_call()) return JNI_FALSE;
    s_button_held = true;
    frame_button(true);
    return JNI_TRUE;
}

// A hang-up held on a remote (ThePuk.hangUpHold): the call's red half filled to p, as the top button's hold fills it;
// at 1 the call hangs up, below 0 it is let go.
void n_hang_up_hold(JNIEnv*, jclass, jfloat p) {
    {
        board::LvLock lk;
        ui::set_call_hold(p >= 1 ? -1 : p);
    }
    if (p >= 1 && in_call()) app::trigger_action(ui::Action::HangUp);
}

const JNINativeMethod METHODS[] = {
    {"nativeBridgeVersion", "()I", (void*)n_bridge_version},
    {"nativeStart", "(Ljava/lang/String;I)I", (void*)n_start},
    {"nativeRender", "(Landroid/graphics/Bitmap;Z)Z", (void*)n_render},
    {"nativeTouch", "(III)V", (void*)n_touch},
    {"nativeNetwork", "(ZLjava/lang/String;Ljava/lang/String;I)V", (void*)n_network},
    {"nativeAudioDevices", "(II)V", (void*)n_audio_devices},
    {"nativeButton", "(Z)Z", (void*)n_button},
    {"nativeInCall", "()Z", (void*)n_in_call},
    {"nativeHangUpHold", "(F)V", (void*)n_hang_up_hold},
};

}  // namespace

void frame_host_open_settings() { call_static(s_open_settings); }
void frame_host_restart() { call_static(s_restart); }

// thepuk's log to logcat (adb logcat -s thepuk), with the component in front like the puck's log.
static void log_to_logcat(char level, const char* tag, const char* msg) {
    const int prio = level == 'E' ? ANDROID_LOG_ERROR : level == 'W' ? ANDROID_LOG_WARN : level == 'I' ? ANDROID_LOG_INFO
                                                                                                       : ANDROID_LOG_DEBUG;
    __android_log_print(prio, "thepuk", "%s: %s", tag, msg);
}

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    g_sim_log_sink = log_to_logcat;  // first: before any log line
    s_vm = vm;
    JNIEnv* env = nullptr;
    if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = env->FindClass(CLASS);
    if (!c) return JNI_ERR;
    s_class = (jclass)env->NewGlobalRef(c);
    if (env->RegisterNatives(s_class, METHODS, sizeof(METHODS) / sizeof(METHODS[0])) != JNI_OK) return JNI_ERR;
    s_open_settings = env->GetStaticMethodID(s_class, "onOpenSettings", "()V");
    s_restart = env->GetStaticMethodID(s_class, "onRestart", "()V");
    if (!s_open_settings || !s_restart) return JNI_ERR;
    return JNI_VERSION_1_6;
}
