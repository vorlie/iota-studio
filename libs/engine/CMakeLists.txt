# Copyright (C) 2026 Vorlie
# This file is part of Iota Studio.
#
# Iota Studio is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# Iota Studio is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
#
# See the LICENSE file for the full license text.
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(iota_engine STATIC
  src/layout.cpp
  src/font_atlas.cpp
  src/particle_system.cpp
  src/particle_form.cpp
  src/shake_eval.cpp
  src/twitch_eval.cpp
  src/builtin_shader_library.cpp
  src/shader_params.cpp
  src/scene_renderer.cpp
)

target_include_directories(iota_engine
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(iota_engine
  PUBLIC
    iota_core
    iota_model
    iota_dsp
    iota_audio
    iota_rhi
  PRIVATE
    stb_hdr
)

if(WIN32)
  target_link_libraries(iota_engine PRIVATE dwrite)
elseif(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND NOT ANDROID)
  find_package(Freetype QUIET)
  find_package(Fontconfig QUIET)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(IOTA_HARFBUZZ QUIET IMPORTED_TARGET harfbuzz)
  endif()
  if(Freetype_FOUND AND Fontconfig_FOUND AND TARGET PkgConfig::IOTA_HARFBUZZ)
    target_compile_definitions(iota_engine PRIVATE IOTA_HAS_FREETYPE_HARFBUZZ=1)
    target_link_libraries(iota_engine PRIVATE
      Freetype::Freetype
      Fontconfig::Fontconfig
      PkgConfig::IOTA_HARFBUZZ
    )
    message(STATUS "Typography backend: FreeType + HarfBuzz + Fontconfig")
  else()
  message(STATUS "FreeType/HarfBuzz/Fontconfig not all found; iota_engine using fallback text atlas")
  endif()
endif()

set(IOTA_FFMPEG_RUNTIME_DLLS "" CACHE INTERNAL "Runtime FFmpeg shared DLLs to copy next to Windows executables")
set(_iota_libav_enabled FALSE)
if(IOTA_ENABLE_LIBAV AND NOT EMSCRIPTEN AND NOT ANDROID)
  if(WIN32 AND IOTA_FFMPEG_DEV_DIR AND EXISTS "${IOTA_FFMPEG_DEV_DIR}/include/libavformat/avformat.h")
    find_library(_AVFORMAT_LIB NAMES avformat avformat.dll.a PATHS "${IOTA_FFMPEG_DEV_DIR}/lib" NO_DEFAULT_PATH)
    find_library(_AVCODEC_LIB NAMES avcodec avcodec.dll.a PATHS "${IOTA_FFMPEG_DEV_DIR}/lib" NO_DEFAULT_PATH)
    find_library(_AVUTIL_LIB NAMES avutil avutil.dll.a PATHS "${IOTA_FFMPEG_DEV_DIR}/lib" NO_DEFAULT_PATH)
    find_library(_SWSCALE_LIB NAMES swscale swscale.dll.a PATHS "${IOTA_FFMPEG_DEV_DIR}/lib" NO_DEFAULT_PATH)
    if(_AVFORMAT_LIB AND _AVCODEC_LIB AND _AVUTIL_LIB AND _SWSCALE_LIB)
      target_sources(iota_engine PRIVATE src/video_decoder_libav.cpp)
      target_include_directories(iota_engine SYSTEM PRIVATE "${IOTA_FFMPEG_DEV_DIR}/include")
      target_link_libraries(iota_engine PRIVATE "${_AVFORMAT_LIB}" "${_AVCODEC_LIB}" "${_AVUTIL_LIB}" "${_SWSCALE_LIB}")
      target_compile_definitions(iota_engine PUBLIC IOTA_HAS_LIBAV=1)
      file(GLOB _iota_ffmpeg_dlls
        "${IOTA_FFMPEG_DEV_DIR}/bin/avcodec*.dll"
        "${IOTA_FFMPEG_DEV_DIR}/bin/avformat*.dll"
        "${IOTA_FFMPEG_DEV_DIR}/bin/avutil*.dll"
        "${IOTA_FFMPEG_DEV_DIR}/bin/swscale*.dll"
        "${IOTA_FFMPEG_DEV_DIR}/bin/swresample*.dll"
      )
      set(IOTA_FFMPEG_RUNTIME_DLLS "${_iota_ffmpeg_dlls}" CACHE INTERNAL "Runtime FFmpeg shared DLLs to copy next to Windows executables")
      set(_iota_libav_enabled TRUE)
      message(STATUS "Video layer decoder: FFmpeg libav* enabled (${IOTA_FFMPEG_DEV_DIR})")
    endif()
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(IOTA_LIBAV QUIET IMPORTED_TARGET libavformat libavcodec libavutil libswscale)
      if(TARGET PkgConfig::IOTA_LIBAV)
        target_sources(iota_engine PRIVATE src/video_decoder_libav.cpp)
        target_link_libraries(iota_engine PRIVATE PkgConfig::IOTA_LIBAV)
        target_compile_definitions(iota_engine PUBLIC IOTA_HAS_LIBAV=1)
        set(_iota_libav_enabled TRUE)
        message(STATUS "Video layer decoder: FFmpeg libav* enabled (pkg-config)")
      endif()
    endif()
  endif()
endif()

if(NOT _iota_libav_enabled)
  target_sources(iota_engine PRIVATE src/video_decoder_stub.cpp)
  target_compile_definitions(iota_engine PUBLIC IOTA_HAS_LIBAV=0)
  message(STATUS "Video layer decoder: stub mode (FFmpeg libav* disabled or not found)")
endif()

iota_configure_target(iota_engine)
