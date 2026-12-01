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

#include "iota/core/system_metrics.hpp"
#include "iota/engine/scene_renderer.hpp"
#include "iota/rhi/rhi.hpp"

#include <imgui.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace iota::studio {

enum class PerfOverlayMode {
  Off = 0,
  Compact = 1,
  Detailed = 2,
};

enum class PerfOverlayCorner {
  TopLeft = 0,
  TopRight = 1,
  BottomLeft = 2,
  BottomRight = 3,
};

struct PerfOverlayInputs {
  float frameDtSec = 1.0f / 60.0f;
  float smoothedFps = 0.0f;
  float uiCpuMs = 0.0f;
  double nowWallSec = 0.0;

  int liveRenderW = 0;
  int liveRenderH = 0;
  int projectW = 0;
  int projectH = 0;
  int targetFps = 60;
  const char* previewScaleLabel = "100%";
  const char* vsyncLabel = "VSync";
  bool fxaaEnabled = true;

  int totalCompositions = 0;
  uint64_t uniqueLocalAssetsBytes = 0;
  int localAssetCount = 0;

  bool audioLoaded = false;
  bool audioPlaying = false;
  int audioSampleRate = 0;

  const iota::engine::RenderFrameStats* renderStats = nullptr;
  const iota::rhi::IRenderDevice* device = nullptr;
};

class PerfOverlay {
 public:
  PerfOverlayMode mode = PerfOverlayMode::Off;
  PerfOverlayCorner corner = PerfOverlayCorner::TopLeft;
  bool showFrameGraph = true;

  [[nodiscard]] bool isVisible() const noexcept { return mode != PerfOverlayMode::Off; }
  void cycleMode() noexcept;

  void update(const PerfOverlayInputs& in);
  void draw(ImDrawList* dl,
            const ImVec2& regionMin,
            const ImVec2& regionSize,
            const PerfOverlayInputs& in) const;

  [[nodiscard]] static std::string formatBytes(uint64_t bytes);
  [[nodiscard]] static std::string shortenGpuName(std::string_view raw);

 private:
  iota::core::FrameTimingHistory history_;
  iota::core::SystemMetricsSampler sysSampler_;
  iota::rhi::GpuDeviceInfo gpuInfo_;
  iota::rhi::GpuMemoryStats gpuMem_;
  bool gpuInfoCached_ = false;
  double lastGpuMemPollSec_ = -1e9;
};

}  // namespace iota::studio
