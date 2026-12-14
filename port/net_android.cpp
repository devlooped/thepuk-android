// net.h for Android: Android owns the network (the app reports it with frame_set_network), so there is no hotspot,
// captive DNS, mDNS, scan or setup mode. The settings page (portal) is served on 127.0.0.1:<port> for the app's own
// WebView; other devices can't reach it.
#include <stdlib.h>
#include <time.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include "esp_log.h"
#include "frame.h"
#include "net.h"
#include "portal.h"

static const char* TAG = "net";

// host/shim/sim_httpd.cpp: a one-time code for requests from other machines; empty = loopback only.
std::string g_sim_lan_token;
// The simulator's Wi-Fi preview (the W key), read by some builds of the app; never on Android.
int g_sim_wifi_preview = 0;

namespace {
std::atomic<bool> s_connected{false};
std::atomic<int> s_rssi{0};
std::atomic<int> s_port{8080};
std::mutex s_mu;
std::string s_ip, s_ssid, s_tz;
net::Callbacks s_cb{};
bool s_started = false;
}  // namespace

void frame_set_network(bool connected, const std::string& ip, const std::string& ssid, int rssi) {
    bool changed;
    {
        std::lock_guard<std::mutex> lk(s_mu);
        changed = connected != s_connected || ip != s_ip;
        s_ip = ip;
        s_ssid = ssid;
    }
    s_rssi = rssi;
    s_connected = connected;
    if (changed && s_started && s_cb.state_changed) s_cb.state_changed();
}

void frame_set_portal_port(int port) { s_port = port; }

namespace net {

void start(bool, const Callbacks& cb) {
    s_cb = cb;
    portal::start(cb, (uint16_t)s_port.load());
    ESP_LOGI(TAG, "settings page: http://127.0.0.1:%d", s_port.load());
    s_started = true;
    if (s_cb.state_changed) s_cb.state_changed();
}

// The puk's setup mode (BOOT held while offline): on Android, the settings page.
void enter_setup() { frame_host_open_settings(); }
bool setup_mode() { return false; }
void setup_done() {}  // no setup mode to end
bool connected() { return s_connected; }
bool started() { return true; }  // Android's own network stack: up before the app starts
int ap_clients() { return 0; }
int rssi() { return s_connected ? s_rssi.load() : 0; }
int rssi_avg() { return rssi(); }
bool time_valid() { return true; }  // Android keeps the clock
std::string ip() {
    std::lock_guard<std::mutex> lk(s_mu);
    return s_connected ? s_ip : std::string();
}
std::string ssid() {
    std::lock_guard<std::mutex> lk(s_mu);
    return s_connected ? (s_ssid.empty() ? std::string("Wi-Fi") : s_ssid) : std::string();
}
void wifi_changed() {}
std::string ap_ssid() { return {}; }
std::string ap_password() { return {}; }
std::string setup_url() { return {}; }
std::string scan_json() { return "[]"; }
bool test_wifi(const std::string&, const std::string&, std::string* err) {
    *err = "Android chooses the Wi-Fi: change it in the device's own settings.";
    return false;
}
std::string wifi_test_json() { return "null"; }

// The settings' Wi-Fi page: Android picks the network, so the list is just the one the device is on, "scanning" only
// refreshes the page, and thepuk can't move the device to another network (only "stay on this one" succeeds).
std::vector<std::string> networks() {
    std::lock_guard<std::mutex> lk(s_mu);
    if (!s_connected) return {};
    return {s_ssid.empty() ? std::string("Wi-Fi") : s_ssid};
}
void look_for_networks() {
    if (s_started && s_cb.state_changed) s_cb.state_changed();
}
bool join_network(const std::string& ssid) {
    std::lock_guard<std::mutex> lk(s_mu);
    return s_connected && ssid == s_ssid;
}
// No setup hotspot, so no page of its own to add a network on, and none to hold open.
bool join_from_setup(const std::string&, bool) { return false; }
void release_setup() {}
void keep_radio_awake(int) {}  // Android owns the radio

// The account's time zone, for thepuk's own clock and logs (Android's Java side keeps the system zone).
void apply_timezone(const std::string& tz) {
    std::lock_guard<std::mutex> lk(s_mu);
    if (tz.empty() || tz == s_tz) return;
    s_tz = tz;
    setenv("TZ", tz.c_str(), 1);
    tzset();
}

void reboot_soon() { frame_host_restart(); }
bool radio_kept_awake() { return false; }  // Android owns the Wi-Fi and its power saving
void set_dozing(bool) {}
void update_radio_ps() {}

}  // namespace net
