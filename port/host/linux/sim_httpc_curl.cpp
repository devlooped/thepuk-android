// httpc on libcurl for the Linux simulator and hosted builds. TLS uses the system's CA certificates, or the
// bundle in g_sim_ca_file (a host can gather its own into one file).
#include <curl/curl.h>

#include <strings.h>

#include <cstring>
#include <mutex>
#include <string>
#include "esp_log.h"
#include "httpc.h"

static const char* TAG = "httpc";

std::string g_sim_ca_file;  // empty = curl's default CA store; also read by sim_ws_openssl.cpp

namespace {

struct Xfer {
    httpc::Response* resp;
    const httpc::DataFn* on_data;
    CURL* h;
    bool headers_done = false;
    bool aborted = false;
    bool got_data = false;
};

size_t on_header(char* p, size_t sz, size_t n, void* ud) {
    auto* x = static_cast<Xfer*>(ud);
    const size_t len = sz * n;
    if (len > 11 && !strncasecmp(p, "set-cookie:", 11) && x->resp->set_cookies.size() < 16) {
        std::string v(p + 11, len - 11);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(0, 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
        x->resp->set_cookies.push_back(v);
    }
    // A blank line ends a header block; skip interim 1xx responses (100 Continue).
    if (len <= 2 && (len == 0 || p[0] == '\r' || p[0] == '\n')) {
        long code = 0;
        curl_easy_getinfo(x->h, CURLINFO_RESPONSE_CODE, &code);
        if (code >= 200) {
            x->resp->status = (int)code;
            char* ct = nullptr;
            curl_easy_getinfo(x->h, CURLINFO_CONTENT_TYPE, &ct);
            x->resp->content_type = ct ? ct : "";
            x->headers_done = true;
        }
    }
    return len;
}

size_t on_body(char* p, size_t sz, size_t n, void* ud) {
    auto* x = static_cast<Xfer*>(ud);
    const size_t len = sz * n;
    x->got_data = true;
    if (!(*x->on_data)(p, len)) {
        x->aborted = true;
        return 0;  // makes curl stop the transfer
    }
    return len;
}

}  // namespace

namespace httpc {

int perform(const Request& req, Response* resp, const DataFn& on_data, const IdleFn& on_idle) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    Response local;
    if (!resp) resp = &local;
    *resp = Response{};

    CURL* h = curl_easy_init();
    if (!h) return -1;
    Xfer x{resp, &on_data, h};
    curl_slist* hdrs = nullptr;
    for (const auto& kv : req.headers) hdrs = curl_slist_append(hdrs, (kv.first + ": " + kv.second).c_str());
    hdrs = curl_slist_append(hdrs, "Expect:");  // no 100-continue round trip
    curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, req.method.c_str());
    if (req.method == "POST" || !req.body.empty()) {
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, req.body.data());
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)req.body.size());
    }
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "thepuk-Sim/1.0");
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)req.timeout_ms);
    // Streams may stay quiet for long stretches between events (WinHTTP build: 10 min receive timeout).
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 600L);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &x);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &x);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
    if (!g_sim_ca_file.empty()) curl_easy_setopt(h, CURLOPT_CAINFO, g_sim_ca_file.c_str());

    CURLM* m = curl_multi_init();
    curl_multi_add_handle(m, h);
    int running = 1, rc = 0;
    const uint64_t headers_deadline_ms = (uint64_t)req.timeout_ms;
    uint64_t waited = 0;
    while (running) {
        x.got_data = false;
        if (curl_multi_perform(m, &running) != CURLM_OK) break;
        if (!running) break;
        int fds = 0;
        curl_multi_poll(m, nullptr, 0, 200, &fds);
        curl_multi_perform(m, &running);
        if (x.aborted) break;
        if (!x.headers_done) {
            // Connect + response headers within timeout_ms, like the device client.
            if ((waited += 200) > headers_deadline_ms + 200) {
                rc = -1;
                break;
            }
            continue;
        }
        if (!x.got_data && on_idle && !on_idle()) {
            x.aborted = true;
            break;
        }
    }
    CURLcode res = CURLE_OK;
    int left = 0;
    while (CURLMsg* msg = curl_multi_info_read(m, &left))
        if (msg->msg == CURLMSG_DONE) res = msg->data.result;

    if (x.aborted) rc = -2;
    else if (rc == 0) {
        if (!x.headers_done) {
            ESP_LOGW(TAG, "request failed (%s): %s", curl_easy_strerror(res), httpc::for_log(req.url).c_str());
            rc = -1;
        } else {
            rc = res == CURLE_OK ? resp->status : -3;
        }
    }
    curl_multi_remove_handle(m, h);
    curl_multi_cleanup(m);
    curl_easy_cleanup(h);
    curl_slist_free_all(hdrs);
    return rc;
}

}  // namespace httpc
