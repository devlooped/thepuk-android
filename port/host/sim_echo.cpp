// Host echo canceller no-op stubs for firmware/main/audio.cpp (the ESP32 uses esp-sr in echo.cpp).
#include "echo.h"

namespace echo {

bool init() { return false; }
void process(const int16_t*, const int16_t*, size_t, float, std::vector<int16_t>*) {}
void reset() {}
void pause() {}
void resume() {}
bool paused() { return false; }
bool locked() { return false; }
float taken_out_db() { return 0.0f; }

}  // namespace echo
