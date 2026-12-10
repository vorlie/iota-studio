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
#include "iota/engine/shader_params.hpp"
#include "iota/model/scene.hpp"
#include "iota/preset_io/preset_io.hpp"
#include "iota/rhi/webgl2_device.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <thread>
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
  int maxRenderEdge = 1280;  // 1280 = 720p, 1920 = 1080p, 0 = Native surface resolution
  int targetFps = 60;        // 0 = uncapped, 30 or 60 = paced to reduce thermal throttling
  bool fxaaEnabled = false;  // Disabled by default on high-PPI mobile screens
  float precompScale = 0.75f;
  bool forceSdrTargets = false;
  int cubemapUpdateInterval = 6;
  int cubemapMaxFaceSize = 256;
  std::string lastLoggedError;

  std::chrono::steady_clock::time_point lastFrameTime{};
  std::chrono::steady_clock::time_point fpsWindowStart{};
  bool hasLastFrameTime = false;
  int fpsWindowFrames = 0;
  double totalTimeSec = 0.0;
  double fallbackPlayTimeSec = 0.0;
  float measuredFps = 0.0f;
  std::string gpuSummary;
};

AndroidEngineState gState;

void computeRenderResolution(const iota::model::Project& project,
                             int surfW,
                             int surfH,
                             int maxEdge,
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

  if (surfAspect > projAspect) {
    outScaleX = projAspect / surfAspect;
    outScaleY = 1.0f;
  } else {
    outScaleX = 1.0f;
    outScaleY = surfAspect / projAspect;
  }

  // Fit inside the physical surface viewport (preserving project aspect), capped by maxEdge when > 0.
  const int fittedW = (surfAspect > projAspect)
                          ? static_cast<int>(std::lround(static_cast<float>(surfH) * projAspect))
                          : surfW;
  const int fittedH = (surfAspect > projAspect)
                          ? surfH
                          : static_cast<int>(std::lround(static_cast<float>(surfW) / projAspect));

  const int cap = (maxEdge > 0) ? maxEdge : std::max(fittedW, fittedH);
  if (projAspect >= 1.0f) {
    outRenderW = std::max(320, std::min(fittedW, cap));
    outRenderH = std::max(180, static_cast<int>(std::lround(static_cast<float>(outRenderW) / projAspect)));
  } else {
    outRenderH = std::max(320, std::min(fittedH, cap));
    outRenderW = std::max(180, static_cast<int>(std::lround(static_cast<float>(outRenderH) * projAspect)));
  }
  outRenderW = (outRenderW + 1) & ~1;
  outRenderH = (outRenderH + 1) & ~1;
}

void ensureAudioInitializedLocked() {
  if (!gState.audio) {
    gState.audio = std::make_unique<iota::audio::AudioEngine>();
    auto track = iota::audio::createSyntheticSineTrack(
        65.0f, 16.0, 44100, 0.45f, "65 Hz Synth Pulse");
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
      gState.audio->setVolume(0.0f);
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

std::string prettifyKey(std::string_view key) {
  std::string raw(key);
  if (raw.rfind("u_", 0) == 0 && raw.size() > 2) {
    raw = raw.substr(2);
  }
  std::string out;
  out.reserve(raw.size() + 8);
  for (size_t i = 0; i < raw.size(); ++i) {
    const char c = raw[i];
    if (c == '_') {
      if (!out.empty() && out.back() != ' ') out.push_back(' ');
      continue;
    }
    if (i > 0 && std::isupper(static_cast<unsigned char>(c)) &&
        std::islower(static_cast<unsigned char>(raw[i - 1]))) {
      out.push_back(' ');
    }
    if (out.empty() || out.back() == ' ') {
      out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    } else {
      out.push_back(c);
    }
  }
  return out;
}

void parseTypeTagBounds(std::string_view tag,
                        std::string& outHead,
                        bool& outHasBounds,
                        float& outMin,
                        float& outMax) {
  outHead.clear();
  outHasBounds = false;
  outMin = 0.0f;
  outMax = 1.0f;
  std::istringstream iss{std::string(tag)};
  iss >> outHead;
  float a = 0.0f;
  float b = 1.0f;
  if (iss >> a >> b) {
    outHasBounds = true;
    outMin = std::min(a, b);
    outMax = std::max(a, b);
  }
}

bool shouldSkipPropKey(std::string_view key) {
  if (key.empty() || key[0] == '_') return true;
  if (key == "visible" || key == "fragmentShader" || key == "vertexShader" ||
      key == "shaderCode" || key == "customImage" || key == "maskImage" ||
      key == "displacementFields" || key == "sourceMapImage" || key == "meshObjPath" ||
      key == "meshObjData" || key == "text" || key == "fontFileName") {
    return true;
  }
  return false;
}

nlohmann::json serializeElementProps(const iota::model::Element& el) {
  nlohmann::json propsJson = nlohmann::json::array();

  for (const auto& item : el.props.items()) {
    const std::string& key = item.key;
    const auto& entry = item.entry;
    if (shouldSkipPropKey(key)) continue;

    std::string head;
    bool hasBounds = false;
    float minVal = 0.0f;
    float maxVal = 1.0f;
    parseTypeTagBounds(entry.typeTag, head, hasBounds, minVal, maxVal);

    const std::string label =
        (entry.hint.has_value() && !entry.hint->empty()) ? *entry.hint : prettifyKey(key);

    if (head == "b" || std::holds_alternative<bool>(entry.value)) {
      propsJson.push_back({
          {"key", key},
          {"label", label},
          {"kind", "bool"},
          {"group", entry.groupTag},
          {"boolVal", el.props.getBool(key, false)},
      });
    } else if (head == "crgba" || head == "crgb") {
      const auto c = el.props.getColorArgb(key, {255, 255, 255, 255});
      const uint32_t argb = (static_cast<uint32_t>(c.a) << 24) |
                            (static_cast<uint32_t>(c.r) << 16) |
                            (static_cast<uint32_t>(c.g) << 8) |
                            static_cast<uint32_t>(c.b);
      propsJson.push_back({
          {"key", key},
          {"label", label},
          {"kind", "color"},
          {"group", entry.groupTag},
          {"colorVal", static_cast<int32_t>(argb)},
      });
    } else if (head == "i" || head == "i_blend" || head == "i_scale") {
      const int v = el.props.getInt(key, 0);
      if (!hasBounds) {
        minVal = 0.0f;
        maxVal = std::max(10.0f, static_cast<float>(std::abs(v) * 2));
      }
      propsJson.push_back({
          {"key", key},
          {"label", label},
          {"kind", "int"},
          {"group", entry.groupTag},
          {"intVal", v},
          {"min", minVal},
          {"max", maxVal},
      });
    } else if (head == "f" || head == "f_r" || head == "mvarf") {
      float v = 0.0f;
      if (head == "mvarf") {
        const auto mv = el.props.getMVar(key);
        v = mv.slots.empty() ? 0.0f : mv.slots[0].a;
      } else {
        v = el.props.getFloat(key, 0.0f);
      }
      if (!hasBounds) {
        minVal = (v < 0.0f) ? (v * 2.0f) : 0.0f;
        maxVal = std::max(1.0f, std::abs(v) * 2.0f);
      }
      if (maxVal <= minVal) maxVal = minVal + 1.0f;
      propsJson.push_back({
          {"key", key},
          {"label", label},
          {"kind", "float"},
          {"group", entry.groupTag},
          {"floatVal", v},
          {"min", minVal},
          {"max", maxVal},
      });
    }
  }
  return propsJson;
}

iota::model::Element* findTargetElementLocked(int compIdx, int elemIdx, int effectIdx) {
  if (compIdx < 0 || compIdx >= static_cast<int>(gState.project.compositions.size())) {
    return nullptr;
  }
  auto& comp = gState.project.compositions[static_cast<size_t>(compIdx)];
  if (elemIdx == -1) {
    if (effectIdx >= 0 && effectIdx < static_cast<int>(comp.effects.size())) {
      return &comp.effects[static_cast<size_t>(effectIdx)];
    }
    return nullptr;
  }
  if (elemIdx < 0 || elemIdx >= static_cast<int>(comp.elements.size())) {
    return nullptr;
  }
  auto& el = comp.elements[static_cast<size_t>(elemIdx)];
  if (effectIdx >= 0) {
    if (effectIdx < static_cast<int>(el.effects.size())) {
      return &el.effects[static_cast<size_t>(effectIdx)];
    }
    return nullptr;
  }
  return &el;
}

void syncAllCustomShadersLocked() {
  for (auto& comp : gState.project.compositions) {
    for (auto& el : comp.elements) {
      if (el.type == iota::model::ElementType::CustomShader) {
        const std::string code = el.props.getString("fragmentShader", "");
        if (!code.empty()) {
          const auto specs = iota::engine::parseShaderParamAnnotations(code);
          iota::engine::syncShaderParamsToElementProps(el, specs);
        }
      }
      for (auto& fx : el.effects) {
        if (fx.type == iota::model::ElementType::CustomShader) {
          const std::string code = fx.props.getString("fragmentShader", "");
          if (!code.empty()) {
            const auto specs = iota::engine::parseShaderParamAnnotations(code);
            iota::engine::syncShaderParamsToElementProps(fx, specs);
          }
        }
      }
    }
  }
}

}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeInit(JNIEnv* /*env*/, jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(gState.mutex);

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

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetRenderQuality(JNIEnv* /*env*/,
                                                             jobject /*thiz*/,
                                                             jint maxEdge) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  gState.maxRenderEdge = std::max(0, static_cast<int>(maxEdge));
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetPerfOptions(JNIEnv* /*env*/,
                                                           jobject /*thiz*/,
                                                           jint targetFps,
                                                           jboolean fxaa,
                                                           jfloat precompScale,
                                                           jboolean forceSdr,
                                                           jint cubemapInterval,
                                                           jint cubemapMaxFace) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  gState.targetFps = std::clamp(static_cast<int>(targetFps), 0, 240);
  gState.fxaaEnabled = (fxaa == JNI_TRUE);
  gState.precompScale = std::clamp(static_cast<float>(precompScale), 0.25f, 1.0f);
  gState.forceSdrTargets = (forceSdr == JNI_TRUE);
  gState.cubemapUpdateInterval = std::clamp(static_cast<int>(cubemapInterval), 1, 60);
  gState.cubemapMaxFaceSize = std::max(0, static_cast<int>(cubemapMaxFace));
}

JNIEXPORT jfloatArray JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeRenderFrame(JNIEnv* env, jobject /*thiz*/) {
  float telemetry[8] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  const auto frameStart = std::chrono::steady_clock::now();
  int frameCapFps = 0;

  {
    std::lock_guard<std::mutex> lock(gState.mutex);
    frameCapFps = gState.targetFps;
    if (!gState.glReady || !gState.device || !gState.renderer || !gState.audio) {
      jfloatArray arr = env->NewFloatArray(8);
      if (arr) env->SetFloatArrayRegion(arr, 0, 8, telemetry);
      return arr;
    }

    if (gState.pendingProjectReset) {
      gState.renderer->invalidateLocalAssets();
      gState.renderer->resetSimulation();
      gState.pendingProjectReset = false;
      gState.hasLastFrameTime = false;
      gState.fpsWindowFrames = 0;
      gState.measuredFps = 0.0f;
    }

    const auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 60.0f;
    if (gState.hasLastFrameTime) {
      const double elapsed =
          std::chrono::duration<double>(now - gState.lastFrameTime).count();
      dt = static_cast<float>(std::clamp(elapsed, 1.0 / 240.0, 0.1));
      gState.fpsWindowFrames++;
      const double windowElapsed =
          std::chrono::duration<double>(now - gState.fpsWindowStart).count();
      if (windowElapsed >= 0.5) {
        gState.measuredFps = static_cast<float>(
            static_cast<double>(gState.fpsWindowFrames) / windowElapsed);
        gState.fpsWindowStart = now;
        gState.fpsWindowFrames = 0;
      } else if (gState.measuredFps <= 0.0f && elapsed > 1e-5) {
        gState.measuredFps = static_cast<float>(1.0 / elapsed);
      }
    } else {
      gState.fpsWindowStart = now;
      gState.fpsWindowFrames = 0;
    }
    gState.lastFrameTime = now;
    gState.hasLastFrameTime = true;
    gState.totalTimeSec += dt;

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
                            gState.maxRenderEdge,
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
    timing.fxaaEnabled = gState.fxaaEnabled;
    timing.fpsStat = gState.measuredFps;
    timing.precompResolutionScale = gState.precompScale;
    timing.cubemapUpdateInterval = gState.cubemapUpdateInterval;
    timing.cubemapMaxFaceSize = gState.cubemapMaxFaceSize;
    timing.forceSdrTargets = gState.forceSdrTargets;

    iota::engine::RenderFrameStats stats;
    gState.device->beginFrame();
    const auto finalRt = gState.renderer->renderFrame(
        gState.project, *gState.audio, timing, renderW, renderH, {}, &stats);
    if (!stats.lastError.empty() && stats.lastError != gState.lastLoggedError) {
      gState.lastLoggedError = stats.lastError;
      IOTA_LOGE("SceneRenderer error: %s", stats.lastError.c_str());
    }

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

    telemetry[0] = gState.measuredFps;
    telemetry[1] = static_cast<float>(stats.activeParticles);
    telemetry[2] = static_cast<float>(stats.drawCalls);
    telemetry[3] = static_cast<float>(playTime);
    telemetry[4] = static_cast<float>(dur);
    telemetry[5] = gState.playing ? 1.0f : 0.0f;
    telemetry[6] = static_cast<float>(renderW);
    telemetry[7] = static_cast<float>(renderH);
  }

  // Optional FPS cap outside the mutex to prevent thermal throttling on 120 Hz mobile displays.
  if (frameCapFps > 0) {
    const auto targetDur = std::chrono::microseconds(1000000 / frameCapFps);
    const auto deadline = frameStart + targetDur;
    const auto afterRender = std::chrono::steady_clock::now();
    if (afterRender < deadline) {
      std::this_thread::sleep_until(deadline);
    }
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
    syncAllCustomShadersLocked();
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
  IOTA_LOGI("Loaded audio file: %s (%.1fs)", pathStr.c_str(), gState.audio->durationSeconds());
  return env->NewStringUTF("");
}

JNIEXPORT jstring JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeLoadAudioPcm(JNIEnv* env,
                                                         jobject /*thiz*/,
                                                         jfloatArray pcmArray,
                                                         jint sampleRate,
                                                         jint channels,
                                                         jstring title) {
  if (!pcmArray || sampleRate <= 0 || channels <= 0) {
    return env->NewStringUTF("Invalid PCM audio buffer");
  }
  const jsize len = env->GetArrayLength(pcmArray);
  if (len <= 0) {
    return env->NewStringUTF("Empty PCM buffer");
  }

  iota::audio::AudioTrackData track;
  track.sampleRate = static_cast<int>(sampleRate);
  track.channels = static_cast<int>(channels);
  if (title) {
    const char* tChars = env->GetStringUTFChars(title, nullptr);
    if (tChars) track.title = tChars;
    env->ReleaseStringUTFChars(title, tChars);
  }
  track.interleavedPcm.resize(static_cast<size_t>(len));
  env->GetFloatArrayRegion(pcmArray, 0, len, track.interleavedPcm.data());
  iota::audio::rebuildMonoAndDuration(track);

  std::lock_guard<std::mutex> lock(gState.mutex);
  ensureAudioInitializedLocked();
  std::string err;
  if (!gState.audio->loadTrack(std::move(track), &err)) {
    IOTA_LOGE("AudioEngine::loadTrack(PCM) failed: %s", err.c_str());
    return env->NewStringUTF(err.empty() ? "Failed to load PCM audio" : err.c_str());
  }
  gState.audio->setVolume(1.0f);
  gState.audio->seekSeconds(0.0);
  gState.fallbackPlayTimeSec = 0.0;
  if (gState.playing) {
    gState.audio->play();
  }
  IOTA_LOGI("Loaded MediaCodec PCM audio: %.1fs @ %d Hz",
            gState.audio->durationSeconds(),
            static_cast<int>(sampleRate));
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
Java_dev_vorlie_iotastudio_IotaNative_nativeGetSceneJson(JNIEnv* env, jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  syncAllCustomShadersLocked();

  nlohmann::json root;
  root["mainCompIndex"] = iota::model::resolveMainCompositionIndex(gState.project);
  nlohmann::json comps = nlohmann::json::array();

  for (size_t ci = 0; ci < gState.project.compositions.size(); ++ci) {
    const auto& comp = gState.project.compositions[ci];
    nlohmann::json cJson;
    cJson["index"] = static_cast<int>(ci);
    cJson["name"] = comp.displayName.empty() ? ("Comp " + std::to_string(ci + 1)) : comp.displayName;
    nlohmann::json layers = nlohmann::json::array();

    for (size_t ei = 0; ei < comp.elements.size(); ++ei) {
      const auto& el = comp.elements[ei];
      if (el.type == iota::model::ElementType::AudioProvider) continue;
      const std::string fallbackName = std::string(iota::model::elementTypeToString(el.type));
      layers.push_back({
          {"elemIndex", static_cast<int>(ei)},
          {"effectIndex", -1},
          {"name", el.displayName.empty() ? fallbackName : el.displayName},
          {"type", fallbackName},
          {"visible", el.props.getBool("visible", true)},
          {"props", serializeElementProps(el)},
      });
      for (size_t fi = 0; fi < el.effects.size(); ++fi) {
        const auto& fx = el.effects[fi];
        const std::string fxType = std::string(iota::model::elementTypeToString(fx.type));
        layers.push_back({
            {"elemIndex", static_cast<int>(ei)},
            {"effectIndex", static_cast<int>(fi)},
            {"name", "↳ " + (fx.displayName.empty() ? fxType : fx.displayName)},
            {"type", fxType},
            {"visible", fx.props.getBool("visible", true)},
            {"props", serializeElementProps(fx)},
        });
      }
    }
    for (size_t fi = 0; fi < comp.effects.size(); ++fi) {
      const auto& fx = comp.effects[fi];
      const std::string fxType = std::string(iota::model::elementTypeToString(fx.type));
      layers.push_back({
          {"elemIndex", -1},
          {"effectIndex", static_cast<int>(fi)},
          {"name", "FX: " + (fx.displayName.empty() ? fxType : fx.displayName)},
          {"type", fxType},
          {"visible", fx.props.getBool("visible", true)},
          {"props", serializeElementProps(fx)},
      });
    }

    cJson["layers"] = std::move(layers);
    comps.push_back(std::move(cJson));
  }

  root["compositions"] = std::move(comps);
  const std::string serialized = root.dump();
  return env->NewStringUTF(serialized.c_str());
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetLayerVisible(JNIEnv* /*env*/,
                                                            jobject /*thiz*/,
                                                            jint compIdx,
                                                            jint elemIdx,
                                                            jint effectIdx,
                                                            jboolean visible) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  if (auto* el = findTargetElementLocked(compIdx, elemIdx, effectIdx)) {
    el->props.setBool("visible", visible == JNI_TRUE);
  }
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetPropertyFloat(JNIEnv* env,
                                                             jobject /*thiz*/,
                                                             jint compIdx,
                                                             jint elemIdx,
                                                             jint effectIdx,
                                                             jstring key,
                                                             jfloat value) {
  if (!key) return;
  const char* kChars = env->GetStringUTFChars(key, nullptr);
  std::string keyStr = kChars ? kChars : "";
  env->ReleaseStringUTFChars(key, kChars);

  std::lock_guard<std::mutex> lock(gState.mutex);
  if (auto* el = findTargetElementLocked(compIdx, elemIdx, effectIdx)) {
    if (auto* entry = el->props.find(keyStr)) {
      std::string head;
      bool hasBounds = false;
      float minVal = 0.0f;
      float maxVal = 1.0f;
      parseTypeTagBounds(entry->typeTag, head, hasBounds, minVal, maxVal);
      if (head == "mvarf") {
        auto mv = el->props.getMVar(keyStr);
        if (mv.slots.empty()) {
          mv = iota::model::MVariableFloat::constant(value);
        } else {
          mv.slots[0].a = value;
          mv.slots[0].b = value;
        }
        el->props.setMVar(keyStr, mv, entry->typeTag, entry->groupTag);
      } else {
        el->props.setFloat(keyStr, value, minVal, maxVal, entry->groupTag);
      }
    } else {
      el->props.setFloat(keyStr, value);
    }
  }
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetPropertyInt(JNIEnv* env,
                                                           jobject /*thiz*/,
                                                           jint compIdx,
                                                           jint elemIdx,
                                                           jint effectIdx,
                                                           jstring key,
                                                           jint value) {
  if (!key) return;
  const char* kChars = env->GetStringUTFChars(key, nullptr);
  std::string keyStr = kChars ? kChars : "";
  env->ReleaseStringUTFChars(key, kChars);

  std::lock_guard<std::mutex> lock(gState.mutex);
  if (auto* el = findTargetElementLocked(compIdx, elemIdx, effectIdx)) {
    if (auto* entry = el->props.find(keyStr)) {
      std::string head;
      bool hasBounds = false;
      float minVal = 0.0f;
      float maxVal = 100.0f;
      parseTypeTagBounds(entry->typeTag, head, hasBounds, minVal, maxVal);
      el->props.setInt(keyStr,
                       static_cast<int>(value),
                       static_cast<int>(minVal),
                       static_cast<int>(maxVal),
                       entry->groupTag,
                       head.empty() ? "i" : head);
    } else {
      el->props.setInt(keyStr, static_cast<int>(value));
    }
  }
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetPropertyBool(JNIEnv* env,
                                                            jobject /*thiz*/,
                                                            jint compIdx,
                                                            jint elemIdx,
                                                            jint effectIdx,
                                                            jstring key,
                                                            jboolean value) {
  if (!key) return;
  const char* kChars = env->GetStringUTFChars(key, nullptr);
  std::string keyStr = kChars ? kChars : "";
  env->ReleaseStringUTFChars(key, kChars);

  std::lock_guard<std::mutex> lock(gState.mutex);
  if (auto* el = findTargetElementLocked(compIdx, elemIdx, effectIdx)) {
    el->props.setBool(keyStr, value == JNI_TRUE);
  }
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeSetPropertyColor(JNIEnv* env,
                                                             jobject /*thiz*/,
                                                             jint compIdx,
                                                             jint elemIdx,
                                                             jint effectIdx,
                                                             jstring key,
                                                             jint argb) {
  if (!key) return;
  const char* kChars = env->GetStringUTFChars(key, nullptr);
  std::string keyStr = kChars ? kChars : "";
  env->ReleaseStringUTFChars(key, kChars);

  const uint32_t u = static_cast<uint32_t>(argb);
  const iota::core::ColorRgba rgba{
      static_cast<uint8_t>((u >> 16) & 0xFFu),
      static_cast<uint8_t>((u >> 8) & 0xFFu),
      static_cast<uint8_t>(u & 0xFFu),
      static_cast<uint8_t>((u >> 24) & 0xFFu),
  };

  std::lock_guard<std::mutex> lock(gState.mutex);
  if (auto* el = findTargetElementLocked(compIdx, elemIdx, effectIdx)) {
    std::string tag = "crgba";
    std::string group = "1_appearance";
    if (auto* entry = el->props.find(keyStr)) {
      if (!entry->typeTag.empty()) tag = entry->typeTag;
      if (!entry->groupTag.empty()) group = entry->groupTag;
    }
    el->props.setColorArgb(keyStr, rgba, tag, group);
  }
}

JNIEXPORT void JNICALL
Java_dev_vorlie_iotastudio_IotaNative_nativeOrbitCamera(JNIEnv* /*env*/,
                                                        jobject /*thiz*/,
                                                        jfloat deltaYawDeg,
                                                        jfloat deltaPitchDeg) {
  std::lock_guard<std::mutex> lock(gState.mutex);
  for (auto& comp : gState.project.compositions) {
    for (auto& el : comp.elements) {
      if (el.type == iota::model::ElementType::ParticleForm) {
        const float yaw = el.props.getFloat("cameraOrbitYaw", 0.0f) + deltaYawDeg;
        const float pitch = std::clamp(
            el.props.getFloat("cameraOrbitPitch", 18.0f) + deltaPitchDeg, -85.0f, 85.0f);
        el.props.setFloat("cameraOrbitYaw", std::fmod(yaw + 540.0f, 360.0f) - 180.0f, -180.0f, 180.0f, "4_camera");
        el.props.setFloat("cameraOrbitPitch", pitch, -85.0f, 85.0f, "4_camera");
      } else if (el.type == iota::model::ElementType::CustomShader) {
        if (el.props.contains("u_cameraTilt")) {
          const float tilt = std::clamp(
              el.props.getFloat("u_cameraTilt", 0.24f) + deltaPitchDeg * 0.008f, -1.2f, 1.2f);
          el.props.setFloat("u_cameraTilt", tilt, -1.2f, 1.2f, "2_shaderParams");
        }
        if (el.props.contains("u_cameraYaw")) {
          const float yaw = el.props.getFloat("u_cameraYaw", 0.0f) + deltaYawDeg * 0.015f;
          el.props.setFloat("u_cameraYaw", yaw, -3.14159f, 3.14159f, "2_shaderParams");
        }
      }
    }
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
