// The core's extension hooks (core/main/ext.h) for thepuk hosted in an Android app, in a build from the core alone
// (a build against puk.bot uses its own). As the core's ext_default.cpp, except that the app owns what a puk has of
// its own: no sleep, no volume or brightness of its own (has_device_controls), press and hold and the setup QR open the
// settings page (net::enter_setup, which asks the app to show it), and the page is told it is hosted and what the device is.
#include "ext.h"

#include <cstdio>
#include "portal.h"
#include "util.h"

#ifndef THEPUK_DEVICE_NOUN
#define THEPUK_DEVICE_NOUN "device"
#endif

extern const char portal_html_start[] asm("_binary_portal_html_start");
extern const char portal_html_end[] asm("_binary_portal_html_end");

namespace ext {

bool has_sleep() { return false; }             // Android sleeps the screen, not thepuk
bool has_device_controls() { return false; }   // volume and brightness are the device's
bool can_sleep() { return true; }
int wifi_signal_override() { return -1; }
bool full_swipe_repaint() { return false; }
SocketTuning socket_tuning() { return {}; }
void on_speaker_underrun() {}
bool force_all_linked() { return false; }
bool force_linked(const char*) { return false; }
const char* product_name() { return "Open Puk"; }  // the settings' About page, over the version

void on_early_boot() {}
void on_boot() {}
void on_crash_recorded(const std::string&) {}
void on_settings_loaded() {}
void on_settings_saved() {}
void on_net_started(const net::Callbacks&) {}
void on_wifi_down() {}
void on_tick(uint32_t) {}
void on_app_event(int) {}
// Press and hold: the settings page, full screen (net_android.cpp asks the app).
bool on_long_press() {
    net::enter_setup();
    return true;
}
void on_interrupted() {}
void on_task_relayed() {}
void on_reply_audio(uint32_t) {}
void on_reply() {}
void on_conversation(Conversation) {}
void on_answer(int, bool) {}
bool steps_wanted(ui::Steps*) { return false; }
bool hold_tutorial() { return false; }
void toggles(Toggle*) {}
void set_toggle(int, bool) {}
void settings_to_json(cJSON*) {}
void settings_from_json(const cJSON*) {}
uint32_t screen_off_ms(uint32_t ms) { return ms; }
bool rest_dim_begin(uint32_t*) { return false; }
bool rest_dim_wanted() { return false; }
void rest_dim_end() {}

bool touch_override(int32_t*, int32_t*, bool*) { return false; }
void on_speaker_frame(const int16_t*, size_t, bool) {}
void on_mic_frame(int16_t*, int16_t*, size_t, float, bool) {}

bool gate_enabled() { return false; }
bool gate_claims_valid() { return true; }
bool gate_allows(const char*) { return true; }
bool gate_offers(const char*) { return true; }
std::string gate_account_name() { return {}; }
std::string gate_idle_hint() { return {}; }
void gate_on_net_connected() {}
void gate_show_locked(provider::Provider&) {}
void gate_on_action() {}
void gate_tick(bool, bool, bool) {}
const char* gate_setting_title() { return ""; }
const char* gate_setting_button() { return ""; }
bool gate_blocks_config(std::string*) { return false; }
bool gate_blocks_provider_action(const char*, const std::string&, std::string*) { return false; }
bool is_extra_account_id(const std::string&) { return false; }
bool handle_extra_account_state(const char*, std::string*) { return false; }
bool handle_extra_account_action(const char*, const std::string&, const std::string&, std::string*) { return false; }

// The setup page's QR (an assistant to set up, Setup): the app has the page on the same screen, so it opens there
// instead. The QR's http://<ip>/ couldn't be opened anyway: the page listens on 127.0.0.1 only. The page reads what it
// was opened for (sign in to Grok Bot) from /api/state's setup_intent, as it would from a phone.
bool setup_qr_show(const std::string&, const std::string&, const std::string&, const std::string&) {
    net::enter_setup();
    return true;
}
void setup_qr_tick(uint32_t) {}
void setup_qr_hide() {}

const char* portal_page_sha256() {
    static const std::string hex = [] {
        const char* start = portal_html_start;
        const char* end = portal_html_end;
        const size_t len = (end > start) ? (size_t)(end - start - 1) : 0;
        uint8_t digest[32];
        util::sha256(start, len, digest);
        char out[65];
        for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", digest[i]);
        out[64] = '\0';
        return std::string(out);
    }();
    return hex.c_str();
}

bool portal_index(httpd_req_t* req, const net::Callbacks&, esp_err_t* result) {
    static const std::string etag = "\"" + std::string(portal_page_sha256()).substr(0, 16) + "\"";
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "ETag", etag.c_str());
    if (portal::header_has(req, "If-None-Match", etag.c_str())) {
        httpd_resp_set_status(req, "304 Not Modified");
        *result = httpd_resp_send(req, nullptr, 0);
        return true;
    }
    const char* start = portal_html_start;
    const char* end = portal_html_end;
    const size_t len = (end > start) ? (size_t)(end - start - 1) : 0;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    *result = httpd_resp_send(req, start, (ssize_t)len);
    return true;
}

// /api/state's net: hosted in an app (a page that knows it hides Wi-Fi, volume, brightness and updates).
std::string portal_net_extra_json() { return "\"hosted\":true,\"sim\":false"; }
std::string portal_state_extra_json() { return {}; }
int portal_extra_route_count() { return 0; }
void portal_register_routes(httpd_handle_t, const net::Callbacks&) {}
const char* portal_device_noun() { return THEPUK_DEVICE_NOUN; }
// The page listens on 127.0.0.1 only (host/shim/sim_httpd.cpp): only this device reaches it.
bool portal_trusted(httpd_req_t*) { return true; }
bool is_extra_secret_blob(const char*) { return false; }

const PageRenderer* custom_page_renderer() { return nullptr; }
const HomeBot* home_bot() { return nullptr; }
const Wear* wear() { return nullptr; }
bool custom_shape_from_str(const char*, Shape*) { return false; }
const char* custom_shape_to_str(Shape) { return "circle"; }

}  // namespace ext
