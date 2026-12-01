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

#include "doctest/doctest.h"

#include "iota/core/system_metrics.hpp"
#include "iota/engine/builtin_shaders.hpp"
#include "iota/rhi/gl45_device.hpp"

#include <GLFW/glfw3.h>

#include <array>
#include <chrono>
#include <thread>
#include <vector>

TEST_CASE("SystemMetricsSampler reports valid memory and bounded CPU metrics") {
  iota::core::SystemMetricsSampler sampler;

  const auto& s0 = sampler.sample(0.0, 0.5);
  CHECK(s0.logicalCpuCores >= 1);
  CHECK(s0.hasProcessRam);
  CHECK(s0.processRamBytes > 0u);
  CHECK(s0.processPeakRamBytes >= s0.processRamBytes);
  CHECK(s0.hasSystemRam);
  CHECK(s0.systemRamTotalBytes > 0u);
  CHECK(s0.systemRamUsedBytes <= s0.systemRamTotalBytes);

  // Throttled poll inside interval should reuse cached snapshot safely
  const auto& sCached = sampler.sample(0.1, 0.5);
  CHECK(sCached.processRamBytes == s0.processRamBytes);

  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  const auto& s1 = sampler.sample(1.0, 0.5);
  CHECK(s1.hasProcessCpu);
  CHECK(s1.processCpuPercent >= 0.0f);
  CHECK(s1.processCpuPercent <= 100.0f);
  CHECK(s1.hasSystemCpu);
  CHECK(s1.systemCpuPercent >= 0.0f);
  CHECK(s1.systemCpuPercent <= 100.0f);

  if (s1.hasGpuUsage) {
    CHECK(s1.gpuUsagePercent >= 0.0f);
    CHECK(s1.gpuUsagePercent <= 100.0f);
  }
  if (s1.hasGpuVram) {
    CHECK(s1.gpuVramTotalBytes > 0u);
    CHECK(s1.gpuVramUsedBytes <= s1.gpuVramTotalBytes);
  }
}

TEST_CASE("FrameTimingHistory computes accurate FPS, avg ms, min/max, and 1% low") {
  iota::core::FrameTimingHistory hist;
  CHECK(hist.size() == 0u);
  const auto emptySum = hist.summarize(60.0f);
  CHECK(emptySum.currentFps == doctest::Approx(60.0f));
  CHECK(emptySum.sampleCount == 0u);

  for (int i = 0; i < 99; ++i) {
    hist.pushSampleMs(10.0f);
  }
  hist.pushSampleMs(50.0f);

  const auto s = hist.summarize(0.0f);
  CHECK(s.sampleCount == 100u);
  CHECK(s.minMs == doctest::Approx(10.0f));
  CHECK(s.maxMs == doctest::Approx(50.0f));
  CHECK(s.avgMs == doctest::Approx(10.4f));
  CHECK(s.avgFps == doctest::Approx(1000.0f / 10.4f));
  CHECK(s.onePercentLowFps == doctest::Approx(20.0f));  // Slowest 1% = 50ms -> 20 FPS

  // Wrap around capacity (120) and verify chronological ordering
  for (int i = 0; i < 50; ++i) {
    hist.pushSampleMs(20.0f);
  }
  CHECK(hist.size() == iota::core::FrameTimingHistory::kCapacity);
  std::array<float, iota::core::FrameTimingHistory::kCapacity> ordered{};
  CHECK(hist.orderedSamples(ordered) == iota::core::FrameTimingHistory::kCapacity);
  CHECK(ordered[0] == doctest::Approx(10.0f));
  CHECK(ordered[69] == doctest::Approx(50.0f));
  CHECK(ordered[119] == doctest::Approx(20.0f));
}

TEST_CASE("OpenGL 4.5 Gl45RenderDevice reports GPU device info and accurate tracked memory stats") {
  if (!glfwInit()) {
    FAIL("glfwInit failed");
    return;
  }
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

  GLFWwindow* win = glfwCreateWindow(64, 64, "iota_perf_gl_test", nullptr, nullptr);
  REQUIRE(win != nullptr);
  glfwMakeContextCurrent(win);

  iota::rhi::Gl45RenderDevice device;
  REQUIRE(device.initialize());

  const auto info = device.gpuDeviceInfo();
  CHECK_FALSE(info.rendererName.empty());
  CHECK_FALSE(info.vendorName.empty());
  CHECK_FALSE(info.apiVersion.empty());

  const auto base = device.gpuMemoryStats();
  CHECK(base.trackedBufferBytes > 0u);

  const std::vector<uint8_t> rgbaPixels(64u * 64u * 4u, 255u);
  const std::vector<uint8_t> r8Pixels(64u * 32u, 128u);

  iota::rhi::TextureDesc tdRgba{};
  tdRgba.width = 64;
  tdRgba.height = 64;
  tdRgba.format = iota::rhi::PixelFormat::Rgba8;
  tdRgba.rgbaPixels = rgbaPixels.data();
  const auto tRgba = device.createTexture2D(tdRgba);
  REQUIRE(tRgba);

  iota::rhi::TextureDesc tdHdr{};
  tdHdr.width = 32;
  tdHdr.height = 32;
  tdHdr.format = iota::rhi::PixelFormat::Rgba16F;
  const auto tHdr = device.createTexture2D(tdHdr);
  REQUIRE(tHdr);

  iota::rhi::TextureDesc tdR8{};
  tdR8.width = 64;
  tdR8.height = 32;
  tdR8.format = iota::rhi::PixelFormat::R8;
  tdR8.rgbaPixels = r8Pixels.data();
  const auto tR8 = device.createTexture2D(tdR8);
  REQUIRE(tR8);

  iota::rhi::TextureDesc tdMip = tdRgba;
  tdMip.generateMipmaps = true;
  const auto tMip = device.createTexture2D(tdMip);
  REQUIRE(tMip);

  const uint64_t expectedTexDelta =
      (64ULL * 64ULL * 4ULL) +
      (32ULL * 32ULL * 8ULL) +
      (64ULL * 32ULL * 1ULL) +
      ((64ULL * 64ULL * 4ULL) * 4ULL) / 3ULL;

  auto mid = device.gpuMemoryStats();
  CHECK(mid.trackedTextureCount == base.trackedTextureCount + 4u);
  CHECK(mid.trackedTextureBytes == base.trackedTextureBytes + expectedTexDelta);

  const auto rt = device.createRenderTarget(128, 64, iota::rhi::TextureFilter::Linear, iota::rhi::PixelFormat::Rgba16F);
  REQUIRE(rt);
  device.resizeRenderTarget(rt, 256, 64);

  std::string shErr;
  const auto sh = device.createShader(iota::engine::shaders::kBufferVert, iota::engine::shaders::kBufferFrag, &shErr);
  REQUIRE_MESSAGE(sh, shErr);

  auto full = device.gpuMemoryStats();
  CHECK(full.trackedRenderTargetCount == base.trackedRenderTargetCount + 1u);
  CHECK(full.trackedShaderCount == base.trackedShaderCount + 1u);
  CHECK(full.trackedTextureCount == base.trackedTextureCount + 5u);
  CHECK(full.trackedTextureBytes == base.trackedTextureBytes + expectedTexDelta + (256ULL * 64ULL * 8ULL));

  device.destroyShader(sh);
  device.destroyRenderTarget(rt);
  device.destroyTexture(tMip);
  device.destroyTexture(tR8);
  device.destroyTexture(tHdr);
  device.destroyTexture(tRgba);

  const auto afterDestroy = device.gpuMemoryStats();
  CHECK(afterDestroy.trackedTextureCount == base.trackedTextureCount);
  CHECK(afterDestroy.trackedRenderTargetCount == base.trackedRenderTargetCount);
  CHECK(afterDestroy.trackedShaderCount == base.trackedShaderCount);
  CHECK(afterDestroy.trackedTextureBytes == base.trackedTextureBytes);

  device.shutdown();
  glfwDestroyWindow(win);
  glfwTerminate();
}
