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

#pragma once

#include "iota/audio/audio_engine.hpp"
#include "iota/dsp/mvar_evaluator.hpp"
#include "iota/dsp/sample_providers.hpp"
#include "iota/dsp/sound_keys.hpp"
#include "iota/engine/font_atlas.hpp"
#include "iota/model/scene.hpp"
#include "iota/rhi/rhi.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace iota::engine {

struct AssetThumbnail {
  iota::rhi::TextureHandle texture{};
  int width = 0;
  int height = 0;
  bool flipV = false;
};

struct VideoLayerStatus {
  bool open = false;
  bool offline = false;
  int width = 0;
  int height = 0;
  double durationSec = 0.0;
  double fps = 0.0;
  bool hasAlpha = false;
  bool hasAudio = false;
  std::string codecName;
  std::string resolvedPath;
  std::string error;
};

struct FrameTiming {
  float dt = 1.0f / 60.0f;
  double totalTimeSec = 0.0;
  double playAccumTimeSec = 0.0;
  bool isExporting = false;
  float visOffsetMs = 0.0f;
  bool fxaaEnabled = true;
  float fpsStat = 60.0f;
  std::string targetCompositionId;  // Empty = project's main composition (or compositions[0])
  float precompResolutionScale = 1.0f;  // Optional non-main precomp FBO scale (0.25..1.0)
  int cubemapUpdateInterval = 1;        // Re-render 360° cubemaps every N frames (1 = every frame)
  int cubemapMaxFaceSize = 0;           // Optional cap on 360° cubemap face size (0 = unlimited)
  bool forceSdrTargets = false;         // Optional RGBA8 fast mode (halves FBO bandwidth on mobile)
};

struct RenderFrameStats {
  int drawCalls = 0;
  int compositionsRendered = 0;
  int elementsEvaluated = 0;
  int activeVideoDecoders = 0;
  int offlineVideoDecoders = 0;
  int cachedLocalTextures = 0;
  float beat = 0.0f;
  float peakBarIndex = 0.0f;
  std::vector<float> lastBars;
  std::array<float, 3> soundKeysOutputs{0.0f, 0.0f, 0.0f};
  std::array<float, 3> soundKeysRaw{0.0f, 0.0f, 0.0f};
  std::vector<float> soundKeysSpectrum;
  std::vector<float> soundKeysBarFreqsHz;
  float soundKeysCeiling = 50.0f;
  float soundKeysPeak = 0.0f;
  int activeParticles = 0;
  int activeAuxParticles = 0;
  int cachedGlyphs = 0;
  bool fontUsingDirectWrite = false;
  bool fontUsingNativeBackend = false;
  bool hdrPipelineActive = false;
  bool bloomActive = false;
  float cpuDspMs = 0.0f;
  float cpuSceneMs = 0.0f;
  float cpuRenderMs = 0.0f;
  float gpuRenderMs = 0.0f;
  std::string lastError;
};

/// Coordinates Composition DAG scheduling, DSP evaluation, particle simulation,
/// multi-pass BlurEffect pyramids, RgbSplit/MotionBlur/Mirror effects, and FXAA.
class SceneRenderer {
 public:
  SceneRenderer();
  ~SceneRenderer();

  SceneRenderer(const SceneRenderer&) = delete;
  SceneRenderer& operator=(const SceneRenderer&) = delete;

  bool initialize(iota::rhi::IRenderDevice* device, std::string* outError = nullptr);
  void shutdown();

  /// Resets stateful simulation buffers (particles, motion-blur history, DSP envelopes, MVars).
  void resetSimulation();

  /// Renders a complete frame at `(width, height)`. When `outputTarget` is null,
  /// renders into an internal final offscreen render target readable via `finalOutputTexture()`
  /// or `finalRenderTarget()`.
  iota::rhi::RenderTargetHandle renderFrame(const iota::model::Project& project,
                                            const iota::audio::AudioEngine& audio,
                                            const FrameTiming& timing,
                                            int width,
                                            int height,
                                            iota::rhi::RenderTargetHandle outputTarget = {},
                                            RenderFrameStats* outStats = nullptr);

  [[nodiscard]] iota::rhi::RenderTargetHandle hdrSceneRenderTarget() const noexcept;
  [[nodiscard]] iota::rhi::RenderTargetHandle finalRenderTarget() const noexcept;
  [[nodiscard]] iota::rhi::TextureHandle finalOutputTexture() const noexcept;

  /// Sets the active project file path so relative external media paths resolve reliably.
  void setProjectBasePath(const std::filesystem::path& projectPath);

  /// Queries latest status/diagnostics for a Video element by runtime `_id`.
  [[nodiscard]] std::optional<VideoLayerStatus> queryVideoLayerStatus(int elementRuntimeId) const;

  /// Invalidates cached `local:` image textures and video decoders (call after modifying Project::localAssets).
  void invalidateLocalAssets();

  /// Resolves a preview texture handle and native dimensions for `local:`, `internalres:`, or `composition:` URIs.
  [[nodiscard]] AssetThumbnail resolveAssetPreview(const iota::model::Project& project,
                                                     std::string_view uri);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace iota::engine
