// esp_codec_dev read/write on AAudio, so core/main/audio.cpp runs unchanged (as on the simulator's WinMM).
// Mono PCM16 at 24 kHz both ways; both calls block like the puk's I2S DMA, which paces audio.cpp's tasks.
//
// The speaker plays on the media stream, so the device's own volume control sets the loudness: thepuk's volume
// setting is ignored here (esp_codec_dev_set_out_vol). The mic is unprocessed (VOICE_RECOGNITION: no AGC, no noise
// suppression, as on the puk). Both go where Android routes them (the device's own microphone and speaker, or a USB
// or headset one while it is plugged in), unless the app picks devices (frame_audio_devices).
// A stream that fails (a USB mic unplugged, an audio server restart, no RECORD_AUDIO permission yet) is reopened once a
// second; meanwhile the calls keep the real-time pace with silence.
#include <aaudio/AAudio.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "frame.h"

static const char* TAG = "audio-android";

namespace {

constexpr int RATE = 24000;
constexpr int64_t TIMEOUT_NS = 500 * 1000 * 1000LL;

struct Dev {
    bool input;
    std::mutex mu;
    AAudioStream* s = nullptr;
    std::chrono::steady_clock::time_point retry{};  // next reopen attempt
    std::chrono::steady_clock::time_point next{};   // pacing while closed
    bool warned = false;
};
Dev s_out{false}, s_in{true};
float s_mic_gain = 1.0f;
std::atomic<int> s_in_device{0}, s_out_device{0};  // AudioDeviceInfo ids; 0 = Android's routing

// Trying Android's own echo canceller: `adb shell setprop debug.thepuk.aec 1` opens the mic as VOICE_COMMUNICATION
// (Android's echo canceller and noise suppression, where the device has them), 2 also plays the speaker as a voice
// call (some devices only cancel echo against that), 0 or unset is the default. Read when a stream opens: restart
// the app after changing it.
int aec_mode() {
    char v[PROP_VALUE_MAX] = "";
    __system_property_get("debug.thepuk.aec", v);
    return atoi(v);
}

// Echo meter: how much of the speaker comes back in the mic, over each stretch of the speaker playing (as the
// puck's echo.cpp logs it). Logged when the speaker goes quiet, for stretches of a second or more.
std::atomic<double> s_spk_e{0};      // speaker energy of the chunks written since the last mic read
std::atomic<int> s_spk_n{0};
struct Meter {
    double spk = 0, mic = 0;  // energy sums over frames with the speaker playing
    long frames = 0;          // mic samples with the speaker playing
    double quiet_mic = 0;     // mic energy with the speaker silent (the room), for comparison
    long quiet_frames = 0;
    int quiet_run = 0;        // mic reads in a row with the speaker silent
} s_m;

float dbfs(double e, long n) { return n > 0 && e > 0 ? 10.0f * std::log10((float)(e / n) / (32768.0f * 32768.0f)) : -96.0f; }

void meter(const int16_t* mic, int n) {
    double me = 0;
    for (int i = 0; i < n; i++) me += (double)mic[i] * mic[i];
    const int sn = s_spk_n.exchange(0);
    const double se = s_spk_e.exchange(0);
    const bool playing = sn > 0 && se / sn > 60.0 * 60.0;  // as echo.cpp's REF_ACTIVE
    if (playing) {
        s_m.spk += se / sn * n;
        s_m.mic += me;
        s_m.frames += n;
        s_m.quiet_run = 0;
        return;
    }
    s_m.quiet_mic += me;
    s_m.quiet_frames += n;
    if (++s_m.quiet_run == 10 && s_m.frames >= RATE) {  // the speaker has been quiet a moment: the stretch is over
        const float spk = dbfs(s_m.spk, s_m.frames), m = dbfs(s_m.mic, s_m.frames);
        ESP_LOGI(TAG, "echo: the bot spoke %ld ms, speaker %.0f dBFS, mic %.0f dBFS (%+.0f dB back), room %.0f dBFS, aec mode %d",
                 s_m.frames * 1000 / RATE, spk, m, m - spk, dbfs(s_m.quiet_mic, s_m.quiet_frames), aec_mode());
        s_m = Meter{};
    } else if (s_m.quiet_run >= 10 && s_m.frames < RATE) {
        s_m.spk = s_m.mic = 0;
        s_m.frames = 0;
    }
}

void close_locked(Dev& d) {
    if (!d.s) return;
    AAudioStream_requestStop(d.s);
    AAudioStream_close(d.s);
    d.s = nullptr;
}

bool open_locked(Dev& d) {
    if (d.s) return true;
    const auto now = std::chrono::steady_clock::now();
    if (now < d.retry) return false;
    d.retry = now + std::chrono::seconds(1);
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
    AAudioStreamBuilder_setDirection(b, d.input ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setSampleRate(b, RATE);
    AAudioStreamBuilder_setChannelCount(b, 1);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    if (const int dev = (d.input ? s_in_device : s_out_device).load()) AAudioStreamBuilder_setDeviceId(b, dev);
    const int aec = aec_mode();
    if (d.input) {
        AAudioStreamBuilder_setInputPreset(b, aec >= 1 ? AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION
                                                       : AAUDIO_INPUT_PRESET_VOICE_RECOGNITION);
    } else {
        AAudioStreamBuilder_setUsage(b, aec >= 2 ? AAUDIO_USAGE_VOICE_COMMUNICATION : AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_SPEECH);
    }
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        if (!d.warned) ESP_LOGW(TAG, "%s: can't open (%s)%s", d.input ? "mic" : "speaker", AAudio_convertResultToText(r),
                                d.input ? "; RECORD_AUDIO granted?" : "");
        d.warned = true;
        return false;
    }
    if (AAudioStream_getSampleRate(s) != RATE || AAudioStream_getChannelCount(s) != 1) {
        ESP_LOGE(TAG, "%s: got %d Hz x%d instead of %d Hz mono", d.input ? "mic" : "speaker", AAudioStream_getSampleRate(s),
                 AAudioStream_getChannelCount(s), RATE);
        AAudioStream_close(s);
        return false;
    }
    if (!d.input) AAudioStream_setBufferSizeInFrames(s, RATE / 10);  // ~100 ms queued at most: a tap stops it at once
    if ((r = AAudioStream_requestStart(s)) != AAUDIO_OK) {
        ESP_LOGW(TAG, "%s: can't start (%s)", d.input ? "mic" : "speaker", AAudio_convertResultToText(r));
        AAudioStream_close(s);
        return false;
    }
    ESP_LOGI(TAG, "%s open: %d Hz, burst %d frames, aec mode %d, device %d, %s", d.input ? "mic" : "speaker",
             AAudioStream_getSampleRate(s), AAudioStream_getFramesPerBurst(s), aec, AAudioStream_getDeviceId(s),
             AAudioStream_getPerformanceMode(s) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY ? "low latency" : "normal");
    d.s = s;
    d.warned = false;
    return true;
}

// No stream: wait out the audio's duration, like the device would.
void pace(Dev& d, int samples) {
    const auto now = std::chrono::steady_clock::now();
    if (d.next < now - std::chrono::milliseconds(200)) d.next = now;
    d.next += std::chrono::microseconds((int64_t)samples * 1000000 / RATE);
    std::this_thread::sleep_until(d.next);
}

// Moves `samples` frames through the stream; false (and the stream closed for a reopen) on an error.
bool transfer(Dev& d, int16_t* pcm, int samples) {
    int done = 0;
    while (done < samples) {
        aaudio_result_t n = d.input ? AAudioStream_read(d.s, pcm + done, samples - done, TIMEOUT_NS)
                                    : AAudioStream_write(d.s, pcm + done, samples - done, TIMEOUT_NS);
        if (n < 0) {
            ESP_LOGW(TAG, "%s: %s, reopening", d.input ? "mic" : "speaker", AAudio_convertResultToText(n));
            close_locked(d);
            return false;
        }
        if (n == 0) {  // timed out: the stream stalled
            ESP_LOGW(TAG, "%s: stalled, reopening", d.input ? "mic" : "speaker");
            close_locked(d);
            return false;
        }
        done += n;
    }
    return true;
}

}  // namespace

void* sim_audio_open_speaker() { return &s_out; }
void* sim_audio_open_mic(int gain_db) {
    s_mic_gain = gain_db > 30 ? std::pow(10.0f, (gain_db - 30) / 20.0f) : 1.0f;  // as on the simulator: +30 dB = 1x
    return &s_in;
}
void sim_audio_set_mic_gain(int gain_db) { sim_audio_open_mic(gain_db); }
// audio::duplex(): no. A device's mic can hear its own speaker louder than a person: on the photo frame this port was
// first written for, a USB mic heard it ~6 dB louder than what was sent to it (-16 dBFS for -22 dBFS sent), above a
// person (-20..-35 dBFS), and Android's echo canceller did nothing about it (aec modes 1 and 2 measured the same). So
// the mic closes while the bot talks and a tap interrupts.
bool sim_audio_duplex() { return false; }

extern "C" {

int esp_codec_dev_write(esp_codec_dev_handle_t dev, void* data, int len) {
    if (dev != &s_out) return ESP_CODEC_DEV_DRV_ERR;
    const int samples = len / 2;
    {
        const int16_t* p = (const int16_t*)data;
        double e = 0;
        for (int i = 0; i < samples; i++) e += (double)p[i] * p[i];
        s_spk_e.store(s_spk_e.load() + e / std::max(samples, 1));
        s_spk_n.fetch_add(1);
    }
    std::unique_lock<std::mutex> lk(s_out.mu);
    if (open_locked(s_out) && transfer(s_out, (int16_t*)data, samples)) return ESP_CODEC_DEV_OK;
    lk.unlock();
    pace(s_out, samples);
    return ESP_CODEC_DEV_OK;
}

int esp_codec_dev_read(esp_codec_dev_handle_t dev, void* data, int len) {
    if (dev != &s_in) return ESP_CODEC_DEV_DRV_ERR;
    const int samples = len / 2;
    int16_t* pcm = (int16_t*)data;
    std::unique_lock<std::mutex> lk(s_in.mu);
    if (open_locked(s_in) && transfer(s_in, pcm, samples)) {
        const float g = s_mic_gain;
        if (g != 1.0f)
            for (int i = 0; i < samples; i++) pcm[i] = (int16_t)std::fmax(-32768.f, std::fmin(32767.f, pcm[i] * g));
        meter(pcm, samples);
        wakeword_feed(pcm, samples);
        return ESP_CODEC_DEV_OK;
    }
    lk.unlock();
    memset(data, 0, len);
    pace(s_in, samples);
    return ESP_CODEC_DEV_OK;
}

// The device's volume control (media stream) sets the loudness; thepuk's own volume doesn't scale it again.
int esp_codec_dev_set_out_vol(esp_codec_dev_handle_t, int) { return ESP_CODEC_DEV_OK; }

}  // extern "C"

// Stops both streams (the library is shutting down). The next read/write reopens them.
void frame_audio_close() {
    for (Dev* d : {&s_out, &s_in}) {
        std::lock_guard<std::mutex> lk(d->mu);
        close_locked(*d);
    }
}

void frame_audio_devices(int input, int output) {
    const bool same_in = s_in_device.exchange(input) == input;
    const bool same_out = s_out_device.exchange(output) == output;
    if (same_in && same_out) return;
    ESP_LOGI(TAG, "devices: mic %d, speaker %d (0: Android's choice)", input, output);
    for (Dev* d : {&s_out, &s_in}) {  // reopened on the next read or write, right away
        std::lock_guard<std::mutex> lk(d->mu);
        close_locked(*d);
        d->retry = {};
        d->warned = false;
    }
}
