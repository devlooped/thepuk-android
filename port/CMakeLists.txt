cmake_minimum_required(VERSION 3.22)
project(thepuk_android C CXX ASM)

# libthepuk.so for Android: thepuk's shared code (thepuk_core: the firmware's app, screen, Grok Bot client and voice
# calls on ESP-IDF/FreeRTOS shims) with Android's own layers: LVGL draws into a buffer that the app copies into a
# Bitmap, touches come from Kotlin, audio goes through AAudio, and Wi-Fi is Android's. HTTPS and WebSockets use the
# desktop simulator's clients (host/linux: curl and OpenSSL), on BoringSSL. Built by build.ps1, which first builds
# BoringSSL and curl and passes their paths (OPENSSL_*, CURL_DIR).
#
# THEPUK_CORE is where thepuk's code comes from: the core (../core, devlooped/thepuk, Grok Bot only), built with
# cmake/thepuk_core.cmake and ext_android.cpp; or a checkout of a project that embeds the core and has its own
# cmake/thepuk_core.cmake (such as puk.bot, with more assistants), whose recipe and extension hooks are used instead.

set(THEPUK_CORE "${CMAKE_CURRENT_SOURCE_DIR}/../core" CACHE PATH "thepuk's code: the core, or a project with cmake/thepuk_core.cmake")
set(THEPUK_DEVICE_NOUN "device" CACHE STRING "What the settings page calls the device (for \"puk\")")
get_filename_component(THEPUK_CORE "${THEPUK_CORE}" ABSOLUTE)
add_compile_options(-ffunction-sections -fdata-sections)  # before the core too: --gc-sections drops what's unused
if(EXISTS "${THEPUK_CORE}/cmake/thepuk_core.cmake")
    set(THEPUK_ROOT "${THEPUK_CORE}")
    include("${THEPUK_CORE}/cmake/thepuk_core.cmake")
    set(THEPUK_EXT_SOURCES "")  # the project's own extension hooks are in its thepuk_core
else()
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/thepuk_core.cmake")
    set(THEPUK_EXT_SOURCES ext_android.cpp)
endif()
# thepuk hosted in this app: no Wi-Fi, volume, brightness or firmware of its own, press and hold opens the settings
# page.
target_compile_definitions(thepuk_core PUBLIC THEPUK_HOSTED "THEPUK_DEVICE_NOUN=\"${THEPUK_DEVICE_NOUN}\"")

# --- TLS and HTTP (build.ps1 builds them) -----------------------------------------------------------------------
set(OPENSSL_USE_STATIC_LIBS ON)
find_package(OpenSSL REQUIRED)
find_package(CURL REQUIRED CONFIG)
# curl's package adds -lstdc++ (BoringSSL is C++), which on the NDK means libc++_shared.so: the static C++ runtime
# (ANDROID_STL=c++_static) is already linked in, and one .so is all the host should have to ship.
get_target_property(_curl CURL::libcurl ALIASED_TARGET)
if(NOT _curl)
    set(_curl CURL::libcurl)
endif()
get_target_property(_curl_libs ${_curl} INTERFACE_LINK_LIBRARIES)
list(FILTER _curl_libs EXCLUDE REGEX "stdc\\+\\+")
set_target_properties(${_curl} PROPERTIES INTERFACE_LINK_LIBRARIES "${_curl_libs}")

# --- Wake word (wakeword.cpp): TensorFlow Lite Micro and its audio microfrontend, from third_party/tflm --------
# A microWakeWord model and its manifest (JSON). Without one, wakeword_off.cpp: no wake word.
set(WAKEWORD_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/wakeword/che_puk.json" CACHE FILEPATH "The wake word's manifest")
set(TFLM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/tflm" CACHE PATH "TensorFlow Lite Micro sources")
set(WAKEWORD_SOURCES wakeword_off.cpp)
file(TO_CMAKE_PATH "${WAKEWORD_MANIFEST}" WAKEWORD_MANIFEST)  # forward slashes: .incbin reads backslashes as escapes
if(EXISTS "${WAKEWORD_MANIFEST}" AND EXISTS "${TFLM_ROOT}/tensorflow/lite/micro/micro_interpreter.h")
    file(READ "${WAKEWORD_MANIFEST}" _ww)
    string(JSON _ww_name GET "${_ww}" wake_word)
    string(JSON _ww_model GET "${_ww}" model)
    string(JSON _ww_cutoff GET "${_ww}" micro probability_cutoff)
    string(JSON _ww_window GET "${_ww}" micro sliding_window_size)
    string(JSON _ww_step GET "${_ww}" micro feature_step_size)
    string(JSON _ww_arena GET "${_ww}" micro tensor_arena_size)
    get_filename_component(_ww_dir "${WAKEWORD_MANIFEST}" DIRECTORY)
    set(_ww_file "${_ww_dir}/${_ww_model}")
    message(STATUS "wake word \"${_ww_name}\": ${_ww_file}, cutoff ${_ww_cutoff} over ${_ww_window}")

    file(GLOB_RECURSE _tflm_src "${TFLM_ROOT}/tensorflow/*.cc" "${TFLM_ROOT}/tensorflow/*.c")
    list(FILTER _tflm_src EXCLUDE REGEX "/microfrontend/|/micro/debug_log\.cc$")
    add_library(tflm STATIC ${_tflm_src})
    target_include_directories(tflm PUBLIC "${TFLM_ROOT}" "${TFLM_ROOT}/third_party/flatbuffers/include"
        "${TFLM_ROOT}/third_party/gemmlowp" "${TFLM_ROOT}/third_party/ruy")
    target_compile_definitions(tflm PUBLIC TF_LITE_STATIC_MEMORY TFLM_REMOVE_VIRTUAL_DELETE TF_LITE_DISABLE_X86_NEON
        FLATBUFFERS_LOCALE_INDEPENDENT=0 TF_LITE_STRIP_ERROR_STRINGS NDEBUG)
    target_compile_options(tflm PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti -fno-exceptions> -O2 -w)
    # The microfrontend's FFT is kissfft in 16-bit fixed point (as TensorFlow builds it); nothing else uses kissfft.
    file(GLOB _mf_src "${TFLM_ROOT}/tensorflow/lite/experimental/microfrontend/lib/*.c"
        "${TFLM_ROOT}/tensorflow/lite/experimental/microfrontend/lib/*.cc")
    add_library(microfrontend STATIC ${_mf_src} "${TFLM_ROOT}/third_party/kissfft/kiss_fft.c"
        "${TFLM_ROOT}/third_party/kissfft/kiss_fftr.c")
    target_include_directories(microfrontend PUBLIC "${TFLM_ROOT}" PRIVATE "${TFLM_ROOT}/third_party/kissfft")
    target_compile_definitions(microfrontend PRIVATE FIXED_POINT=16)
    target_compile_options(microfrontend PRIVATE -O2 -w)

    set(WAKEWORD_SOURCES wakeword.cpp wakeword_model.S)
    set_source_files_properties(wakeword_model.S PROPERTIES
        COMPILE_DEFINITIONS "WAKEWORD_MODEL_FILE=\"${_ww_file}\""
        OBJECT_DEPENDS "${_ww_file}")
    set(WAKEWORD_DEFS "WAKEWORD_NAME=\"${_ww_name}\"" WAKEWORD_CUTOFF=${_ww_cutoff}f
        WAKEWORD_WINDOW=${_ww_window} WAKEWORD_STEP_MS=${_ww_step} WAKEWORD_ARENA=${_ww_arena})
    set(WAKEWORD_LIBS tflm microfrontend)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${WAKEWORD_MANIFEST}")
else()
    message(STATUS "no wake word (no ${WAKEWORD_MANIFEST})")
endif()

# --- libthepuk.so ---------------------------------------------------------------------------------------------
add_library(thepuk SHARED
    ${THEPUK_SIM}/linux/sim_httpc_curl.cpp
    ${THEPUK_SIM}/linux/sim_ws_openssl.cpp
    thepuk_android.cpp
    board_android.cpp
    audio_aaudio.cpp
    net_android.cpp
    ${THEPUK_EXT_SOURCES}
    ${WAKEWORD_SOURCES}
)
target_compile_definitions(thepuk PRIVATE ${WAKEWORD_DEFS})
target_include_directories(thepuk PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(thepuk PRIVATE thepuk_core ${WAKEWORD_LIBS} CURL::libcurl OpenSSL::SSL OpenSSL::Crypto
    log android jnigraphics aaudio)
# Only the JNI entry points are exported; everything else (LVGL, curl, BoringSSL, WebRTC) stays inside.
target_link_options(thepuk PRIVATE -Wl,--gc-sections -Wl,--exclude-libs,ALL
    "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
set_target_properties(thepuk PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    target_link_options(thepuk PRIVATE -s)
endif()
