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

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace iota::core {

struct FrameTimingSummary {
  float currentFps = 0.0f;
  float avgFps = 0.0f;
  float onePercentLowFps = 0.0f;
  float currentMs = 0.0f;
  float avgMs = 0.0f;
  float minMs = 0.0f;
  float maxMs = 0.0f;
  size_t sampleCount = 0;
};

/// Fixed-capacity rolling frame-time history for FPS, 1% low, and sparkline statistics.
class FrameTimingHistory {
 public:
  static constexpr size_t kCapacity = 120;

  void pushSampleMs(float frameMs) noexcept;
  void clear() noexcept;

  [[nodiscard]] size_t size() const noexcept { return count_; }
  [[nodiscard]] size_t orderedSamples(std::array<float, kCapacity>& outSamples) const noexcept;
  [[nodiscard]] FrameTimingSummary summarize(float currentFpsHint = 0.0f) const noexcept;

 private:
  std::array<float, kCapacity> samples_{};
  size_t writeIdx_ = 0;
  size_t count_ = 0;
};

struct SystemMetricsSnapshot {
  bool hasProcessRam = false;
  uint64_t processRamBytes = 0;
  uint64_t processPeakRamBytes = 0;

  bool hasSystemRam = false;
  uint64_t systemRamUsedBytes = 0;
  uint64_t systemRamTotalBytes = 0;

  bool hasProcessCpu = false;
  float processCpuPercent = 0.0f;  // Normalized 0..100 across logical cores
  bool hasSystemCpu = false;
  float systemCpuPercent = 0.0f;  // Normalized 0..100
  int logicalCpuCores = 0;

  bool hasGpuUsage = false;
  float gpuUsagePercent = 0.0f;  // 0..100
  bool hasGpuVram = false;
  uint64_t gpuVramUsedBytes = 0;
  uint64_t gpuVramTotalBytes = 0;
  bool hasProcessGpuVram = false;
  uint64_t processGpuVramBytes = 0;
  uint64_t gpuVramBudgetBytes = 0;
  bool hasGpuTemp = false;
  float gpuTempC = 0.0f;
  std::string gpuProbeSource;
};

/// Periodically samples OS RAM, CPU, and optional hardware GPU telemetry (NVML / DRM / DXGI / PDH)
/// with zero extra required SDK dependencies and graceful fallback where unsupported.
class SystemMetricsSampler {
 public:
  SystemMetricsSampler();
  ~SystemMetricsSampler();

  SystemMetricsSampler(const SystemMetricsSampler&) = delete;
  SystemMetricsSampler& operator=(const SystemMetricsSampler&) = delete;
  SystemMetricsSampler(SystemMetricsSampler&&) noexcept;
  SystemMetricsSampler& operator=(SystemMetricsSampler&&) noexcept;

  const SystemMetricsSnapshot& sample(double nowWallSec, double minIntervalSec = 0.5);
  [[nodiscard]] const SystemMetricsSnapshot& latest() const noexcept;
  void forceRefresh(double nowWallSec);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace iota::core
