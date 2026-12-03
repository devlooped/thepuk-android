// Host picture storage for firmware/main/ui/photos.cpp (the ESP32 mounts SPIFFS in photos_store_esp.cpp).
#include <stddef.h>
#include <filesystem>
#include <string>

namespace photos {

bool open_storage(const std::string& dir, std::string* out_dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return false;
    *out_dir = dir;
    return true;
}

// A factory reset: the pictures' folder goes, as the puck erases its partition.
void erase_storage(const std::string& dir) {
    std::error_code ec;
    if (!dir.empty()) std::filesystem::remove_all(dir, ec);
}

bool storage_has_room(size_t) { return true; }

}  // namespace photos
