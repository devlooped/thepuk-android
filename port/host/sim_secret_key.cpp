// Host device key derivation for firmware/main/secret.cpp (the ESP32 uses eFuse HMAC_UP in secret_key_esp.cpp).
// Fixed built-in key matching the pre-split simulator, so existing thepuk_sim_nvs.bin files continue to open.
#include <stdint.h>
#include <cstring>
#include "mbedtls/md.h"

namespace secret {

bool derive_device_key(const char* label, uint8_t out[32]) {
    static const uint8_t BUILT_IN[32] = {
        0x5e, 0x7a, 0x91, 0x0c, 0x3d, 0xb4, 0x62, 0xe8, 0x17, 0xa9, 0x4f, 0xd0, 0x86, 0x2b, 0xc5, 0x73,
        0x0e, 0x99, 0x58, 0xf1, 0x24, 0x6d, 0xba, 0x03, 0xcf, 0x41, 0x8e, 0x37, 0xe2, 0x1a, 0x6b, 0x95,
    };
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return md && mbedtls_md_hmac(md, BUILT_IN, sizeof BUILT_IN, reinterpret_cast<const uint8_t*>(label),
                                std::strlen(label), out) == 0;
}

}  // namespace secret
