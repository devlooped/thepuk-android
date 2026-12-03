#pragma once
// Desktop stand-in for ESP-IDF's esp_http_server: the subset the setup portal uses,
// served over Winsock on localhost (see sim_httpd.cpp).
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void* httpd_handle_t;
typedef enum { HTTP_GET = 1, HTTP_POST = 3 } httpd_method_t;

typedef struct httpd_req {
    httpd_handle_t handle;
    int method;
    char uri[512];
    size_t content_len;
    void* user_ctx;
    void* sess;  // simulator connection state
} httpd_req_t;

typedef bool (*httpd_uri_match_func_t)(const char* reference_uri, const char* uri_to_match, size_t match_upto);
bool httpd_uri_match_wildcard(const char* reference_uri, const char* uri_to_match, size_t match_upto);

typedef struct {
    uint16_t server_port;
    uint32_t stack_size;
    uint32_t task_caps;
    uint16_t max_open_sockets;
    uint16_t max_uri_handlers;
    bool lru_purge_enable;
    httpd_uri_match_func_t uri_match_fn;
} httpd_config_t;

#define HTTPD_DEFAULT_CONFIG() {80, 4096, 0, 7, 8, false, NULL}

typedef struct {
    const char* uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t* r);
    void* user_ctx;
} httpd_uri_t;

#define HTTPD_SOCK_ERR_FAIL -1
#define HTTPD_SOCK_ERR_TIMEOUT -3
#define ESP_ERR_HTTPD_RESULT_TRUNC 0xb004

esp_err_t httpd_start(httpd_handle_t* handle, const httpd_config_t* config);
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t* uri_handler);
esp_err_t httpd_resp_set_type(httpd_req_t* r, const char* type);
esp_err_t httpd_resp_set_hdr(httpd_req_t* r, const char* field, const char* value);
esp_err_t httpd_resp_set_status(httpd_req_t* r, const char* status);
esp_err_t httpd_resp_send(httpd_req_t* r, const char* buf, ssize_t buf_len);
int httpd_req_recv(httpd_req_t* r, char* buf, size_t buf_len);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t* r, const char* field, char* val, size_t val_size);

#ifdef __cplusplus
}
#endif
