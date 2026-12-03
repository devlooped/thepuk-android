// ws (text-message WebSocket client) on OpenSSL + POSIX sockets for the Linux simulator, and for hosted builds
// (on any OpenSSL-compatible library, BoringSSL too).
// One I/O thread owns the TLS connection (OpenSSL objects must not be read and written from two threads at once):
// it reads frames and writes whatever send_text() queued, woken through a pipe. TLS uses the system's CA certificates.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "esp_log.h"
#include "ws.h"

static const char* TAG = "ws";

extern std::string g_sim_ca_file;  // sim_httpc_curl.cpp: CA bundle file, empty = the system's default paths

namespace ws {

struct Client {
    int fd = -1;
    int wake[2] = {-1, -1};
    SSL_CTX* ctx = nullptr;
    SSL* ssl = nullptr;
    OnText on_text;
    OnClose on_close;
    OnBinary on_binary;
    bool msg_binary = false;  // the message being reassembled is binary
    std::thread io;
    std::mutex mu;           // out
    std::string out;         // framed bytes waiting to be written
    std::string in;          // bytes read but not yet parsed
    std::atomic<bool> closing{false};
    std::atomic<bool> dead{false};
};

namespace {

uint64_t now_ms() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

std::string b64(const unsigned char* p, size_t n) {
    std::string out(4 * ((n + 2) / 3) + 1, '\0');
    int len = EVP_EncodeBlock((unsigned char*)out.data(), p, (int)n);
    out.resize(len);
    return out;
}

bool parse_url(const std::string& url, bool* tls, std::string* host, std::string* port, std::string* path) {
    size_t p;
    if (url.rfind("wss://", 0) == 0) *tls = true, p = 6;
    else if (url.rfind("ws://", 0) == 0) *tls = false, p = 5;
    else return false;
    size_t slash = url.find('/', p);
    std::string hp = url.substr(p, slash == std::string::npos ? std::string::npos : slash - p);
    *path = slash == std::string::npos ? "/" : url.substr(slash);
    size_t colon = hp.rfind(':');
    if (colon != std::string::npos && hp.find(']') == std::string::npos) {
        *host = hp.substr(0, colon);
        *port = hp.substr(colon + 1);
    } else {
        *host = hp;
        *port = *tls ? "443" : "80";
    }
    return !host->empty();
}

int tcp_connect(const std::string& host, const std::string& port, int timeout_ms) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0) return -1;
    int fd = -1;
    for (addrinfo* a = res; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, a->ai_protocol);
        if (fd < 0) continue;
        int r = connect(fd, a->ai_addr, a->ai_addrlen);
        if (r != 0 && errno == EINPROGRESS) {
            pollfd pf{fd, POLLOUT, 0};
            int err = 0;
            socklen_t el = sizeof(err);
            if (poll(&pf, 1, timeout_ms) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0) r = 0;
        }
        if (r == 0) break;
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    return fd;
}

// Waits until the socket is ready for what the last SSL call asked for. false on timeout.
bool wait_ssl(Client* c, int ret, uint64_t deadline) {
    int e = SSL_get_error(c->ssl, ret);
    short ev = e == SSL_ERROR_WANT_WRITE ? POLLOUT : e == SSL_ERROR_WANT_READ ? POLLIN : 0;
    if (!ev) return false;
    uint64_t now = now_ms();
    if (now >= deadline) return false;
    pollfd pf{c->fd, ev, 0};
    return poll(&pf, 1, (int)(deadline - now)) == 1;
}

// Blocking-style helpers used only during the handshake (before the I/O thread exists).
bool write_all(Client* c, const std::string& s, uint64_t deadline) {
    size_t off = 0;
    while (off < s.size()) {
        int n = c->ssl ? SSL_write(c->ssl, s.data() + off, (int)(s.size() - off)) : (int)::send(c->fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += n;
            continue;
        }
        if (c->ssl) {
            if (!wait_ssl(c, n, deadline)) return false;
        } else {
            if (errno != EAGAIN) return false;
            pollfd pf{c->fd, POLLOUT, 0};
            poll(&pf, 1, 200);
        }
        if (now_ms() >= deadline) return false;
    }
    return true;
}

int read_some(Client* c, char* buf, int len) {
    if (c->ssl) return SSL_read(c->ssl, buf, len);
    int n = (int)::recv(c->fd, buf, len, 0);
    return n;
}

std::string frame(int opcode, const std::string& payload) {
    std::string f;
    f += (char)(0x80 | opcode);
    const size_t n = payload.size();
    if (n < 126) f += (char)(0x80 | n);
    else if (n < 65536) {
        f += (char)(0x80 | 126);
        f += (char)(n >> 8);
        f += (char)(n & 0xFF);
    } else {
        f += (char)(0x80 | 127);
        for (int i = 7; i >= 0; i--) f += (char)((uint64_t)n >> (8 * i) & 0xFF);
    }
    unsigned char mask[4];
    RAND_bytes(mask, 4);
    f.append((const char*)mask, 4);
    for (size_t i = 0; i < n; i++) f += (char)(payload[i] ^ mask[i & 3]);
    return f;
}

void queue(Client* c, const std::string& bytes) {
    {
        std::lock_guard<std::mutex> lk(c->mu);
        c->out += bytes;
    }
    char b = 1;
    (void)!::write(c->wake[1], &b, 1);
}

// Parses complete frames from c->in. Returns false when the connection should end (close frame or protocol error).
bool parse_frames(Client* c, std::string& msg, int* code, std::string* why) {
    for (;;) {
        const std::string& in = c->in;
        if (in.size() < 2) return true;
        const unsigned char b0 = in[0], b1 = in[1];
        const bool fin = b0 & 0x80;
        const int op = b0 & 0x0F;
        const bool masked = b1 & 0x80;
        uint64_t len = b1 & 0x7F;
        size_t hdr = 2;
        if (len == 126) {
            if (in.size() < 4) return true;
            len = ((unsigned char)in[2] << 8) | (unsigned char)in[3];
            hdr = 4;
        } else if (len == 127) {
            if (in.size() < 10) return true;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | (unsigned char)in[2 + i];
            hdr = 10;
        }
        if (masked) hdr += 4;
        if (len > 64 * 1024 * 1024) {
            *why = "frame too large";
            return false;
        }
        if (in.size() < hdr + len) return true;
        std::string payload = in.substr(hdr, (size_t)len);
        if (masked)
            for (size_t i = 0; i < payload.size(); i++) payload[i] ^= in[hdr - 4 + (i & 3)];
        c->in.erase(0, hdr + (size_t)len);
        switch (op) {
            case 0x0:  // continuation
            case 0x1:  // text
            case 0x2:  // binary (on_binary)
                if (op != 0x0) c->msg_binary = op == 0x2;
                msg += payload;
                if (fin) {
                    if (c->closing) {
                    } else if (c->msg_binary) {
                        if (c->on_binary) c->on_binary(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
                    } else if (c->on_text) {
                        c->on_text(std::move(msg));
                    }
                    msg.clear();
                }
                break;
            case 0x8:  // close
                if (payload.size() >= 2) {
                    *code = ((unsigned char)payload[0] << 8) | (unsigned char)payload[1];
                    *why = payload.substr(2);
                }
                queue(c, frame(0x8, payload.substr(0, 2)));
                return false;
            case 0x9:  // ping
                queue(c, frame(0xA, payload));
                break;
            default:   // pong / reserved
                break;
        }
    }
}

void io_loop(Client* c) {
    std::string msg, why = "disconnected";
    int code = 0;
    bool alive = true;
    char buf[16384];
    std::string pending;  // bytes taken from c->out, partly written
    while (alive) {
        // Write what's queued.
        if (pending.empty()) {
            std::lock_guard<std::mutex> lk(c->mu);
            pending.swap(c->out);
        }
        bool want_write = false;
        while (!pending.empty()) {
            int n = c->ssl ? SSL_write(c->ssl, pending.data(), (int)pending.size())
                           : (int)::send(c->fd, pending.data(), pending.size(), MSG_NOSIGNAL);
            if (n > 0) {
                pending.erase(0, n);
                continue;
            }
            int e = c->ssl ? SSL_get_error(c->ssl, n) : (errno == EAGAIN ? SSL_ERROR_WANT_WRITE : SSL_ERROR_SYSCALL);
            if (e == SSL_ERROR_WANT_WRITE || e == SSL_ERROR_WANT_READ) want_write = true;
            else alive = false;
            break;
        }
        if (!alive) break;
        if (c->closing && pending.empty()) break;  // our close frame is out

        // Read what's there.
        for (;;) {
            int n = read_some(c, buf, sizeof buf);
            if (n > 0) {
                c->in.append(buf, n);
                continue;
            }
            int e = c->ssl ? SSL_get_error(c->ssl, n) : (n == 0 ? SSL_ERROR_ZERO_RETURN : errno == EAGAIN ? SSL_ERROR_WANT_READ : SSL_ERROR_SYSCALL);
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) alive = false;
            break;
        }
        if (!parse_frames(c, msg, &code, &why)) {
            // Server closed: flush our close reply briefly, then stop.
            std::lock_guard<std::mutex> lk(c->mu);
            pending += c->out;
            c->out.clear();
            if (c->ssl) SSL_write(c->ssl, pending.data(), (int)pending.size());
            alive = false;
        }
        if (!alive) break;

        pollfd pf[2] = {{c->fd, (short)(POLLIN | (want_write ? POLLOUT : 0)), 0}, {c->wake[0], POLLIN, 0}};
        if (c->ssl && SSL_pending(c->ssl) > 0) continue;
        poll(pf, 2, 1000);
        if (pf[1].revents & POLLIN) {
            char tmp[64];
            while (::read(c->wake[0], tmp, sizeof tmp) > 0) {
            }
        }
    }
    c->dead = true;
    if (!c->closing && c->on_close) c->on_close(code, why);
}

void release(Client* c) {
    if (c->ssl) SSL_free(c->ssl);
    if (c->ctx) SSL_CTX_free(c->ctx);
    if (c->fd >= 0) ::close(c->fd);
    for (int& w : c->wake)
        if (w >= 0) ::close(w);
    c->ssl = nullptr;
    c->ctx = nullptr;
    c->fd = -1;
    c->wake[0] = c->wake[1] = -1;
}

}  // namespace

Client* open(const Options& opt, OnText on_text, OnClose on_close, std::string* err) {
    Client* c = new Client;
    c->on_text = std::move(on_text);
    c->on_close = std::move(on_close);
    c->on_binary = opt.on_binary;
    const uint64_t deadline = now_ms() + (uint64_t)opt.timeout_ms;
    bool tls = false;
    std::string host, port, path;
    do {
        if (!parse_url(opt.url, &tls, &host, &port, &path)) {
            *err = "bad url";
            break;
        }
        if (pipe2(c->wake, O_CLOEXEC | O_NONBLOCK) != 0) {
            *err = "pipe";
            break;
        }
        c->fd = tcp_connect(host, port, opt.timeout_ms);
        if (c->fd < 0) {
            *err = "connect";
            break;
        }
        if (tls) {
            c->ctx = SSL_CTX_new(TLS_client_method());
            if (g_sim_ca_file.empty()) SSL_CTX_set_default_verify_paths(c->ctx);
            else SSL_CTX_load_verify_locations(c->ctx, g_sim_ca_file.c_str(), nullptr);
            SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, nullptr);
            c->ssl = SSL_new(c->ctx);
            SSL_set_fd(c->ssl, c->fd);
            SSL_set_tlsext_host_name(c->ssl, host.c_str());
            SSL_set1_host(c->ssl, host.c_str());
            SSL_set_mode(c->ssl, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
            int r;
            while ((r = SSL_connect(c->ssl)) != 1)
                if (!wait_ssl(c, r, deadline)) break;
            if (r != 1) {
                char e[160];
                ERR_error_string_n(ERR_get_error(), e, sizeof e);
                *err = std::string("tls: ") + e;
                break;
            }
        }
        unsigned char rnd[16];
        RAND_bytes(rnd, sizeof rnd);
        const std::string key = b64(rnd, sizeof rnd);
        std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n" +
                          "Sec-WebSocket-Key: " + key + "\r\nSec-WebSocket-Version: 13\r\n";
        if (!opt.subprotocol.empty()) req += "Sec-WebSocket-Protocol: " + opt.subprotocol + "\r\n";
        for (const auto& h : opt.headers) req += h.first + ": " + h.second + "\r\n";
        req += "\r\n";
        if (!write_all(c, req, deadline)) {
            *err = "handshake (send)";
            break;
        }
        std::string resp;
        size_t end;
        char buf[4096];
        while ((end = resp.find("\r\n\r\n")) == std::string::npos) {
            int n = read_some(c, buf, sizeof buf);
            if (n > 0) {
                resp.append(buf, n);
                if (resp.size() > 64 * 1024) break;
                continue;
            }
            bool again;
            if (c->ssl) {
                again = wait_ssl(c, n, deadline);
            } else {
                pollfd pf{c->fd, POLLIN, 0};
                const uint64_t now = now_ms();
                again = n < 0 && errno == EAGAIN && now < deadline && poll(&pf, 1, (int)(deadline - now)) == 1;
            }
            if (!again) break;
        }
        if (end == std::string::npos) {
            *err = "handshake (no response)";
            break;
        }
        const int status = resp.size() > 12 ? std::atoi(resp.c_str() + 9) : 0;
        if (status != 101) {
            *err = "HTTP " + std::to_string(status);
            break;
        }
        // Sec-WebSocket-Accept = base64(SHA1(key + GUID)).
        const std::string guid = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        unsigned char sha[SHA_DIGEST_LENGTH];
        SHA1((const unsigned char*)guid.data(), guid.size(), sha);
        std::string lower = resp.substr(0, end);
        for (auto& ch : lower) ch = (char)std::tolower((unsigned char)ch);
        if (lower.find("sec-websocket-accept:") == std::string::npos || resp.find(b64(sha, sizeof sha)) == std::string::npos) {
            *err = "handshake (bad accept)";
            break;
        }
        c->in = resp.substr(end + 4);  // frames that came with the response
        c->io = std::thread(io_loop, c);
        return c;
    } while (false);
    ESP_LOGW(TAG, "open %s: %s", opt.url.c_str(), err->c_str());
    release(c);
    delete c;
    return nullptr;
}

bool send_text(Client* c, const std::string& msg) {
    if (!c || c->closing || c->dead) return false;
    queue(c, frame(0x1, msg));
    return true;
}

bool send_binary(Client* c, const void* data, size_t len) {
    if (!c || c->closing || c->dead) return false;
    queue(c, frame(0x2, std::string(static_cast<const char*>(data), len)));
    return true;
}

void close(Client* c, bool graceful) {
    if (!c) return;
    // Not graceful (hanging up fast): drop the socket without the closing handshake, as on the device.
    if (!c->dead && graceful) queue(c, frame(0x8, std::string("\x03\xE8", 2)));  // 1000 normal closure
    c->closing = true;
    char b = 1;
    (void)!::write(c->wake[1], &b, 1);
    if (c->io.joinable()) c->io.join();
    if (c->ssl) SSL_shutdown(c->ssl);
    release(c);
    delete c;
}

}  // namespace ws
