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

#include "perf_overlay.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace iota::studio {

namespace {

ImU32 fpsStatusColor(float fps, int targetFps) noexcept {
  const float tgt = static_cast<float>(std::max(15, targetFps));
  if (fps >= tgt * 0.90f) {
    return IM_COL32(104, 224, 146, 255);  // Healthy green
  }
  if (fps >= tgt * 0.55f) {
    return IM_COL32(246, 198, 92, 255);   // Caution amber
  }
  return IM_COL32(246, 102, 102, 255);    // Drop red
}

std::string formatBytesCompact(uint64_t bytes) {
  return PerfOverlay::formatBytes(bytes);
}

ImVec2 anchorPanelPos(PerfOverlayCorner corner,
                      const ImVec2& regionMin,
                      const ImVec2& regionSize,
                      const ImVec2& panelSize,
                      float margin) noexcept {
  float x = regionMin.x + margin;
  float y = regionMin.y + margin;
  if (corner == PerfOverlayCorner::TopRight || corner == PerfOverlayCorner::BottomRight) {
    x = regionMin.x + std::max(margin, regionSize.x - panelSize.x - margin);
  }
  if (corner == PerfOverlayCorner::BottomLeft || corner == PerfOverlayCorner::BottomRight) {
    y = regionMin.y + std::max(margin, regionSize.y - panelSize.y - margin);
  }
  return ImVec2(std::floor(x), std::floor(y));
}

struct DetailLine {
  std::string text;
  ImU32 color = IM_COL32(228, 234, 244, 255);
  bool isSectionHeader = false;
  bool isSeparatorAfter = false;
};

}  // namespace

void PerfOverlay::cycleMode() noexcept {
  switch (mode) {
    case PerfOverlayMode::Off:
      mode = PerfOverlayMode::Compact;
      break;
    case PerfOverlayMode::Compact:
      mode = PerfOverlayMode::Detailed;
      break;
    case PerfOverlayMode::Detailed:
    default:
      mode = PerfOverlayMode::Off;
      break;
  }
}

std::string PerfOverlay::formatBytes(uint64_t bytes) {
  char buf[48];
  if (bytes < 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
  } else if (bytes < 1024ULL * 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
  } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else {
    std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
  }
  return buf;
}

std::string PerfOverlay::shortenGpuName(std::string_view raw) {
  if (raw.empty()) {
    return "Unknown GPU";
  }
  std::string s(raw);
  // Trim common ANGLE/OpenGL suffixes like "ANGLE (Vendor, NVIDIA ..., OpenGL 4.5 ...)"
  if (const size_t pos = s.find(" ("); pos != std::string::npos && pos > 12 && s.rfind("ANGLE", 0) != 0) {
    s.resize(pos);
  }
  constexpr size_t kMaxLen = 36;
  if (s.size() > kMaxLen) {
    s.resize(kMaxLen - 3);
    s += "...";
  }
  return s;
}

void PerfOverlay::update(const PerfOverlayInputs& in) {
  if (mode == PerfOverlayMode::Off) {
    return;
  }

  const float dtMs = std::clamp(in.frameDtSec * 1000.0f, 0.05f, 1000.0f);
  history_.pushSampleMs(dtMs);

  sysSampler_.sample(in.nowWallSec, 0.5);

  if (in.device) {
    if (!gpuInfoCached_) {
      gpuInfo_ = in.device->gpuDeviceInfo();
      gpuInfoCached_ = true;
    }
    if ((in.nowWallSec - lastGpuMemPollSec_) >= 0.5 || in.nowWallSec < lastGpuMemPollSec_) {
      gpuMem_ = in.device->gpuMemoryStats();
      lastGpuMemPollSec_ = in.nowWallSec;
    }
  }
}

void PerfOverlay::draw(ImDrawList* dl,
                       const ImVec2& regionMin,
                       const ImVec2& regionSize,
                       const PerfOverlayInputs& in) const {
  if (!dl || mode == PerfOverlayMode::Off || regionSize.x < 40.0f || regionSize.y < 30.0f) {
    return;
  }

  ImFont* font = ImGui::GetFont();
  const float fontSize = ImGui::GetFontSize();
  const float lineH = ImGui::GetTextLineHeight();
  const auto summary = history_.summarize(in.smoothedFps);
  const auto& sys = sysSampler_.latest();
  const auto* stats = in.renderStats;

  const ImU32 bgCol = IM_COL32(12, 15, 22, 214);
  const ImU32 borderCol = IM_COL32(84, 108, 148, 175);
  const ImU32 titleCol = IM_COL32(138, 180, 248, 255);
  const ImU32 dimCol = IM_COL32(158, 172, 194, 255);
  const ImU32 textCol = IM_COL32(232, 238, 248, 255);
  const ImU32 accentCyan = IM_COL32(94, 214, 238, 255);
  const ImU32 accentBlue = IM_COL32(108, 158, 255, 255);
  const ImU32 accentPurple = IM_COL32(188, 134, 255, 255);
  const ImU32 accentAmber = IM_COL32(246, 188, 86, 255);
  const ImU32 fpsCol = fpsStatusColor(summary.currentFps, in.targetFps);

  const char* pipeLabel = "SDR8";
  if (stats) {
    pipeLabel = stats->hdrPipelineActive
                    ? (stats->bloomActive ? "HDR16F+Bloom" : "HDR16F")
                    : (stats->bloomActive ? "SDR8+Bloom" : "SDR8");
  }

  // Build VRAM concise string prioritizing hardware/OS probes, falling back to tracked RHI VRAM.
  std::string vramSummary;
  if (sys.hasGpuVram && sys.gpuVramTotalBytes > 0) {
    vramSummary = formatBytesCompact(sys.gpuVramUsedBytes) + " / " + formatBytesCompact(sys.gpuVramTotalBytes);
  } else if (gpuMem_.hasDriverVramInfo && gpuMem_.driverVramTotalBytes > 0) {
    const uint64_t used = (gpuMem_.driverVramTotalBytes > gpuMem_.driverVramAvailableBytes)
                              ? (gpuMem_.driverVramTotalBytes - gpuMem_.driverVramAvailableBytes)
                              : 0ULL;
    vramSummary = formatBytesCompact(used) + " / " + formatBytesCompact(gpuMem_.driverVramTotalBytes);
  } else if (gpuMem_.hasDriverVramInfo && gpuMem_.driverVramAvailableBytes > 0) {
    vramSummary = formatBytesCompact(gpuMem_.driverVramAvailableBytes) + " free";
  } else {
    vramSummary = formatBytesCompact(gpuMem_.trackedTextureBytes + gpuMem_.trackedBufferBytes) + " RHI";
  }

  if (mode == PerfOverlayMode::Compact) {
    std::array<DetailLine, 4> lines{};
    char buf[220];

    std::snprintf(buf, sizeof(buf),
                  "FPS: %.1f (1%% %.1f) | %.2f ms",
                  summary.currentFps,
                  summary.onePercentLowFps > 0.1f ? summary.onePercentLowFps : summary.currentFps,
                  summary.currentMs);
    lines[0] = {buf, fpsCol, false, false};

    std::string cpuPart = sys.hasProcessCpu
                              ? ([&]() {
                                  char b[48];
                                  std::snprintf(b, sizeof(b), "CPU: %.0f%% (Sys %.0f%%)",
                                                sys.processCpuPercent, sys.systemCpuPercent);
                                  return std::string(b);
                                }())
                              : "CPU: n/a";
    std::string ramPart = sys.hasProcessRam
                              ? ("RAM: " + formatBytesCompact(sys.processRamBytes))
                              : "RAM: n/a";
    lines[1] = {cpuPart + " | " + ramPart, textCol, false, false};

    std::string gpuPctPart = sys.hasGpuUsage
                                 ? ([&]() {
                                     char b[32];
                                     std::snprintf(b, sizeof(b), "GPU: %.0f%%", sys.gpuUsagePercent);
                                     return std::string(b);
                                   }())
                                 : ([&]() {
                                     char b[32];
                                     std::snprintf(b, sizeof(b), "GPU: %.2f ms", stats ? stats->gpuRenderMs : 0.0f);
                                     return std::string(b);
                                   }());
    lines[2] = {gpuPctPart + " | VRAM: " + vramSummary, textCol, false, false};

    std::snprintf(buf, sizeof(buf),
                  "%dx%d | %s | Draws: %d",
                  in.liveRenderW,
                  in.liveRenderH,
                  pipeLabel,
                  stats ? stats->drawCalls : 0);
    lines[3] = {buf, dimCol, false, false};

    const ImVec2 pad(10.0f, 8.0f);
    float maxW = 0.0f;
    for (const auto& ln : lines) {
      const ImVec2 sz = font->CalcTextSizeA(fontSize, 2000.0f, 0.0f, ln.text.c_str());
      maxW = std::max(maxW, sz.x);
    }
    const ImVec2 panelSz(maxW + pad.x * 2.0f,
                         static_cast<float>(lines.size()) * (lineH + 2.0f) - 2.0f + pad.y * 2.0f);
    const ImVec2 pos = anchorPanelPos(corner, regionMin, regionSize, panelSz, 8.0f);

    dl->AddRectFilled(pos, ImVec2(pos.x + panelSz.x, pos.y + panelSz.y), bgCol, 6.0f);
    dl->AddRect(pos, ImVec2(pos.x + panelSz.x, pos.y + panelSz.y), borderCol, 6.0f);

    float y = pos.y + pad.y;
    for (const auto& ln : lines) {
      dl->AddText(font, fontSize, ImVec2(pos.x + pad.x, y), ln.color, ln.text.c_str());
      y += lineH + 2.0f;
    }
    return;
  }

  // Detailed Mode
  std::vector<DetailLine> preGraphLines;
  std::vector<DetailLine> postBarLines;
  char buf[256];

  // Header & frame timing summary
  std::snprintf(buf, sizeof(buf),
                "PERFORMANCE  |  %.1f FPS (Target %d)",
                summary.currentFps,
                in.targetFps);
  preGraphLines.push_back({buf, fpsCol, true, true});

  std::snprintf(buf, sizeof(buf),
                "Avg: %.1f FPS  |  1%% Low: %.1f FPS",
                summary.avgFps,
                summary.onePercentLowFps);
  preGraphLines.push_back({buf, textCol, false, false});

  std::snprintf(buf, sizeof(buf),
                "Frame: %.2f ms  (min %.2f / avg %.2f / max %.2f)",
                summary.currentMs,
                summary.minMs,
                summary.avgMs,
                summary.maxMs);
  preGraphLines.push_back({buf, dimCol, false, false});

  // Timing breakdown values (ms)
  const float dspMs = stats ? stats->cpuDspMs : 0.0f;
  const float sceneMs = stats ? stats->cpuSceneMs : 0.0f;
  const float uiMs = std::max(0.0f, in.uiCpuMs);
  const float gpuMs = stats ? stats->gpuRenderMs : 0.0f;
  const float budgetMs = 1000.0f / static_cast<float>(std::max(15, in.targetFps));
  const float gpuBudgetPct = (budgetMs > 0.01f) ? (gpuMs / budgetMs) * 100.0f : 0.0f;

  std::snprintf(buf, sizeof(buf),
                "DSP %.2f | Scene %.2f | UI %.2f | GPU %.2f ms (%.0f%%)",
                dspMs, sceneMs, uiMs, gpuMs, gpuBudgetPct);
  postBarLines.push_back({buf, textCol, false, true});

  // CPU & Memory
  postBarLines.push_back({"CPU & MEMORY", titleCol, true, false});
  if (sys.hasProcessCpu || sys.hasSystemCpu) {
    std::snprintf(buf, sizeof(buf),
                  "CPU: Proc %.1f%% | Sys %.1f%% (%d cores)",
                  sys.hasProcessCpu ? sys.processCpuPercent : 0.0f,
                  sys.hasSystemCpu ? sys.systemCpuPercent : 0.0f,
                  sys.logicalCpuCores);
    postBarLines.push_back({buf, textCol, false, false});
  } else {
    std::snprintf(buf, sizeof(buf), "CPU: %d logical cores (OS %s)", sys.logicalCpuCores, "n/a");
    postBarLines.push_back({buf, dimCol, false, false});
  }

  if (sys.hasProcessRam) {
#ifdef __EMSCRIPTEN__
    std::snprintf(buf, sizeof(buf),
                  "WASM Heap: %s used / %s total",
                  formatBytesCompact(sys.processRamBytes).c_str(),
                  formatBytesCompact(sys.systemRamTotalBytes).c_str());
#else
    std::snprintf(buf, sizeof(buf),
                  "Proc RAM: %s  (Peak: %s)",
                  formatBytesCompact(sys.processRamBytes).c_str(),
                  formatBytesCompact(sys.processPeakRamBytes).c_str());
#endif
    postBarLines.push_back({buf, textCol, false, false});
  }

#ifndef __EMSCRIPTEN__
  if (sys.hasSystemRam && sys.systemRamTotalBytes > 0) {
    const double pct =
        (static_cast<double>(sys.systemRamUsedBytes) / static_cast<double>(sys.systemRamTotalBytes)) * 100.0;
    std::snprintf(buf, sizeof(buf),
                  "Sys RAM: %s / %s (%.0f%%)",
                  formatBytesCompact(sys.systemRamUsedBytes).c_str(),
                  formatBytesCompact(sys.systemRamTotalBytes).c_str(),
                  pct);
    postBarLines.push_back({buf, dimCol, false, false});
  }
#endif

  std::snprintf(buf, sizeof(buf),
                "Project Assets: %s (%d buffers)",
                formatBytesCompact(in.uniqueLocalAssetsBytes).c_str(),
                in.localAssetCount);
  postBarLines.push_back({buf, dimCol, false, true});

  // GPU & VRAM
  postBarLines.push_back({"GPU & VRAM", titleCol, true, false});
  const std::string gpuShort = shortenGpuName(gpuInfo_.rendererName);
  const std::string backendShort = in.device ? std::string(in.device->backendName()) : std::string("RHI");
  std::snprintf(buf, sizeof(buf), "Device: %s (%s)", gpuShort.c_str(), backendShort.c_str());
  postBarLines.push_back({buf, textCol, false, false});

  if (sys.hasGpuUsage || sys.hasGpuTemp) {
    std::string line = "GPU Load: ";
    if (sys.hasGpuUsage) {
      char b[32];
      std::snprintf(b, sizeof(b), "%.0f%%", sys.gpuUsagePercent);
      line += b;
    } else {
      line += "n/a";
    }
    if (sys.hasGpuTemp) {
      char b[32];
      std::snprintf(b, sizeof(b), " | Temp: %.0f C", sys.gpuTempC);
      line += b;
    }
    if (!sys.gpuProbeSource.empty()) {
      line += " [" + sys.gpuProbeSource + "]";
    }
    postBarLines.push_back({std::move(line), textCol, false, false});
  }

  std::snprintf(buf, sizeof(buf), "VRAM: %s", vramSummary.c_str());
  postBarLines.push_back({buf, textCol, false, false});

  if (sys.hasProcessGpuVram) {
    std::snprintf(buf, sizeof(buf),
                  "Proc VRAM: %s / Budget %s",
                  formatBytesCompact(sys.processGpuVramBytes).c_str(),
                  formatBytesCompact(sys.gpuVramBudgetBytes).c_str());
    postBarLines.push_back({buf, dimCol, false, false});
  }

  std::snprintf(buf, sizeof(buf),
                "Tracked RHI: %s (Tex %u | RT %u | Shd %u | Buf %s)",
                formatBytesCompact(gpuMem_.trackedTextureBytes + gpuMem_.trackedBufferBytes).c_str(),
                gpuMem_.trackedTextureCount,
                gpuMem_.trackedRenderTargetCount,
                gpuMem_.trackedShaderCount,
                formatBytesCompact(gpuMem_.trackedBufferBytes).c_str());
  postBarLines.push_back({buf, dimCol, false, true});

  // Scene & Audio
  postBarLines.push_back({"SCENE & AUDIO", titleCol, true, false});
  std::snprintf(buf, sizeof(buf),
                "Render: %dx%d (%s of %dx%d) | %s",
                in.liveRenderW,
                in.liveRenderH,
                in.previewScaleLabel ? in.previewScaleLabel : "100%",
                in.projectW,
                in.projectH,
                pipeLabel);
  postBarLines.push_back({buf, textCol, false, false});

  std::snprintf(buf, sizeof(buf),
                "FXAA: %s | %s | Comps: %d/%d | Elems: %d | Draws: %d",
                in.fxaaEnabled ? "On" : "Off",
                in.vsyncLabel ? in.vsyncLabel : "VSync",
                stats ? stats->compositionsRendered : 0,
                in.totalCompositions,
                stats ? stats->elementsEvaluated : 0,
                stats ? stats->drawCalls : 0);
  postBarLines.push_back({buf, textCol, false, false});

  std::snprintf(buf, sizeof(buf),
                "Particles: %d (+%d Aux) | Videos: %d/%d | Glyphs: %d",
                stats ? stats->activeParticles : 0,
                stats ? stats->activeAuxParticles : 0,
                stats ? stats->activeVideoDecoders : 0,
                stats ? (stats->activeVideoDecoders + stats->offlineVideoDecoders) : 0,
                stats ? stats->cachedGlyphs : 0);
  postBarLines.push_back({buf, dimCol, false, false});

  if (in.audioLoaded) {
    std::snprintf(buf, sizeof(buf),
                  "Audio: %s %d Hz | Beat %.2f",
                  in.audioPlaying ? "Playing" : "Paused",
                  in.audioSampleRate,
                  stats ? stats->beat : 0.0f);
  } else {
    std::snprintf(buf, sizeof(buf),
                  "Audio: Unloaded | Beat %.2f",
                  stats ? stats->beat : 0.0f);
  }
  postBarLines.push_back({buf, dimCol, false, false});

  // Measure layout dimensions
  const ImVec2 pad(10.0f, 8.0f);
  const float lineGap = 2.0f;
  const float sepGap = 6.0f;
  const float graphH = showFrameGraph ? 42.0f : 0.0f;
  const float barH = 7.0f;
  const float blockGap = 6.0f;

  float contentW = 310.0f;
  auto measureList = [&](const std::vector<DetailLine>& list) -> float {
    float h = 0.0f;
    for (const auto& ln : list) {
      const ImVec2 sz = font->CalcTextSizeA(fontSize, 2000.0f, 0.0f, ln.text.c_str());
      contentW = std::max(contentW, sz.x);
      h += lineH + lineGap + (ln.isSeparatorAfter ? sepGap : 0.0f);
    }
    return h;
  };

  float contentH = measureList(preGraphLines);
  if (showFrameGraph) {
    contentH += graphH + blockGap;
  }
  contentH += barH + blockGap;
  contentH += measureList(postBarLines);
  if (!postBarLines.empty()) {
    contentH -= lineGap;
  }

  const ImVec2 panelSz(contentW + pad.x * 2.0f, contentH + pad.y * 2.0f);
  const ImVec2 pos = anchorPanelPos(corner, regionMin, regionSize, panelSz, 8.0f);

  dl->AddRectFilled(pos, ImVec2(pos.x + panelSz.x, pos.y + panelSz.y), bgCol, 6.0f);
  dl->AddRect(pos, ImVec2(pos.x + panelSz.x, pos.y + panelSz.y), borderCol, 6.0f);

  float curY = pos.y + pad.y;
  const float x0 = pos.x + pad.x;
  const float x1 = pos.x + panelSz.x - pad.x;

  auto drawList = [&](const std::vector<DetailLine>& list) {
    for (const auto& ln : list) {
      dl->AddText(font, fontSize, ImVec2(x0, curY), ln.color, ln.text.c_str());
      curY += lineH + lineGap;
      if (ln.isSeparatorAfter) {
        const float lineY = curY + (sepGap * 0.5f) - 1.0f;
        dl->AddLine(ImVec2(x0, lineY), ImVec2(x1, lineY), IM_COL32(72, 88, 118, 120), 1.0f);
        curY += sepGap;
      }
    }
  };

  drawList(preGraphLines);

  // Frame time sparkline graph
  if (showFrameGraph) {
    const ImVec2 gMin(x0, curY);
    const ImVec2 gMax(x1, curY + graphH);
    dl->AddRectFilled(gMin, gMax, IM_COL32(8, 10, 15, 220), 3.0f);
    dl->AddRect(gMin, gMax, IM_COL32(58, 74, 104, 140), 3.0f);

    const float maxScaleMs = std::max(36.0f, std::min(100.0f, summary.maxMs * 1.15f));
    auto drawGuide = [&](float msVal, ImU32 col) {
      if (msVal > 0.0f && msVal <= maxScaleMs) {
        const float t = msVal / maxScaleMs;
        const float gy = gMax.y - t * (graphH - 4.0f) - 2.0f;
        dl->AddLine(ImVec2(gMin.x + 2.0f, gy), ImVec2(gMax.x - 2.0f, gy), col, 1.0f);
      }
    };
    drawGuide(16.67f, IM_COL32(88, 190, 126, 95));
    drawGuide(33.33f, IM_COL32(236, 176, 78, 95));

    std::array<float, iota::core::FrameTimingHistory::kCapacity> graphSamples{};
    const size_t n = history_.orderedSamples(graphSamples);
    if (n >= 2) {
      const float stepX = (gMax.x - gMin.x - 4.0f) /
                          static_cast<float>(iota::core::FrameTimingHistory::kCapacity - 1u);
      const float offsetX = gMin.x + 2.0f +
                            static_cast<float>(iota::core::FrameTimingHistory::kCapacity - n) * stepX;
      for (size_t i = 1; i < n; ++i) {
        const float v0 = std::clamp(graphSamples[i - 1u] / maxScaleMs, 0.0f, 1.0f);
        const float v1 = std::clamp(graphSamples[i] / maxScaleMs, 0.0f, 1.0f);
        const float px0 = offsetX + static_cast<float>(i - 1u) * stepX;
        const float px1 = offsetX + static_cast<float>(i) * stepX;
        const float py0 = gMax.y - v0 * (graphH - 4.0f) - 2.0f;
        const float py1 = gMax.y - v1 * (graphH - 4.0f) - 2.0f;
        const ImU32 segCol =
            (graphSamples[i] > 33.33f)
                ? IM_COL32(246, 102, 102, 235)
                : ((graphSamples[i] > 16.8f) ? IM_COL32(246, 198, 92, 235) : IM_COL32(104, 224, 146, 235));
        dl->AddLine(ImVec2(px0, py0), ImVec2(px1, py1), segCol, 1.5f);
      }
    }
    curY += graphH + blockGap;
  }

  // Stacked pipeline timing bar (DSP | Scene CPU | UI | GPU)
  {
    const ImVec2 bMin(x0, curY);
    const ImVec2 bMax(x1, curY + barH);
    dl->AddRectFilled(bMin, bMax, IM_COL32(22, 27, 38, 220), 2.5f);
    const float totalSeg = std::max(0.01f, dspMs + sceneMs + uiMs + gpuMs);
    const float fullW = bMax.x - bMin.x;
    struct Seg {
      float ms;
      ImU32 col;
    };
    const std::array<Seg, 4> segs = {{{dspMs, accentCyan},
                                      {sceneMs, accentBlue},
                                      {uiMs, accentPurple},
                                      {gpuMs, accentAmber}}};
    float sx = bMin.x;
    for (const auto& sg : segs) {
      if (sg.ms <= 0.0f) continue;
      const float sw = (sg.ms / totalSeg) * fullW;
      if (sw >= 1.0f) {
        dl->AddRectFilled(ImVec2(sx, bMin.y), ImVec2(std::min(bMax.x, sx + sw), bMax.y), sg.col, 1.5f);
      }
      sx += sw;
    }
    curY += barH + blockGap;
  }

  drawList(postBarLines);
}

}  // namespace iota::studio
