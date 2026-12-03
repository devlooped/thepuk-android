#pragma once
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif
void sim_log(char level, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
// Set by a host that embeds thepuk to send the log to its platform's own (its first thing, before any log line);
// unset, the log goes to stdout.
extern void (*g_sim_log_sink)(char level, const char* tag, const char* msg);
#ifdef __cplusplus
}
#endif

#define ESP_LOGE(tag, fmt, ...) sim_log('E', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) sim_log('W', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) sim_log('I', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) sim_log('D', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) sim_log('V', tag, fmt, ##__VA_ARGS__)
