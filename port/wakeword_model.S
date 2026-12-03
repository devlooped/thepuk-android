// The wake word model (WAKEWORD_MODEL_FILE, set by CMakeLists.txt) built into the library.
    .section .rodata.wakeword_model, "a"
    .balign 16
    .global wakeword_model
wakeword_model:
    .incbin WAKEWORD_MODEL_FILE
    .global wakeword_model_end
wakeword_model_end:
    .byte 0
