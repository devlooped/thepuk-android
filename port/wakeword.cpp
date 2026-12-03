// Wake words for thepuk on the frame: saying one taps the puk, which starts a conversation, as a finger would.
//
// thepuk (hosted) reads the USB mic all the time through audio_aaudio.cpp, which hands every chunk here too
// (wakeword_feed), so nothing opens the mic a second time. A worker thread resamples it to 16 kHz, turns it into the
// features microWakeWord models are trained on (TensorFlow's audio microfrontend: 30 ms windows, 40 channels, PCAN
// and noise reduction, a frame every WAKEWORD_STEP_MS), once, and feeds them to every wake word's streaming model
// (TensorFlow Lite Micro, each with its own arena), which runs every few frames. When the average of a model's last
// scores (its manifest's window) passes its cutoff and the puk is idle (not listening, not speaking), it taps the
// middle of the screen, and once more if that tap only woke the screen; then every model's window starts over, so
// another word doesn't fire on the same utterance. The models are built into the library (wakeword_model.S); their
// manifests' numbers come from CMake (wakeword_models.inc, one WAKEWORD_MODEL line per word).
//
// `adb shell setprop debug.thepuk.wakeword off` turns them all off, a number between 0 and 1 replaces every cutoff
// (e.g. 0.9), `che=0.4,hey=off` sets words by their key (the first word of the wake word, lowercase) and leaves the
// rest at the manifest's; unset is the manifests'. Read every few seconds, no restart needed. Scores above 0.5 that
// don't reach the cutoff are logged (at most once a second per word) to tune it: `adb logcat -s thepuk | grep wakeword`.
#include <android/log.h>
#include <pthread.h>
#include <strings.h>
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
#include <string>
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

#define WAKEWORD_MODEL(i, file, name, key, cutoff, window, arena) \
    extern "C" const uint8_t wakeword_model_##i[];                \
    extern "C" const uint8_t wakeword_model_##i##_end[];
#include "wakeword_models.inc"
#undef WAKEWORD_MODEL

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

// A wake word, from its manifest (wakeword_models.inc).
struct Spec {
    const char* name;  // "Che puk"
    const char* key;   // "che", for debug.thepuk.wakeword
    float cutoff;
    int window;
    int arena;
    const uint8_t* model;
    const uint8_t* model_end;
};

const Spec SPECS[] = {
#define WAKEWORD_MODEL(i, file, name, key, cutoff, window, arena) \
    {name, key, cutoff, window, arena, wakeword_model_##i, wakeword_model_##i##_end},
#include "wakeword_models.inc"
#undef WAKEWORD_MODEL
};
static_assert(sizeof(SPECS) / sizeof(SPECS[0]) == WAKEWORD_MODELS, "wakeword_models.inc and WAKEWORD_MODELS disagree");

// One value of debug.thepuk.wakeword: off (0), a cutoff, or -1 if it is neither.
float parse_cutoff(const std::string& v) {
    if (v == "off" || v == "0") return 0;
    char* end = nullptr;
    const float f = strtof(v.c_str(), &end);
    return !v.empty() && *end == 0 && f > 0 && f < 1 ? f : -1;
}

// off (0) / the cutoff to use for a word: from debug.thepuk.wakeword, a comma-separated list of values, either for
// every word ("0.9", "off") or for one ("che=0.4"); the word's own wins. Unset or not valid: the manifest's.
float cutoff_setting(const Spec& w) {
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.thepuk.wakeword", v);
    const std::string s = v;
    float every = -1, own = -1;
    for (size_t start = 0; start <= s.size();) {
        size_t end = s.find(',', start);
        if (end == std::string::npos) end = s.size();
        const std::string item = s.substr(start, end - start);
        start = end + 1;
        const size_t eq = item.find('=');
        if (eq == std::string::npos) {
            if (const float f = parse_cutoff(item); f >= 0) every = f;
        } else if (eq == strlen(w.key) && strncasecmp(item.c_str(), w.key, eq) == 0) {
            if (const float f = parse_cutoff(item.substr(eq + 1)); f >= 0) own = f;
        }
    }
    return own >= 0 ? own : every >= 0 ? every : w.cutoff;
}

void tap() {
    frame_touch(FRAME_TOUCH_DOWN, TAP_X, TAP_Y);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    frame_touch(FRAME_TOUCH_UP, TAP_X, TAP_Y);
}

// A wake word was heard: talk, if the puk isn't busy. A tap can be swallowed: when thepuk has dimmed or blanked its
// screen, or shows a notice, the first tap only wakes it (or closes the notice), and it sets the brightness when it
// does. So if the brightness was set right after the tap, tap once more.
void heard(const char* word, float score) {
    // Only from idle: during a conversation (even in the pauses, when nothing is captured or played) a tap ends it.
    // app::phase_name() is the core's own phase (app.h).
    const char* phase = app::phase_name();
    if (strcmp(phase, "idle") != 0 || audio::capturing() || audio::playing()) {
        ESP_LOGI(TAG, "heard \"%s\" (%.2f), but the puk is busy (%s)", word, score, phase);
        return;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        const int before = frame_brightness_calls();
        tap();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (frame_brightness_calls() == before) {
            ESP_LOGI(TAG, "heard \"%s\" (%.2f): tapped%s", word, score,
                     attempt ? " again (the first tap woke the screen)" : "");
            return;
        }
    }
    ESP_LOGW(TAG, "heard \"%s\" (%.2f): two taps only woke the screen", word, score);
}

// A wake word's model at work: its interpreter and arena, the frames gathered for its next inference, its window.
struct Model {
    const Spec* w = nullptr;
    tflite::MicroInterpreter* interp = nullptr;
    TfLiteTensor* in = nullptr;
    TfLiteTensor* out = nullptr;
    int stride = 0;  // feature frames per inference
    float in_scale = 1;
    int in_zero = 0;
    int frames = 0, inferences = 0;
    std::deque<float> scores;
    float cutoff = 0;  // 0: off
    bool broken = false;  // its inference failed: off for good
    std::chrono::steady_clock::time_point near_logged;
};

const tflite::MicroOpResolver& op_resolver() {
    static tflite::MicroMutableOpResolver<24> ops;
    static bool added = false;
    if (added) return ops;
    added = true;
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
    return ops;
}

// Sets up a word's interpreter; false (and logged) if its model can't run here.
bool load(Model& m) {
    const Spec& w = *m.w;
    const tflite::Model* model = tflite::GetModel(w.model);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG, "\"%s\": model schema %u, expected %d: off", w.name, (unsigned)model->version(),
                 TFLITE_SCHEMA_VERSION);
        return false;
    }
    // Room to spare over the manifest's arena: a few KB more costs nothing here.
    const size_t arena_size = (size_t)w.arena * 2 + 16 * 1024;
    uint8_t* arena = (uint8_t*)aligned_alloc(16, (arena_size + 15) / 16 * 16);
    tflite::MicroAllocator* alloc = tflite::MicroAllocator::Create(arena, arena_size);
    tflite::MicroResourceVariables* vars = tflite::MicroResourceVariables::Create(alloc, 20);
    m.interp = new tflite::MicroInterpreter(model, op_resolver(), alloc, vars);
    if (m.interp->AllocateTensors() != kTfLiteOk) {
        ESP_LOGE(TAG, "\"%s\": can't allocate the model's tensors: off", w.name);
        return false;
    }
    m.in = m.interp->input(0);
    m.out = m.interp->output(0);
    if (m.in->type != kTfLiteInt8 || m.in->dims->size != 3 || m.in->dims->data[2] != CHANNELS ||
        (m.out->type != kTfLiteUInt8 && m.out->type != kTfLiteInt8)) {
        ESP_LOGE(TAG, "\"%s\": unexpected model tensors (input type %d, %d dims): off", w.name, m.in->type,
                 m.in->dims->size);
        return false;
    }
    m.stride = m.in->dims->data[1];
    m.in_scale = m.in->params.scale;
    m.in_zero = m.in->params.zero_point;
    ESP_LOGI(TAG, "listening for \"%s\" (%s): %u-byte model, %d frames x %d channels every %d ms, cutoff %.2f over %d",
             w.name, w.key, (unsigned)(w.model_end - w.model), m.stride, CHANNELS, m.stride * WAKEWORD_STEP_MS,
             w.cutoff, w.window);
    return true;
}

void worker() {
    pthread_setname_np(pthread_self(), "wakeword");
    std::vector<Model> models;
    for (const Spec& w : SPECS) {
        Model m;
        m.w = &w;
        if (load(m)) models.push_back(std::move(m));
    }
    if (models.empty()) return;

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

    Resampler rs;
    std::vector<int16_t> chunk, pcm16;
    float features[CHANNELS];
    for (Model& m : models) m.cutoff = cutoff_setting(*m.w);
    auto checked = std::chrono::steady_clock::now(), quiet_until = checked;
    while (true) {
        {
            std::unique_lock<std::mutex> lk(s_mu);
            s_cv.wait(lk, [] { return !s_queue.empty(); });
            chunk.assign(s_queue.begin(), s_queue.end());
            s_queue.clear();
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - checked > std::chrono::seconds(3)) {
            for (Model& m : models) {
                if (m.broken) continue;
                const float c = cutoff_setting(*m.w);
                if (c == m.cutoff) continue;
                if (c > 0) ESP_LOGI(TAG, "\"%s\": cutoff %.2f", m.w->name, c);
                else ESP_LOGI(TAG, "\"%s\": off", m.w->name);
                if (m.cutoff <= 0) m.inferences = 0;  // back on: its state is stale, warm up again
                m.cutoff = c;
            }
            checked = now;
        }
        if (std::none_of(models.begin(), models.end(), [](const Model& m) { return m.cutoff > 0; })) continue;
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
            for (int c = 0; c < CHANNELS; c++) features[c] = f.values[c] * FEATURE_SCALE;
            for (Model& m : models) {
                if (m.cutoff <= 0) continue;
                int8_t* dst = m.in->data.int8 + m.frames * CHANNELS;
                for (int c = 0; c < CHANNELS; c++) {
                    const int q = (int)std::lround(features[c] / m.in_scale) + m.in_zero;
                    dst[c] = (int8_t)std::clamp(q, -128, 127);
                }
                if (++m.frames < m.stride) continue;
                m.frames = 0;
                if (m.interp->Invoke() != kTfLiteOk) {
                    ESP_LOGE(TAG, "\"%s\": inference failed: off", m.w->name);
                    m.cutoff = 0;
                    m.broken = true;
                    continue;
                }
                const TfLiteTensor* out = m.out;
                const int q = out->type == kTfLiteUInt8 ? out->data.uint8[0] : out->data.int8[0];
                const float score = (q - out->params.zero_point) * out->params.scale;  // che_puk: uint8, scale 1/256
                if (++m.inferences < WARMUP) continue;
                m.scores.push_back(score);
                if ((int)m.scores.size() > m.w->window) m.scores.pop_front();
                if ((int)m.scores.size() < m.w->window) continue;
                float avg = 0;
                for (float s : m.scores) avg += s;
                avg /= m.scores.size();
                const auto t = std::chrono::steady_clock::now();
                if (t < quiet_until) continue;
                if (avg >= m.cutoff) {
                    for (Model& o : models) o.scores.clear();  // the other words start over too
                    quiet_until = t + COOLDOWN;
                    heard(m.w->name, avg);
                } else if (avg > 0.5f && t - m.near_logged > std::chrono::seconds(1)) {
                    ESP_LOGI(TAG, "almost \"%s\" (%.2f, cutoff %.2f)", m.w->name, avg, m.cutoff);
                    m.near_logged = t;
                }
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
