# thepuk_core from the thepuk core alone (core/, devlooped/thepuk): the firmware's app, screen, Grok Bot client and voice
# calls, built for a host instead of the ESP32, on the thin ESP-IDF/FreeRTOS shims in ../host. One list of the shared
# sources (the core's main/thepuk_sources.cmake and providers/providers.cmake), so a file added to the core reaches
# this build without being named here.
#
# Use: after project(... C CXX ASM), set(THEPUK_CORE <a thepuk checkout>) and include() this file. It defines:
#   lvgl, cjson     LVGL (../host/lv_conf.h) and cJSON, static
#   thepuk_core     an OBJECT library (every object is linked: nothing is dropped as unreferenced)
#   THEPUK_SIM      the host layer's folder (../host): its HTTP and WebSocket clients are in linux/
# The consumer adds its board, audio, network and extension layers (ext.h; ext_default.cpp is left out) and links
# thepuk_core. The log goes to the platform's own through g_sim_log_sink (host/shim/esp_log.h).
#
# The host layer (../host) is the desktop simulator's, from devlooped/puk.bot (MIT), with nothing of its other assistants.

if(NOT EXISTS "${THEPUK_CORE}/main/ext.h" OR NOT EXISTS "${THEPUK_CORE}/main/thepuk_sources.cmake")
    message(FATAL_ERROR "THEPUK_CORE is not a thepuk checkout (main/ext.h): '${THEPUK_CORE}' (git submodule update --init core?)")
endif()
set(THEPUK_OSS "${THEPUK_CORE}")
set(THEPUK_OSS_MAIN "${THEPUK_CORE}/main")
get_filename_component(THEPUK_SIM "${CMAKE_CURRENT_LIST_DIR}/../host" ABSOLUTE)
include("${THEPUK_CORE}/providers/providers.cmake")
thepuk_read_providers()
message(STATUS "thepuk core ${THEPUK_CORE}: ${THEPUK_PROVIDERS_ON}")

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)  # FetchContent_Populate without add_subdirectory: LVGL and cJSON are compiled here
endif()

# --- LVGL: the version the core asks for (core/main/idf_component.yml) ---------------------------------------------
set(LVGL_DIR "" CACHE PATH "LVGL source (empty: download the release)")
if(NOT EXISTS "${LVGL_DIR}/lvgl.h")
    set(_ts "")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
        set(_ts DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    endif()
    FetchContent_Declare(lvgl URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.4.0.tar.gz ${_ts})
    FetchContent_Populate(lvgl)
    set(LVGL_DIR "${lvgl_SOURCE_DIR}")
endif()
file(GLOB_RECURSE LVGL_SRCS "${LVGL_DIR}/src/*.c")
list(FILTER LVGL_SRCS EXCLUDE REGEX "/thorvg/")
add_library(lvgl STATIC ${LVGL_SRCS})
target_include_directories(lvgl PUBLIC "${LVGL_DIR}" "${THEPUK_SIM}")
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE LV_LVGL_H_INCLUDE_SIMPLE)
target_compile_options(lvgl PRIVATE -w)

# --- cJSON: ESP-IDF's copy if there is one, else the release --------------------------------------------------------
set(CJSON_DIR "" CACHE PATH "cJSON source (empty: ESP-IDF's, or download it)")
if(NOT EXISTS "${CJSON_DIR}/cJSON.c" AND DEFINED ENV{IDF_PATH} AND EXISTS "$ENV{IDF_PATH}/components/json/cJSON/cJSON.c")
    set(CJSON_DIR "$ENV{IDF_PATH}/components/json/cJSON")
endif()
if(NOT EXISTS "${CJSON_DIR}/cJSON.c")
    FetchContent_Declare(cjson GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git GIT_TAG v1.7.18 GIT_SHALLOW TRUE)
    FetchContent_Populate(cjson)
    set(CJSON_DIR "${cjson_SOURCE_DIR}")
endif()
add_library(cjson STATIC "${CJSON_DIR}/cJSON.c")
target_include_directories(cjson PUBLIC "${CJSON_DIR}")

# --- thepuk_core ---------------------------------------------------------------------------------------------------
include("${THEPUK_OSS_MAIN}/thepuk_sources.cmake")
# The host supplies these platform layers, its extension hooks and its own entry point.
list(REMOVE_ITEM THEPUK_CORE_SRCS
    "${THEPUK_OSS_MAIN}/board.cpp"
    "${THEPUK_OSS_MAIN}/echo.cpp"
    "${THEPUK_OSS_MAIN}/httpc_esp.cpp"
    "${THEPUK_OSS_MAIN}/main.cpp"
    "${THEPUK_OSS_MAIN}/net.cpp"
    "${THEPUK_OSS_MAIN}/portal_peer_esp.cpp"
    "${THEPUK_OSS_MAIN}/secret_key_esp.cpp"
    "${THEPUK_OSS_MAIN}/ui/photos_store_esp.cpp"
    "${THEPUK_OSS_MAIN}/ws_esp.cpp"
)
file(GLOB THEPUK_SHIM_SRCS "${THEPUK_SIM}/shim/*.cpp")
add_library(thepuk_core OBJECT
    ${THEPUK_CORE_SRCS}
    ${THEPUK_SIM}/sim_echo.cpp
    ${THEPUK_SIM}/sim_photos_store.cpp
    ${THEPUK_SIM}/sim_portal_peer.cpp
    ${THEPUK_SIM}/sim_secret_key.cpp
    ${THEPUK_SHIM_SRCS}
    ${CMAKE_CURRENT_BINARY_DIR}/embed_portal.S
    ${CMAKE_CURRENT_BINARY_DIR}/providers_list.cpp
)
# Shims first, so the ESP-IDF headers they stand in for are theirs.
target_include_directories(thepuk_core PUBLIC "${THEPUK_SIM}/shim" "${THEPUK_SIM}" ${THEPUK_CORE_INC_DIRS})
target_compile_definitions(thepuk_core PUBLIC THEPUK_SIM)
target_compile_options(thepuk_core PUBLIC
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter>)
target_link_libraries(thepuk_core PUBLIC lvgl cjson)

# The assistants in the core (Grok Bot): each provider folder's sources, and the list of them (provider::all()).
foreach(_id ${THEPUK_PROVIDERS_ON})
    thepuk_find_provider_dir("${_id}" _pdir)
    if(_pdir)
        file(GLOB _psrcs CONFIGURE_DEPENDS "${_pdir}/*.c" "${_pdir}/*.cpp")
        target_sources(thepuk_core PRIVATE ${_psrcs})
        target_include_directories(thepuk_core PUBLIC "${_pdir}")
    endif()
endforeach()
thepuk_write_provider_lists("${CMAKE_CURRENT_BINARY_DIR}/providers_list.cpp")

# Secrets at rest (core/main/secret.cpp) are sealed with Mbed TLS's AES-GCM and HMAC, as on the puk.
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
FetchContent_Declare(mbedtls GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git GIT_TAG mbedtls-3.6.8 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(mbedtls)
target_link_libraries(thepuk_core PUBLIC mbedcrypto)

# The settings page (core/main/web/portal.html), embedded as the firmware's EMBED_TXTFILES does (NUL-terminated).
file(TO_CMAKE_PATH "${THEPUK_OSS_MAIN}/web/portal.html" _portal)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/embed_portal.S.tmp" "\
    .section .rodata
    .global _binary_portal_html_start
_binary_portal_html_start:
    .incbin \"${_portal}\"
    .byte 0
    .global _binary_portal_html_end
_binary_portal_html_end:
    .section .note.GNU-stack,\"\",%progbits
")
configure_file("${CMAKE_CURRENT_BINARY_DIR}/embed_portal.S.tmp" "${CMAKE_CURRENT_BINARY_DIR}/embed_portal.S" COPYONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/embed_portal.S" PROPERTIES OBJECT_DEPENDS "${_portal}")
