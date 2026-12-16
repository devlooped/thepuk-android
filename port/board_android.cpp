// board.h for Android: no panel, touch chip or battery, and the top button only as a TV remote's key (frame_button).
// LVGL draws the puk's 466x466 screen into one full-frame RGB565 buffer (the same format as an Android RGB_565
// Bitmap), which the widget copies out whenever it changed (frame_render); touches arrive from Kotlin (frame_touch)
// through a small queue, so a quick tap is never lost between two LVGL reads. Brightness belongs to the device, so it
// is only remembered here.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "frame.h"

void* sim_audio_open_speaker();
void* sim_audio_open_mic(int gain_db);
void sim_audio_set_mic_gain(int gain_db);
bool sim_audio_duplex();

static const char* TAG = "board";

// The simulator's options, read by the host layer (host/shim) in the simulator; nothing on Android sets them.
bool g_sim_start_real = false;
double g_sim_monitor_ppi = 0;

namespace {

lv_display_t* s_disp = nullptr;
lv_indev_t* s_indev = nullptr;
int s_brightness = 80;
std::atomic<int> s_brightness_calls{0};  // thepuk sets it when a tap wakes the screen (wakeword.cpp watches)
esp_codec_dev_handle_t s_spk = nullptr;
esp_codec_dev_handle_t s_mic = nullptr;
std::vector<uint16_t> s_fb;           // the screen, RGB565; written by LVGL under its lock
std::atomic<bool> s_dirty{true};
std::atomic<bool> s_button{false};    // the top button, held (frame_button)

struct Touch {
    int16_t x, y;
    bool down;
};
std::mutex s_touch_mu;
std::deque<Touch> s_touches;
Touch s_last{0, 0, false};

uint32_t tick_cb() { return (uint32_t)(esp_timer_get_time() / 1000); }

void flush_cb(lv_display_t* d, const lv_area_t*, uint8_t*) {
    if (lv_display_flush_is_last(d)) s_dirty = true;
    lv_display_flush_ready(d);
}

void read_cb(lv_indev_t*, lv_indev_data_t* data) {
    std::lock_guard<std::mutex> lk(s_touch_mu);
    if (!s_touches.empty()) {
        s_last = s_touches.front();
        s_touches.pop_front();
    }
    data->point.x = s_last.x;
    data->point.y = s_last.y;
    data->state = s_last.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = !s_touches.empty();
}

void lvgl_loop() {
    while (true) {
        lv_lock();
        uint32_t wait = lv_timer_handler();
        lv_unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp<uint32_t>(wait, 4, 30)));
    }
}

}  // namespace

bool frame_render(void* pixels, int stride, bool force) {
    if (!s_disp || (!force && !s_dirty.load())) return false;
    lv_lock();
    s_dirty = false;
    const int row = board::LCD_W * 2;
    for (int y = 0; y < board::LCD_H; y++)
        memcpy((uint8_t*)pixels + (size_t)y * stride, (const uint8_t*)s_fb.data() + (size_t)y * row, row);
    lv_unlock();
    return true;
}

void frame_touch(int action, int x, int y) {
    Touch t{(int16_t)std::clamp(x, 0, board::LCD_W - 1), (int16_t)std::clamp(y, 0, board::LCD_H - 1),
            action != FRAME_TOUCH_UP};
    std::lock_guard<std::mutex> lk(s_touch_mu);
    // Moves only matter as the latest position: keep the queue short during a drag.
    if (action == FRAME_TOUCH_MOVE && !s_touches.empty() && s_touches.back().down) s_touches.back() = t;
    else if (s_touches.size() < 64) s_touches.push_back(t);
}

int frame_brightness_calls() { return s_brightness_calls.load(); }

void frame_button(bool down) { s_button = down; }

namespace board {

esp_err_t init() {
    lv_init();
    lv_tick_set_cb(tick_cb);
    s_disp = lv_display_create(LCD_W, LCD_H);
    if (!s_disp) return ESP_FAIL;
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    s_fb.assign((size_t)LCD_W * LCD_H, 0);
    lv_display_set_buffers(s_disp, s_fb.data(), nullptr, (uint32_t)(s_fb.size() * 2), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_disp, flush_cb);
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, read_cb);
    lv_indev_set_display(s_indev, s_disp);
    std::thread(lvgl_loop).detach();
    ESP_LOGI(TAG, "display %dx%d (Android widget)", LCD_W, LCD_H);
    return ESP_OK;
}

esp_err_t init_audio(int mic_gain_db) {
    s_spk = sim_audio_open_speaker();
    s_mic = sim_audio_open_mic(mic_gain_db);
    return ESP_OK;
}

void set_brightness(int percent) {
    s_brightness = std::clamp(percent, 0, 100);
    s_brightness_calls.fetch_add(1);
}
int brightness() { return s_brightness; }

esp_codec_dev_handle_t speaker() { return s_spk; }
esp_codec_dev_handle_t mic() { return s_mic; }

void set_mic_gain(int db) { sim_audio_set_mic_gain(db); }

// No battery to show: Android shows its own (app.cpp hides it when the percentage is negative).
int battery_mv() { return 0; }
int battery_mv_now() { return 0; }
int battery_percent() { return -1; }
bool charging() { return false; }
bool on_cable() { return false; }      // no battery of thepuk's own: the device's power is Android's
bool boot_button_down() { return s_button.load(); }

// The rest of the puk's board, as the simulator has it (its sleep code runs only where ext::has_sleep(), which a
// host build such as this one says no to).
int mic_slots() { return 1; }
bool duplex() { return sim_audio_duplex(); }  // no: audio_aaudio.cpp says why
void set_ref_gain(int) {}
void doze(bool, bool) {}
bool touch_woke() { return false; }
bool boot_woke() { return false; }
void set_wake_cb(void (*)()) {}  // nothing dozes here, so nothing wakes it
void boost_cpu(bool) {}          // the CPU's speed is Android's
void render_boost(bool) {}
void set_scrolling(bool) {}                // the puk's tearing-effect pacing; the frame draws into a plain buffer
bool lend_draw_buffer(bool) { return true; }  // no radio here to lend LVGL's buffer to
void audio_power(bool) {}
[[noreturn]] void deep_sleep(bool) {  // never called here (no sleep on a host build); it must not return
    for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
}
const char* woke_by() { return ""; }

}  // namespace board
