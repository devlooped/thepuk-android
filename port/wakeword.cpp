// Wake word for thepuk on the frame: saying it taps the puk, which starts a conversation, as a finger would.
//
// thepuk (hosted) reads the USB mic all the time through audio_aaudio.cpp, which hands every chunk here too
// (wakeword_feed), so nothing opens the mic a second time. A worker thread resamples it to 16 kHz, turns it into the
// features microWakeWord models are trained on (TensorFlow's audio microfrontend: 30 ms windows, 40 channels, PCAN
// and noise reduction, a frame every WAKEWORD_STEP_MS) and runs the streaming model (TensorFlow Lite Micro) every
// few frames. When the average of the last WAKEWORD_WINDOW scores passes the cutoff and the puk is idle (not
// listening, not speaking), it taps the middle of the screen, and once more if that tap only woke the screen. The model is built into the library (wakeword_model.S); its manifest's numbers come from CMake.
//
// `adb shell setprop debug.thepuk.wakeword off` turns it off, a number between 0 and 1 replaces the cutoff
// (e.g. 0.9), unset is the manifest's. Read every few seconds, no restart needed. Scores above 0.5 that don't reach
// the cutoff are logged (at most once a second) to tune it: `adb logcat -s thepuk | grep wakeword`.
#include <android/log.h>
#include <pthread.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "app.h"
#include "audio.h"
#include "board.h"
#include "esp_log.h"
#include "frame.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend_util.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"

extern "C" const uint8_t wakeword_model[];
extern "C" const uint8_t wakeword_model_end[];

static const char* TAG = "wakeword";

// TensorFlow Lite Micro's log, to logcat (instead of its debug_log.cc).
extern "C" void DebugLog(const char* format, va_list args) { __android_log_vprint(ANDROID_LOG_WARN, "tflm", format, args); }
extern "C" int DebugVsnprintf(char* buffer, size_t buf_size, const char* format, va_list vlist) {
    return vsnprintf(buffer, buf_size, format, vlist);
}

namespace {

constexpr int IN_RATE = 24000;   // what audio_aaudio.cpp reads
constexpr int RATE = 16000;      // what the model hears
constexpr int CHANNELS = 40;
constexpr float FEATURE_SCALE = 0.0390625f;  // microWakeWord's float features are the frontend's uint16 / 25.6
constexpr int WARMUP = 30;                   // inferences ignored at start (the model's state is still empty)
constexpr auto COOLDOWN = std::chrono::milliseconds(2500);
constexpr int TAP_X = board::LCD_W / 2, TAP_Y = board::LCD_H / 2;

// 24 kHz -> 16 kHz: up by 2, low-pass at 7.4 kHz (windowed sinc at 48 kHz), down by 3.
class Resampler {
public:
    Resampler() {
        constexpr double fc = 7400.0 / 48000.0;
        double sum = 0;
        for (int j = 0; j < TAPS; j++) {
            const double m = j - (TAPS - 1) / 2.0;
            const double sinc = m == 0 ? 2 * fc : std::sin(2 * M_PI * fc * m) / (M_PI * m);
            const double w = 0.42 - 0.5 * std::cos(2 * M_PI * j / (TAPS - 1)) + 0.08 * std::cos(4 * M_PI * j / (TAPS - 1));
            h_[j] = (float)(sinc * w);
            sum += h_[j];
        }
        for (float& v : h_) v = (float)(v / sum * 2.0);  // DC gain 1 after the zero-stuffing halves it
    }
    void push(const int16_t* p, int n, std::vector<int16_t>& out) {
        x_.insert(x_.end(), p, p + n);
        const int64_t last = x0_ + (int64_t)x_.size() - 1;
        while (true) {
            const int64_t up = 3 * k_;  // this output's place at 48 kHz
            if (up / 2 > last) break;
            float acc = 0;
            for (int j = (int)(up & 1); j < TAPS; j += 2) {
                const int64_t i = (up - j) / 2;
                if (i < x0_) break;
                acc += h_[j] * x_[(size_t)(i - x0_)];
            }
            out.push_back((int16_t)std::clamp(acc, -32768.f, 32767.f));
            k_++;
        }
        const int64_t keep = (3 * k_ - TAPS) / 2 - 1;  // the oldest input the next output still needs
        if (keep > x0_) {
            x_.erase(x_.begin(), x_.begin() + (keep - x0_));
            x0_ = keep;
        }
    }

private:
    static constexpr int TAPS = 63;
    float h_[TAPS];
    std::vector<float> x_;
    int64_t x0_ = 0, k_ = 0;
};

std::mutex s_mu;
std::condition_variable s_cv;
std::deque<int16_t> s_queue;  // 24 kHz from the mic thread
std::atomic<bool> s_started{false};

// off (0) / the cutoff to use
float cutoff_setting() {
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.thepuk.wakeword", v);
    if (!v[0]) return WAKEWORD_CUTOFF;
    if (!strcmp(v, "off") || !strcmp(v, "0")) return 0;
    const float f = (float)atof(v);
    return f > 0 && f < 1 ? f : WAKEWORD_CUTOFF;
}

void tap() {
    frame_touch(FRAME_TOUCH_DOWN, TAP_X, TAP_Y);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    frame_touch(FRAME_TOUCH_UP, TAP_X, TAP_Y);
}

// The wake word was heard: talk, if the puk isn't busy. A tap can be swallowed: when thepuk has dimmed or blanked its
// screen, or shows a notice, the first tap only wakes it (or closes the notice), and it sets the brightness when it
// does. So if the brightness was set right after the tap, tap once more.
void heard(float score) {
    // Only from idle: during a conversation (even in the pauses, when nothing is captured or played) a tap ends it.
    // app::phase_name() is the core's own phase (app.h).
    const char* phase = app::phase_name();
    if (strcmp(phase, "idle") != 0 || audio::capturing() || audio::playing()) {
        ESP_LOGI(TAG, "heard (%.2f), but the puk is busy (%s)", score, phase);
        return;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        const int before = frame_brightness_calls();
        tap();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (frame_brightness_calls() == before) {
            ESP_LOGI(TAG, "heard (%.2f): tapped%s", score, attempt ? " again (the first tap woke the screen)" : "");
            return;
        }
    }
    ESP_LOGW(TAG, "heard (%.2f): two taps only woke the screen", score);
}

void worker() {
    pthread_setname_np(pthread_self(), "wakeword");
    const tflite::Model* model = tflite::GetModel(wakeword_model);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG, "model schema %u, expected %d: off", (unsigned)model->version(), TFLITE_SCHEMA_VERSION);
        return;
    }
    static tflite::MicroMutableOpResolver<24> ops;
    ops.AddCallOnce();
    ops.AddVarHandle();
    ops.AddReadVariable();
    ops.AddAssignVariable();
    ops.AddConcatenation();
    ops.AddConv2D();
    ops.AddDepthwiseConv2D();
    ops.AddFullyConnected();
    ops.AddLogistic();
    ops.AddQuantize();
    ops.AddDequantize();
    ops.AddReshape();
    ops.AddStridedSlice();
    ops.AddMul();
    ops.AddAdd();
    ops.AddMean();
    ops.AddAveragePool2D();
    ops.AddMaxPool2D();
    ops.AddPad();
    ops.AddPack();
    ops.AddSplitV();
    // Room to spare over the manifest's arena: a few KB more costs nothing here.
    const size_t arena_size = (size_t)WAKEWORD_ARENA * 2 + 16 * 1024;
    uint8_t* arena = (uint8_t*)aligned_alloc(16, (arena_size + 15) / 16 * 16);
    tflite::MicroAllocator* alloc = tflite::MicroAllocator::Create(arena, arena_size);
    tflite::MicroResourceVariables* vars = tflite::MicroResourceVariables::Create(alloc, 20);
    static tflite::MicroInterpreter* interp = new tflite::MicroInterpreter(model, ops, alloc, vars);
    if (interp->AllocateTensors() != kTfLiteOk) {
        ESP_LOGE(TAG, "can't allocate the model's tensors: off");
        return;
    }
    TfLiteTensor* in = interp->input(0);
    TfLiteTensor* out = interp->output(0);
    if (in->type != kTfLiteInt8 || in->dims->size != 3 || in->dims->data[2] != CHANNELS ||
        (out->type != kTfLiteUInt8 && out->type != kTfLiteInt8)) {
        ESP_LOGE(TAG, "unexpected model tensors (input type %d, %d dims): off", in->type, in->dims->size);
        return;
    }
    const int stride = in->dims->data[1];  // feature frames per inference
    const float in_scale = in->params.scale;
    const int in_zero = in->params.zero_point;

    FrontendConfig cfg;
    FrontendFillConfigWithDefaults(&cfg);
    cfg.window.size_ms = 30;
    cfg.window.step_size_ms = WAKEWORD_STEP_MS;
    cfg.filterbank.num_channels = CHANNELS;
    cfg.filterbank.lower_band_limit = 125;
    cfg.filterbank.upper_band_limit = 7500;
    cfg.noise_reduction.smoothing_bits = 10;
    cfg.noise_reduction.even_smoothing = 0.025f;
    cfg.noise_reduction.odd_smoothing = 0.06f;
    cfg.noise_reduction.min_signal_remaining = 0.05f;
    cfg.pcan_gain_control.enable_pcan = 1;
    cfg.pcan_gain_control.strength = 0.95f;
    cfg.pcan_gain_control.offset = 80;
    cfg.pcan_gain_control.gain_bits = 21;
    cfg.log_scale.enable_log = 1;
    cfg.log_scale.scale_shift = 6;
    FrontendState fe;
    if (!FrontendPopulateState(&cfg, &fe, RATE)) {
        ESP_LOGE(TAG, "can't set up the audio frontend: off");
        return;
    }
    ESP_LOGI(TAG, "listening for \"%s\": %u-byte model, %d frames x %d channels every %d ms, cutoff %.2f over %d",
             WAKEWORD_NAME, (unsigned)(wakeword_model_end - wakeword_model), stride, CHANNELS, stride * WAKEWORD_STEP_MS,
             WAKEWORD_CUTOFF, WAKEWORD_WINDOW);

    Resampler rs;
    std::vector<int16_t> chunk, pcm16;
    std::deque<float> scores;
    int frames = 0, inferences = 0;
    float cutoff = cutoff_setting();
    auto checked = std::chrono::steady_clock::now(), quiet_until = checked, near_logged = checked;
    while (true) {
        {
            std::unique_lock<std::mutex> lk(s_mu);
            s_cv.wait(lk, [] { return !s_queue.empty(); });
            chunk.assign(s_queue.begin(), s_queue.end());
            s_queue.clear();
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - checked > std::chrono::seconds(3)) {
            const float c = cutoff_setting();
            if (c != cutoff) ESP_LOGI(TAG, c > 0 ? "cutoff %.2f" : "off", c);
            cutoff = c;
            checked = now;
        }
        if (cutoff <= 0) continue;
        pcm16.clear();
        rs.push(chunk.data(), (int)chunk.size(), pcm16);
        const int16_t* p = pcm16.data();
        size_t left = pcm16.size();
        while (left > 0) {
            size_t read = 0;
            FrontendOutput f = FrontendProcessSamples(&fe, p, left, &read);
            p += read;
            left -= read;
            if (f.size != CHANNELS) continue;
            int8_t* dst = in->data.int8 + frames * CHANNELS;
            for (int c = 0; c < CHANNELS; c++) {
                const int q = (int)std::lround(f.values[c] * FEATURE_SCALE / in_scale) + in_zero;
                dst[c] = (int8_t)std::clamp(q, -128, 127);
            }
            if (++frames < stride) continue;
            frames = 0;
            if (interp->Invoke() != kTfLiteOk) {
                ESP_LOGE(TAG, "inference failed: off");
                return;
            }
            const int q = out->type == kTfLiteUInt8 ? out->data.uint8[0] : out->data.int8[0];
            const float score = (q - out->params.zero_point) * out->params.scale;  // che_puk: uint8, scale 1/256
            if (++inferences < WARMUP) continue;
            scores.push_back(score);
            if ((int)scores.size() > WAKEWORD_WINDOW) scores.pop_front();
            if ((int)scores.size() < WAKEWORD_WINDOW) continue;
            float avg = 0;
            for (float s : scores) avg += s;
            avg /= scores.size();
            const auto t = std::chrono::steady_clock::now();
            if (t < quiet_until) continue;
            if (avg >= cutoff) {
                scores.clear();
                quiet_until = t + COOLDOWN;
                heard(avg);
            } else if (avg > 0.5f && t - near_logged > std::chrono::seconds(1)) {
                ESP_LOGI(TAG, "almost (%.2f, cutoff %.2f)", avg, cutoff);
                near_logged = t;
            }
        }
    }
}

}  // namespace

void wakeword_feed(const int16_t* pcm, int n) {
    if (!s_started.exchange(true)) std::thread(worker).detach();
    {
        std::lock_guard<std::mutex> lk(s_mu);
        s_queue.insert(s_queue.end(), pcm, pcm + n);
        // A stalled worker never holds more than a second of audio.
        if (s_queue.size() > (size_t)IN_RATE) s_queue.erase(s_queue.begin(), s_queue.end() - IN_RATE);
    }
    s_cv.notify_one();
}
