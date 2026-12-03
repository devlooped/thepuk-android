// NVS emulation: a flat key/value map persisted to a single file on every commit.
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "nvs.h"
#include "nvs_flash.h"

namespace {

enum : uint8_t { T_STR = 1, T_I32 = 2, T_BLOB = 3 };

struct Entry {
    uint8_t type;
    std::string data;
};

std::mutex s_mu;
std::map<std::string, Entry> s_kv;  // "namespace/key"
std::vector<std::string> s_handles;
std::string s_path = "thepuk_sim_nvs.bin";
bool s_ready = false;  // between nvs_flash_init and nvs_flash_erase, as on the puck: nothing opens outside of it

std::string full_key(nvs_handle_t h, const char* key) {
    return (h < s_handles.size() ? s_handles[h] : std::string("?")) + "/" + key;
}

void load_file() {
    s_kv.clear();
    FILE* f = fopen(s_path.c_str(), "rb");
    if (!f) return;
    uint32_t n = 0;
    if (fread(&n, 4, 1, f) == 1) {
        for (uint32_t i = 0; i < n; i++) {
            uint16_t kl = 0;
            uint8_t t = 0;
            uint32_t dl = 0;
            if (fread(&kl, 2, 1, f) != 1) break;
            std::string k(kl, '\0');
            if (kl && fread(k.data(), 1, kl, f) != kl) break;
            if (fread(&t, 1, 1, f) != 1 || fread(&dl, 4, 1, f) != 1) break;
            std::string d(dl, '\0');
            if (dl && fread(d.data(), 1, dl, f) != dl) break;
            s_kv[k] = {t, std::move(d)};
        }
    }
    fclose(f);
}

void save_file() {
    std::string tmp = s_path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return;
    uint32_t n = (uint32_t)s_kv.size();
    fwrite(&n, 4, 1, f);
    for (auto& [k, e] : s_kv) {
        uint16_t kl = (uint16_t)k.size();
        uint32_t dl = (uint32_t)e.data.size();
        fwrite(&kl, 2, 1, f);
        fwrite(k.data(), 1, kl, f);
        fwrite(&e.type, 1, 1, f);
        fwrite(&dl, 4, 1, f);
        fwrite(e.data.data(), 1, dl, f);
    }
    fclose(f);
    remove(s_path.c_str());
    rename(tmp.c_str(), s_path.c_str());
}

esp_err_t get(nvs_handle_t h, const char* key, uint8_t type, const Entry** out) {
    auto it = s_kv.find(full_key(h, key));
    if (it == s_kv.end() || it->second.type != type) return ESP_ERR_NVS_NOT_FOUND;
    *out = &it->second;
    return ESP_OK;
}

}  // namespace

void sim_nvs_set_path(const std::string& path) { s_path = path; }

extern "C" {

esp_err_t nvs_flash_init(void) {
    std::lock_guard<std::mutex> lk(s_mu);
    load_file();
    s_ready = true;
    return ESP_OK;
}

esp_err_t nvs_flash_erase(void) {
    std::lock_guard<std::mutex> lk(s_mu);
    s_kv.clear();
    save_file();
    s_ready = false;
    return ESP_OK;
}

esp_err_t nvs_open(const char* ns, nvs_open_mode_t, nvs_handle_t* out) {
    std::lock_guard<std::mutex> lk(s_mu);
    if (!s_ready) return ESP_ERR_NVS_NOT_INITIALIZED;
    for (size_t i = 0; i < s_handles.size(); i++) {
        if (s_handles[i] == ns) {
            *out = (nvs_handle_t)i;
            return ESP_OK;
        }
    }
    s_handles.push_back(ns);
    *out = (nvs_handle_t)(s_handles.size() - 1);
    return ESP_OK;
}

void nvs_close(nvs_handle_t) {}

esp_err_t nvs_commit(nvs_handle_t) {
    std::lock_guard<std::mutex> lk(s_mu);
    save_file();
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle_t h, const char* key, char* out, size_t* len) {
    std::lock_guard<std::mutex> lk(s_mu);
    const Entry* e;
    if (esp_err_t r = get(h, key, T_STR, &e)) return r;
    size_t need = e->data.size() + 1;
    if (out) {
        if (*len < need) return ESP_ERR_NVS_INVALID_LENGTH;
        memcpy(out, e->data.c_str(), need);
    }
    *len = need;
    return ESP_OK;
}

esp_err_t nvs_get_i32(nvs_handle_t h, const char* key, int32_t* out) {
    std::lock_guard<std::mutex> lk(s_mu);
    const Entry* e;
    if (esp_err_t r = get(h, key, T_I32, &e)) return r;
    memcpy(out, e->data.data(), 4);
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) {
    std::lock_guard<std::mutex> lk(s_mu);
    const Entry* e;
    if (esp_err_t r = get(h, key, T_BLOB, &e)) return r;
    if (out) {
        if (*len < e->data.size()) return ESP_ERR_NVS_INVALID_LENGTH;
        memcpy(out, e->data.data(), e->data.size());
    }
    *len = e->data.size();
    return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t h, const char* key, const char* value) {
    std::lock_guard<std::mutex> lk(s_mu);
    s_kv[full_key(h, key)] = {T_STR, value};
    return ESP_OK;
}

esp_err_t nvs_set_i32(nvs_handle_t h, const char* key, int32_t value) {
    std::lock_guard<std::mutex> lk(s_mu);
    s_kv[full_key(h, key)] = {T_I32, std::string((const char*)&value, 4)};
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* value, size_t len) {
    std::lock_guard<std::mutex> lk(s_mu);
    s_kv[full_key(h, key)] = {T_BLOB, std::string((const char*)value, len)};
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t h, const char* key) {
    std::lock_guard<std::mutex> lk(s_mu);
    return s_kv.erase(full_key(h, key)) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_erase_all(nvs_handle_t h) {
    std::lock_guard<std::mutex> lk(s_mu);
    const std::string prefix = full_key(h, "");
    for (auto it = s_kv.lower_bound(prefix); it != s_kv.end() && it->first.compare(0, prefix.size(), prefix) == 0;)
        it = s_kv.erase(it);
    return ESP_OK;
}

}  // extern "C"

// Key listing: a snapshot of the namespace's entries when the search starts, walked one at a time.
struct nvs_opaque_iterator_t {
    std::vector<nvs_entry_info_t> items;
    size_t at = 0;
};

extern "C" {

esp_err_t nvs_entry_find(const char*, const char* ns, nvs_type_t type, nvs_iterator_t* out) {
    std::lock_guard<std::mutex> lk(s_mu);
    *out = nullptr;
    const std::string prefix = std::string(ns) + "/";
    auto* it = new nvs_opaque_iterator_t();
    for (auto e = s_kv.lower_bound(prefix); e != s_kv.end() && e->first.compare(0, prefix.size(), prefix) == 0; ++e) {
        const nvs_type_t t = e->second.type == T_STR ? NVS_TYPE_STR : e->second.type == T_I32 ? NVS_TYPE_I32 : NVS_TYPE_BLOB;
        if (type != NVS_TYPE_ANY && type != t) continue;
        nvs_entry_info_t info{};
        snprintf(info.namespace_name, sizeof info.namespace_name, "%s", ns);
        snprintf(info.key, sizeof info.key, "%s", e->first.c_str() + prefix.size());
        info.type = t;
        it->items.push_back(info);
    }
    if (it->items.empty()) {
        delete it;
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *out = it;
    return ESP_OK;
}

esp_err_t nvs_entry_next(nvs_iterator_t* iterator) {
    if (!iterator || !*iterator) return ESP_ERR_NVS_NOT_FOUND;
    if (++(*iterator)->at < (*iterator)->items.size()) return ESP_OK;
    delete *iterator;  // as ESP-IDF: at the end the iterator is released and set to NULL
    *iterator = nullptr;
    return ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_entry_info(const nvs_iterator_t iterator, nvs_entry_info_t* out_info) {
    if (!iterator || iterator->at >= iterator->items.size()) return ESP_ERR_NVS_NOT_FOUND;
    *out_info = iterator->items[iterator->at];
    return ESP_OK;
}

void nvs_release_iterator(nvs_iterator_t iterator) { delete iterator; }

}  // extern "C"
