#pragma once
#include "esp_err.h"

// TLS trust comes from the Windows certificate store (WinHTTP); this is a no-op.
static inline esp_err_t esp_crt_bundle_attach(void* conf) {
    (void)conf;
    return ESP_OK;
}
