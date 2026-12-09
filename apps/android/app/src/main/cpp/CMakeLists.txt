cmake_minimum_required(VERSION 3.24)
project(IotaAndroid LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Reuse the top-level Iota Studio C++ libraries (core, model, preset_io, dsp, audio, rhi_webgl2, engine).
get_filename_component(IOTA_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../../../.." ABSOLUTE)
add_subdirectory("${IOTA_ROOT_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/iota_root")

add_library(iota_android SHARED
  iota_jni.cpp
)

target_link_libraries(iota_android
  PRIVATE
    iota_engine
    iota_rhi_webgl2
    iota_preset_io
    iota_audio
    iota_model
    iota_core
    nlohmann_json::nlohmann_json
    android
    EGL
    GLESv3
    log
)

# Android 15+ (and Android 17) 16 KB ELF page alignment compatibility.
target_link_options(iota_android PRIVATE "-Wl,-z,max-page-size=16384")
