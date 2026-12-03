// Built instead of wakeword.cpp when there is no wake word model (WAKEWORD_MANIFEST not found): the mic chunks go
// nowhere.
#include <stdint.h>
#include "frame.h"

void wakeword_feed(const int16_t*, int) {}
