// Copyright (C) 2026 Vorlie
// This file is part of Iota Studio.
//
// Iota Studio is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// Iota Studio is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
//
// See the LICENSE file for the full license text.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <android/log.h>
#include <GLES3/gl3.h>
#include <jni.h>

#include "iota/audio/audio_decoder.hpp"
#include "iota/audio/audio_engine.hpp"
#include "iota/engine/scene_renderer.hpp"
#include "iota/model/scene.hpp"
#include "iota/preset_io/preset_io.hpp"
#include "iota/rhi/webgl2_device.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace {

constexpr const char* kLogTag = "IotaAndroid";
#define IOTA_LOGI(...) __android_log_print(ANDROID_LOG_INFO, kLogTag, __VA_ARGS__)
#define IOTA_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, kLogTag, __VA_ARGS__)

constexpr const char* kPresentVert = R"(#version 450 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aCol;
layout(location = 2) in vec2 aUv;

uniform vec2 u_scale;

out vec2 vUv;

void main() {
  vUv = aUv;
  gl_Position = vec4(aPos.xy * u_scale, 0.0, 1.0);
}
)";

constexpr const char* kPresentFrag = R"(#version 450 core
precision highp float;

in vec2 vUv;
uniform sampler2D u_tex;

out vec4 fragColor;

void main() {
  fragColor = texture(u_tex, vUv);
}
)";

struct AndroidEngineState {
  std::mutex mutex;

  std::unique_ptr<iota::rhi::WebGl2RenderDevice> device;
  std::unique_ptr<iota::engine::SceneRenderer> renderer;
  std::unique_ptr<iota::audio::AudioEngine> audio;
  iota::rhi::ShaderHandle presentShader{};

  iota::model::Project project = iota::model::createStarterProject();
  bool glReady = false;
  bool pendingProjectReset = false;
  bool playing = true;

  int surfaceWidth = 1280;
  int surfaceHeight = 720;
  int renderWidth = 1280;
  int renderHeight = 720;

  std::chrono::steady_clock::time_point lastFrameTime{};
  bool hasLastFrameTime = false;
  double totalTimeSec = 0.0;
  double fallbackPlayTimeSec = 0.0;
  float smoothedFps = 60.0f;
  std::string gpuSummary;
};

AndroidEngineState gState;

void computeRenderResolution(const iota::model::Project& project,
                             int surfW,
                             int surfH,
                             int& outRenderW,
                             int& outRenderH,
                             float& outScaleX,
                             float& outScaleY) {
  const int mainIdx = iota::model::resolveMainCompositionIndex(project);
  int projW = iota::model::effectiveCompositionWidth(project, mainIdx);
  int projH = iota::model::effectiveCompositionHeight(project, mainIdx);
  if (projW <= 0 || projH <= 0) {
    projW = 1920;
    projH = 1080;
  }

  const float projAspect = static_cast<float>(projW) / static_cast<float>(projH);
  const float surfAspect =
      (surfW > 0 && surfH > 0) ? (static_cast<float>(surfW) / static_cast<float>(surfH)) : projAspect;

  // Letterbox/pillarbox scale for the fullscreen quad on the physical GLSurfaceView.
  if (surfAspect > projAspect) {
    outScaleX = projAspect / surfAspect;
    outScaleY = 1.0f;
  } else {
    outScaleX = 1.0f;
    outScaleY = surfAspect / projAspect;
  }

  // Cap internal render resolution at 1280px on the longest edge for smooth mobile playback.
  constexpr int kMaxRenderEdge = 1280;
  int targetW = std::min(std::max(surfW, 320), kMaxRenderEdge);
  int targetH = std::min(std::max(surfH, 320), kMaxRenderEdge);
  if (projAspect >= 1.0f) {
    outRenderW = std::max(320, std::min(targetW, kMaxRenderEdge));
    outRenderH = std::max(180, static_cast<int>(std::lround(static_cast<float>(outRenderW) / projAspect)));
  } else {
    outRenderH = std::max(320, std::min(targetH, kMaxRenderEdge));
    outRenderW = std::max(180, static_cast<int>(std::lround(static_cast<float>(outRenderH) * projAspect)));
  }
  // Keep even dimensions.
  outRenderW = (outRenderW + 1) & ~1;
  outRenderH = (outRenderH + 1) & ~1;
}

void ensureAudioInitializedLocked() {
  if (!gState.audio) {
    gState.audio = std::make_unique<iota::audio::AudioEngine>();
    // Seed with a looping synthetic bass pulse so audio-reactive presets respond immediately.
    auto track = iota::audio::createSyntheticSineTrack(
        65.0f, 16.0, 44100, 0.45f, "65 Hz Synth Pulse");
    // Modulate amplitude with a 128 BPM kick envelope so bars/beat detectors react visibly.
    const double sr = static_cast<double>(track.sampleRate);
    for (size_t i = 0; i < track.monoPcm.size(); ++i) {
      const double t = static_cast<double>(i) / sr;
      const double beatPhase = std::fmod(t * (128.0 / 60.0), 1.0);
      const float env = static_cast<float>(std::exp(-beatPhase * 5.5));
      const float harmonic = 0.25f * std::sin(static_cast<float>(t * 2.0 * 3.14159265 * 220.0));
      const float s = (track.monoPcm[i] + harmonic) * (0.2f + 0.8f * env);
      track.monoPcm[i] = s;
      if (i * 2 + 1 < track.interleavedPcm.size()) {
        track.interleavedPcm[i * 2] = s;
        track.interleavedPcm[i * 2 + 1] = s;
      }
    }
    std::string audioErr;
    if (gState.audio->loadTrack(std::move(track), &audioErr)) {
      gState.audio->setVolume(0.0f);  // Muted by default for the synthetic placeholder tone
      gState.audio->play();
    } else {
      IOTA_LOGE("Failed to load synthetic audio track: %s", audioErr.c_str());
    }
  }
}

void shutdownGlLocked() {
  if (gState.device && static_cast<bool>(gState.presentShader)) {
    gState.device->destroyShader(gState.presentShader);
    gState.presentShader = {};
  }
  if (gState.renderer) {
    gState.renderer->shutdown();
    gState.renderer.reset();
  }
  if (gState.device) {
    gState.device->shutdown();
    gState.device.reset();
  }
  gState.glReady = false;
}

}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeInit(JNIEnv* /*env*/, jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(gState.mutex);

  // Re-creating EGL surface (e.g. app resume) requires tearing down stale GL handles first.
  shutdownGlLocked();
  ensureAudioInitializedLocked();

  gState.device = std::make_unique<iota::rhi::WebGl2RenderDevice>();
  std::string err;
  if (!gState.device->initialize(&err)) {
    IOTA_LOGE("WebGl2RenderDevice::initialize failed: %s", err.c_str());
    shutdownGlLocked();
    return JNI_FALSE;
  }

  const auto info = gState.device->gpuDeviceInfo();
  gState.gpuSummary = info.rendererName + " (" + info.apiVersion + ")";
  IOTA_LOGI("GLES Device ready: %s | vendor=%s",
            gState.gpuSummary.c_str(),
            info.vendorName.c_str());

  gState.presentShader = gState.device->createShader(kPresentVert, kPresentFrag, &err);
  if (!gState.presentShader) {
    IOTA_LOGE("Present shader compilation failed: %s", err.c_str());
    shutdownGlLocked();
    return JNI_FALSE;
  }

  gState.renderer = std::make_unique<iota::engine::SceneRenderer>();
  if (!gState.renderer->initialize(gState.device.get(), &err)) {
    IOTA_LOGE("SceneRenderer::initialize failed: %s", err.c_str());
    shutdownGlLocked();
    return JNI_FALSE;
  }

  gState.glReady = true;
  gState.pendingProjectReset = true;
  gState.hasLastFrameTime = false;
  return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeResize(JNIEnv* /*env*/,
                                                   jobject /*thiz*/,
                                                   jint width,
                                                   jint height) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  gState.surfaceWidth = std::max(1, static_cast<int>(width));
  gState.surfaceHeight = std::max(1, static_cast<int>(height));
  IOTA_LOGI("Surface resized: %dx%d", gState.surfaceWidth, gState.surfaceHeight);
}

JNIEXPORT jfloatArray JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeRenderFrame(JNIEnv* env, jobject /*thiz*/) {
  float telemetry[8] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

  {
    std::lock_guard<std::mutex> lock(gState.mutex);
    if (!gState.glReady || !gState.device || !gState.renderer || !gState.audio) {
      jfloatArray arr = env->NewFloatArray(8);
      if (arr) env->SetFloatArrayRegion(arr, 0, 8, telemetry);
      return arr;
    }

    if (gState.pendingProjectReset) {
      gState.renderer->invalidateLocalAssets();
      gState.renderer->resetSimulation();
      gState.pendingProjectReset = false;
    }

    const auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 60.0f;
    if (gState.hasLastFrameTime) {
      const double elapsed =
          std::chrono::duration<double>(now - gState.lastFrameTime).count();
      dt = static_cast<float>(std::clamp(elapsed, 1.0 / 240.0, 0.1));
      if (elapsed > 1e-5) {
        const float instantFps = static_cast<float>(1.0 / elapsed);
        gState.smoothedFps = gState.smoothedFps * 0.9f + instantFps * 0.1f;
      }
    }
    gState.lastFrameTime = now;
    gState.hasLastFrameTime = true;
    gState.totalTimeSec += dt;

    // Loop audio smoothly if it reaches the end of the track.
    const double dur = gState.audio->durationSeconds();
    double playTime = gState.fallbackPlayTimeSec;
    if (gState.audio->hasTrack() && gState.audio->isAudioDeviceReady()) {
      playTime = gState.audio->currentTimeSeconds();
      if (gState.playing && dur > 0.1 && playTime >= dur - 0.02) {
        gState.audio->seekSeconds(0.0);
        gState.audio->play();
        playTime = 0.0;
      }
      gState.fallbackPlayTimeSec = playTime;
    } else if (gState.playing) {
      gState.fallbackPlayTimeSec += dt;
      if (dur > 0.1 && gState.fallbackPlayTimeSec >= dur) {
        gState.fallbackPlayTimeSec = std::fmod(gState.fallbackPlayTimeSec, dur);
      }
      playTime = gState.fallbackPlayTimeSec;
    }

    int renderW = 1280;
    int renderH = 720;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    computeRenderResolution(gState.project,
                            gState.surfaceWidth,
                            gState.surfaceHeight,
                            renderW,
                            renderH,
                            scaleX,
                            scaleY);
    gState.renderWidth = renderW;
    gState.renderHeight = renderH;

    iota::engine::FrameTiming timing;
    timing.dt = dt;
    timing.totalTimeSec = gState.totalTimeSec;
    timing.playAccumTimeSec = playTime;
    timing.isExporting = false;
    timing.fxaaEnabled = true;
    timing.fpsStat = gState.smoothedFps;

    iota::engine::RenderFrameStats stats;
    gState.device->beginFrame();
    const auto finalRt = gState.renderer->renderFrame(
        gState.project, *gState.audio, timing, renderW, renderH, {}, &stats);

    // Present final offscreen texture onto default FBO 0 (letterboxed/pillarboxed).
    gState.device->bindRenderTarget({}, gState.surfaceWidth, gState.surfaceHeight);
    gState.device->setScissor(false);
    gState.device->setBlendMode(iota::core::BlendMode::Opaque);
    gState.device->clear(0.035f, 0.043f, 0.058f, 1.0f);

    const auto colorTex = gState.device->renderTargetColorTexture(finalRt);
    if (static_cast<bool>(colorTex) && static_cast<bool>(gState.presentShader)) {
      gState.device->useShader(gState.presentShader);
      gState.device->setUniformVec2(gState.presentShader, "u_scale", scaleX, scaleY);
      gState.device->setUniformInt(gState.presentShader, "u_tex", 0);
      gState.device->bindTexture(0, colorTex);
      gState.device->drawFullscreenQuad();
    }
    gState.device->endFrame();

    telemetry[0] = gState.smoothedFps;
    telemetry[1] = static_cast<float>(stats.activeParticles);
    telemetry[2] = static_cast<float>(stats.drawCalls);
    telemetry[3] = static_cast<float>(playTime);
    telemetry[4] = static_cast<float>(dur);
    telemetry[5] = gState.playing ? 1.0f : 0.0f;
    telemetry[6] = static_cast<float>(renderW);
    telemetry[7] = static_cast<float>(renderH);
  }

  jfloatArray arr = env->NewFloatArray(8);
  if (arr) {
    env->SetFloatArrayRegion(arr, 0, 8, telemetry);
  }
  return arr;
}

JNIEXPORT jstring JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeLoadProjectBytes(JNIEnv* env,
                                                             jobject /*thiz*/,
                                                             jbyteArray bytes) {
  if (!bytes) {
    return env->NewStringUTF("Empty project buffer");
  }
  const jsize len = env->GetArrayLength(bytes);
  std::vector<uint8_t> buf(static_cast<size_t>(len));
  env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(buf.data()));

  std::string err;
  auto loaded = iota::preset_io::loadProjectFromMemory(
      std::span<const uint8_t>(buf.data(), buf.size()), &err);
  if (!loaded.has_value()) {
    IOTA_LOGE("loadProjectFromMemory failed: %s", err.c_str());
    return env->NewStringUTF(err.empty() ? "Failed to parse project" : err.c_str());
  }

  {
    std::lock_guard<std::mutex> lock(gState.mutex);
    gState.project = std::move(*loaded);
    gState.pendingProjectReset = true;
  }
  IOTA_LOGI("Loaded project (%zu bytes, %zu compositions)",
            buf.size(),
            gState.project.compositions.size());
  return env->NewStringUTF("");
}

JNIEXPORT jstring JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeLoadAudioFile(JNIEnv* env,
                                                          jobject /*thiz*/,
                                                          jstring path) {
  if (!path) {
    return env->NewStringUTF("Null audio path");
  }
  const char* chars = env->GetStringUTFChars(path, nullptr);
  std::string pathStr = chars ? chars : "";
  env->ReleaseStringUTFChars(path, chars);

  std::lock_guard<std::mutex> lock(gState.mutex);
  ensureAudioInitializedLocked();
  std::string err;
  if (!gState.audio->loadFile(pathStr, &err)) {
    IOTA_LOGE("AudioEngine::loadFile(%s) failed: %s", pathStr.c_str(), err.c_str());
    return env->NewStringUTF(err.empty() ? "Failed to decode audio" : err.c_str());
  }
  gState.audio->setVolume(1.0f);
  gState.audio->seekSeconds(0.0);
  gState.fallbackPlayTimeSec = 0.0;
  if (gState.playing) {
    gState.audio->play();
  }
  IOTA_LOGI("Loaded audio: %s (%.1fs)", pathStr.c_str(), gState.audio->durationSeconds());
  return env->NewStringUTF("");
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetPlaying(JNIEnv* /*env*/,
                                                       jobject /*thiz*/,
                                                       jboolean playing) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  gState.playing = (playing == JNI_TRUE);
  if (gState.audio && gState.audio->hasTrack()) {
    if (gState.playing) {
      gState.audio->play();
    } else {
      gState.audio->pause();
    }
  }
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSeek(JNIEnv* /*env*/,
                                                 jobject /*thiz*/,
                                                 jdouble timeSec) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  const double clamped = std::max(0.0, static_cast<double>(timeSec));
  gState.fallbackPlayTimeSec = clamped;
  if (gState.audio && gState.audio->hasTrack()) {
    gState.audio->seekSeconds(clamped);
  }
}

JNIEXPORT jstring JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeGetGpuInfo(JNIEnv* env, jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  return env->NewStringUTF(gState.gpuSummary.c_str());
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeShutdown(JNIEnv* /*env*/, jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  shutdownGlLocked();
  if (gState.audio) {
    gState.audio->pause();
  }
}

}  // extern "C"
