// The wake word models built into the library: wakeword_model_<i> to wakeword_model_<i>_end, one per line of
// wakeword_models.inc (made by CMakeLists.txt from the manifests).
#define WAKEWORD_MODEL(i, file, name, key, cutoff, window, arena) \
    .section .rodata.wakeword_model_##i, "a" ; \
    .balign 16 ; \
    .global wakeword_model_##i ; \
wakeword_model_##i: ; \
    .incbin file ; \
    .global wakeword_model_##i##_end ; \
wakeword_model_##i##_end: ; \
    .byte 0
#include "wakeword_models.inc"
