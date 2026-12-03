// Host peer address stub for firmware/main/portal.cpp (the ESP32 reads the lwIP socket in portal_peer_esp.cpp).
#include <string>
#include "portal.h"

namespace portal {

std::string peer_address(httpd_req_t*) { return "?"; }

}  // namespace portal
