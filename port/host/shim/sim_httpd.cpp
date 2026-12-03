// esp_http_server for the simulator: a small blocking HTTP/1.1 server on 127.0.0.1 (all addresses with --phone)
// (one thread per connection, Connection: close) that runs the firmware's URI handlers.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define SIM_SEND_FLAGS 0
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <cerrno>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define closesocket ::close
#define SD_SEND SHUT_WR
#define _strnicmp strncasecmp
#define SIM_SEND_FLAGS MSG_NOSIGNAL
static void Sleep(int ms) { usleep(ms * 1000); }
#endif

#include <algorithm>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "esp_http_server.h"
#include "esp_log.h"

static const char* TAG = "httpd";

extern std::string g_sim_lan_token;  // sim_net.cpp: set with --phone

namespace {

struct Server {
    httpd_config_t cfg;
    std::vector<httpd_uri_t> routes;
    SOCKET sock = INVALID_SOCKET;
};

struct Session {
    SOCKET sock;
    std::string pending;  // body bytes read together with the headers
    std::string status = "200 OK";
    std::string type = "text/html";
    std::string headers;
    bool sent = false;
    std::string req_head;  // request line and headers, for httpd_req_get_hdr_value_str
};

bool send_all(SOCKET s, const char* p, size_t n) {
    while (n) {
        int w = send(s, p, (int)std::min<size_t>(n, 1 << 20), SIM_SEND_FLAGS);
        if (w <= 0) return false;
        p += w;
        n -= w;
    }
    return true;
}

void reply_plain(SOCKET s, const char* status) {
    std::string r = std::string("HTTP/1.1 ") + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    send_all(s, r.data(), r.size());
}

void serve(Server* srv, SOCKET s) {
#ifdef _WIN32
    DWORD tmo = 5000;
#else
    timeval tmo{5, 0};
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
    std::string buf;
    size_t hdr_end = std::string::npos;
    char tmp[4096];
    while ((hdr_end = buf.find("\r\n\r\n")) == std::string::npos) {
        int n = recv(s, tmp, sizeof(tmp), 0);
        if (n <= 0 || buf.size() > 32 * 1024) {
            closesocket(s);
            return;
        }
        buf.append(tmp, n);
    }
    const std::string head = buf.substr(0, hdr_end);
    const size_t sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) {
        reply_plain(s, "400 Bad Request");
        closesocket(s);
        return;
    }
    const std::string method = head.substr(0, sp1), uri = head.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t content_len = 0;
    std::string cookie;
    for (size_t p = head.find("\r\n"); p != std::string::npos; p = head.find("\r\n", p + 2)) {
        if (_strnicmp(head.c_str() + p + 2, "content-length:", 15) == 0) content_len = strtoul(head.c_str() + p + 17, nullptr, 10);
        if (_strnicmp(head.c_str() + p + 2, "cookie:", 7) == 0) cookie = head.substr(p + 9, head.find("\r\n", p + 2) - p - 9);
    }

    // --phone: anyone but this PC needs the one-time code from the setup QR (?t=...), then a cookie carries it.
    std::string set_cookie;
    sockaddr_in peer{};
    socklen_t pl = sizeof(peer);
    getpeername(s, (sockaddr*)&peer, &pl);
    if (peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
        const std::string& tok = g_sim_lan_token;
        const bool by_query = !tok.empty() && uri.find("t=" + tok) != std::string::npos;
        const bool by_cookie = !tok.empty() && cookie.find("gp=" + tok) != std::string::npos;
        if (!by_query && !by_cookie) {
            reply_plain(s, "403 Forbidden");
            closesocket(s);
            return;
        }
        if (by_query) set_cookie = "Set-Cookie: gp=" + tok + "; Path=/; HttpOnly; SameSite=Strict\r\n";
    }

    Session sess{s, buf.substr(hdr_end + 4)};
    sess.headers = set_cookie;
    sess.req_head = head;
    httpd_req_t req{};
    req.handle = srv;
    req.method = method == "GET" ? HTTP_GET : method == "POST" ? HTTP_POST : 0;
    strncpy(req.uri, uri.c_str(), sizeof(req.uri) - 1);
    req.content_len = content_len;
    req.sess = &sess;

    const size_t upto = uri.find('?') == std::string::npos ? uri.size() : uri.find('?');
    const httpd_uri_t* hit = nullptr;
    for (const httpd_uri_t& r : srv->routes) {
        if ((int)r.method != req.method) continue;
        bool m = srv->cfg.uri_match_fn ? srv->cfg.uri_match_fn(r.uri, req.uri, upto)
                                       : strlen(r.uri) == upto && !strncmp(r.uri, req.uri, upto);
        if (m) {
            hit = &r;
            break;
        }
    }
    if (!hit) {
        reply_plain(s, "404 Not Found");
    } else {
        req.user_ctx = hit->user_ctx;
        if (hit->handler(&req) != ESP_OK && !sess.sent) reply_plain(s, "500 Internal Server Error");
    }
    shutdown(s, SD_SEND);
    closesocket(s);
}

void accept_loop(Server* srv) {
    while (true) {
#ifdef _WIN32
        SOCKET c = accept(srv->sock, nullptr, nullptr);
#else
        SOCKET c = accept4(srv->sock, nullptr, nullptr, SOCK_CLOEXEC);  // not inherited by a restarted simulator
#endif
        if (c == INVALID_SOCKET) continue;
        std::thread(serve, srv, c).detach();
    }
}

}  // namespace

extern "C" {

bool httpd_uri_match_wildcard(const char* tpl, const char* uri, size_t len) {
    const size_t tl = strlen(tpl);
    if (tl && tpl[tl - 1] == '*') return len >= tl - 1 && !strncmp(tpl, uri, tl - 1);
    if (tl && tpl[tl - 1] == '?') return (len == tl - 1 || len == tl) && !strncmp(tpl, uri, tl - 1);
    return tl == len && !strncmp(tpl, uri, len);
}

esp_err_t httpd_start(httpd_handle_t* handle, const httpd_config_t* config) {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    auto* srv = new Server{*config};
#ifdef _WIN32
    srv->sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
    srv->sock = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(config->server_port);
    // Local browser only, unless --phone (then requests from other machines need the one-time code, see serve()).
    a.sin_addr.s_addr = htonl(g_sim_lan_token.empty() ? INADDR_LOOPBACK : INADDR_ANY);
#ifdef _WIN32
    BOOL excl = TRUE;
    setsockopt(srv->sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof(excl));
#else
    int reuse = 1;  // rebind over TIME_WAIT after a simulated reboot (a live listener still blocks the port)
    setsockopt(srv->sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif
    // After a simulated reboot the old process may still hold the port for a moment.
    bool bound = false;
    for (int i = 0; i < 20 && srv->sock != INVALID_SOCKET && !(bound = bind(srv->sock, (sockaddr*)&a, sizeof(a)) == 0); i++) Sleep(250);
    if (!bound || listen(srv->sock, 8) != 0) {
        ESP_LOGE(TAG, "cannot listen on port %u (in use?)", (unsigned)config->server_port);
        if (srv->sock != INVALID_SOCKET) closesocket(srv->sock);
        delete srv;
        return ESP_FAIL;
    }
    std::thread(accept_loop, srv).detach();
    *handle = srv;
    return ESP_OK;
}

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t* h) {
    static_cast<Server*>(handle)->routes.push_back(*h);
    return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t* r, const char* type) {
    static_cast<Session*>(r->sess)->type = type;
    return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t* r, const char* field, const char* value) {
    static_cast<Session*>(r->sess)->headers += std::string(field) + ": " + value + "\r\n";
    return ESP_OK;
}

esp_err_t httpd_resp_set_status(httpd_req_t* r, const char* status) {
    static_cast<Session*>(r->sess)->status = status;
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t* r, const char* buf, ssize_t len) {
    auto* s = static_cast<Session*>(r->sess);
    if (len < 0) len = buf ? (ssize_t)strlen(buf) : 0;
    std::string out = "HTTP/1.1 " + s->status + "\r\nContent-Type: " + s->type +
                      "\r\nContent-Length: " + std::to_string(len) + "\r\n" + s->headers + "Connection: close\r\n\r\n";
    s->sent = true;
    if (!send_all(s->sock, out.data(), out.size())) return ESP_FAIL;
    return len && !send_all(s->sock, buf, (size_t)len) ? ESP_FAIL : ESP_OK;
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t* r, const char* field, char* val, size_t val_size) {
    const std::string& h = static_cast<Session*>(r->sess)->req_head;
    const size_t fl = strlen(field);
    for (size_t p = h.find("\r\n"); p != std::string::npos; p = h.find("\r\n", p + 2)) {
        const char* line = h.c_str() + p + 2;
        if (_strnicmp(line, field, fl) != 0 || line[fl] != ':') continue;
        size_t b = p + 2 + fl + 1;
        while (b < h.size() && h[b] == ' ') b++;
        const size_t e = std::min(h.find("\r\n", b), h.size());
        const std::string v = h.substr(b, e - b);
        if (!val || !val_size) return ESP_ERR_HTTPD_RESULT_TRUNC;
        strncpy(val, v.c_str(), val_size - 1);
        val[val_size - 1] = 0;
        return v.size() >= val_size ? ESP_ERR_HTTPD_RESULT_TRUNC : ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

int httpd_req_recv(httpd_req_t* r, char* buf, size_t len) {
    auto* s = static_cast<Session*>(r->sess);
    if (!s->pending.empty()) {
        size_t n = std::min(len, s->pending.size());
        memcpy(buf, s->pending.data(), n);
        s->pending.erase(0, n);
        return (int)n;
    }
    int n = recv(s->sock, buf, (int)len, 0);
#ifdef _WIN32
    if (n < 0 && WSAGetLastError() == WSAETIMEDOUT) return HTTPD_SOCK_ERR_TIMEOUT;
#else
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return HTTPD_SOCK_ERR_TIMEOUT;
#endif
    return n < 0 ? HTTPD_SOCK_ERR_FAIL : n;
}

}  // extern "C"
