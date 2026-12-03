// Small ESP-IDF runtime pieces for the desktop simulator (and hosted builds): logging, time, random, base64.
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <random>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"

bool g_sim_verbose = false;

namespace {
const auto s_t0 = std::chrono::steady_clock::now();
std::mutex s_log_mu;
}  // namespace

extern "C" {

const char* esp_err_to_name(esp_err_t code) {
    switch (code) {
        case ESP_OK: return "ESP_OK";
        case ESP_FAIL: return "ESP_FAIL";
        case ESP_ERR_NO_MEM: return "ESP_ERR_NO_MEM";
        case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
        case ESP_ERR_INVALID_STATE: return "ESP_ERR_INVALID_STATE";
        case ESP_ERR_NOT_FOUND: return "ESP_ERR_NOT_FOUND";
        case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
        case ESP_ERR_NVS_NOT_FOUND: return "ESP_ERR_NVS_NOT_FOUND";
        case ESP_ERR_NVS_INVALID_LENGTH: return "ESP_ERR_NVS_INVALID_LENGTH";
        default: return "ESP_ERR_UNKNOWN";
    }
}

void (*g_sim_log_sink)(char level, const char* tag, const char* msg) = nullptr;

void sim_log(char level, const char* tag, const char* fmt, ...) {
    if ((level == 'D' || level == 'V') && !g_sim_verbose) return;
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (g_sim_log_sink) {  // a host's own log
        g_sim_log_sink(level, tag, msg);
        return;
    }
    const char* color = level == 'E' ? "\x1b[31m" : level == 'W' ? "\x1b[33m" : level == 'I' ? "\x1b[32m" : "";
    std::lock_guard<std::mutex> lk(s_log_mu);
    fprintf(stdout, "%s%c (%lld) %s: %s\x1b[0m\n", color, level, (long long)(esp_timer_get_time() / 1000), tag, msg);
    fflush(stdout);
}

int64_t esp_timer_get_time(void) {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - s_t0).count();
}

// Cryptographic randomness (used for login PKCE verifiers and UUIDs).
void esp_fill_random(void* buf, size_t len) {
#ifdef _WIN32
    BCryptGenRandom(nullptr, (PUCHAR)buf, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
#else
    for (size_t off = 0; off < len;) {
        ssize_t n = getrandom((char*)buf + off, len - off, 0);
        if (n > 0) off += (size_t)n;
    }
#endif
}

uint32_t esp_random(void) {
    static std::mt19937 rng{std::random_device{}()};
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    return rng();
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int mbedtls_base64_encode(unsigned char* dst, size_t dlen, size_t* olen, const unsigned char* src, size_t slen) {
    size_t need = 4 * ((slen + 2) / 3);
    if (!dst || dlen < need + 1) {
        *olen = need + 1;
        return MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL;
    }
    size_t o = 0, i = 0;
    for (; i + 2 < slen; i += 3) {
        uint32_t v = (src[i] << 16) | (src[i + 1] << 8) | src[i + 2];
        dst[o++] = B64[(v >> 18) & 63];
        dst[o++] = B64[(v >> 12) & 63];
        dst[o++] = B64[(v >> 6) & 63];
        dst[o++] = B64[v & 63];
    }
    if (i < slen) {
        uint32_t v = src[i] << 16;
        if (i + 1 < slen) v |= src[i + 1] << 8;
        dst[o++] = B64[(v >> 18) & 63];
        dst[o++] = B64[(v >> 12) & 63];
        dst[o++] = i + 1 < slen ? B64[(v >> 6) & 63] : '=';
        dst[o++] = '=';
    }
    dst[o] = 0;
    *olen = o;
    return 0;
}

int mbedtls_base64_decode(unsigned char* dst, size_t dlen, size_t* olen, const unsigned char* src, size_t slen) {
    static int8_t map[256];
    static bool init = false;
    if (!init) {
        for (int k = 0; k < 256; k++) map[k] = -1;
        for (int k = 0; k < 64; k++) map[(unsigned char)B64[k]] = (int8_t)k;
        init = true;
    }
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < slen; i++) {
        unsigned char c = src[i];
        if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        int v = map[c];
        if (v < 0) return MBEDTLS_ERR_BASE64_INVALID_CHARACTER;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (dst) {
                if (o >= dlen) return MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL;
                dst[o] = (unsigned char)(acc >> bits);
            }
            o++;
        }
    }
    *olen = o;
    return dst ? 0 : MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL;
}

}  // extern "C"
