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

#include "timeline_panel.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>

namespace iota::studio {

namespace {

constexpr uint64_t makeOwnerKey(int compIdx, int elemIdx) noexcept {
  return (static_cast<uint64_t>(static_cast<uint32_t>(compIdx)) << 32) |
         static_cast<uint64_t>(static_cast<uint32_t>(elemIdx));
}

const char* shortEasingLabel(iota::model::KeyframeEasing e) noexcept {
  switch (e) {
    case iota::model::KeyframeEasing::Hold: return "Hold";
    case iota::model::KeyframeEasing::EaseIn: return "In";
    case iota::model::KeyframeEasing::EaseOut: return "Out";
    case iota::model::KeyframeEasing::EaseInOut: return "I/O";
    case iota::model::KeyframeEasing::CubicBezier: return "Bez";
    case iota::model::KeyframeEasing::Linear:
    default:
      return "Lin";
  }
}

std::string formatTimecode(double sec) {
  const double s = std::max(0.0, sec);
  const int totalMs = static_cast<int>(std::llround(s * 100.0));
  const int cs = totalMs % 100;
  const int totalS = totalMs / 100;
  const int secs = totalS % 60;
  const int mins = totalS / 60;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02d:%02d.%02d", mins, secs, cs);
  return buf;
}

std::optional<int> parseCompRefUri(std::string_view uri) noexcept {
  constexpr std::string_view kPrefix = "composition:";
  if (uri.size() <= kPrefix.size()) return std::nullopt;
  for (size_t i = 0; i < kPrefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(uri[i])) != kPrefix[i]) {
      return std::nullopt;
    }
  }
  int v = 0;
  for (char c : uri.substr(kPrefix.size())) {
    if (c < '0' || c > '9') return std::nullopt;
    v = v * 10 + (c - '0');
  }
  return v;
}

ImU32 colorForElementBar(iota::model::ElementType t, bool selected, bool visible) noexcept {
  ImVec4 c(0.24f, 0.45f, 0.65f, 0.88f);
  switch (t) {
    case iota::model::ElementType::Image:
      c = ImVec4(0.20f, 0.48f, 0.72f, 0.88f);
      break;
    case iota::model::ElementType::Bars:
      c = ImVec4(0.18f, 0.60f, 0.56f, 0.88f);
      break;
    case iota::model::ElementType::Particles:
      c = ImVec4(0.68f, 0.44f, 0.18f, 0.88f);
      break;
    case iota::model::ElementType::Text:
    case iota::model::ElementType::StatText:
    case iota::model::ElementType::AppLogo:
      c = ImVec4(0.54f, 0.34f, 0.68f, 0.88f);
      break;
    case iota::model::ElementType::BlurEffect:
    case iota::model::ElementType::RgbSplitEffect:
    case iota::model::ElementType::MotionBlurEffect:
    case iota::model::ElementType::ShakeEffect:
    case iota::model::ElementType::TwitchEffect:
    case iota::model::ElementType::MirrorEffect:
      c = ImVec4(0.66f, 0.28f, 0.42f, 0.88f);
      break;
    case iota::model::ElementType::CustomShader:
      c = ImVec4(0.26f, 0.55f, 0.34f, 0.88f);
      break;
    default:
      c = ImVec4(0.30f, 0.33f, 0.38f, 0.65f);
      break;
  }
  if (!visible) {
    c.x *= 0.55f;
    c.y *= 0.55f;
    c.z *= 0.55f;
    c.w = 0.45f;
  }
  if (selected) {
    c.x = std::min(1.0f, c.x * 1.25f + 0.08f);
    c.y = std::min(1.0f, c.y * 1.25f + 0.08f);
    c.z = std::min(1.0f, c.z * 1.25f + 0.08f);
    c.w = std::min(1.0f, c.w + 0.10f);
  }
  return ImGui::ColorConvertFloat4ToU32(c);
}

ImU32 dotColorForElement(iota::model::ElementType t) noexcept {
  switch (t) {
    case iota::model::ElementType::AudioProvider:
    case iota::model::ElementType::SoundKeys:
      return IM_COL32(235, 195, 75, 255);
    case iota::model::ElementType::Bars:
      return IM_COL32(80, 225, 200, 255);
    case iota::model::ElementType::Particles:
      return IM_COL32(245, 165, 70, 255);
    case iota::model::ElementType::Text:
    case iota::model::ElementType::StatText:
    case iota::model::ElementType::AppLogo:
      return IM_COL32(200, 145, 255, 255);
    case iota::model::ElementType::BlurEffect:
    case iota::model::ElementType::RgbSplitEffect:
    case iota::model::ElementType::MotionBlurEffect:
    case iota::model::ElementType::ShakeEffect:
    case iota::model::ElementType::TwitchEffect:
    case iota::model::ElementType::MirrorEffect:
      return IM_COL32(245, 110, 155, 255);
    case iota::model::ElementType::CustomShader:
      return IM_COL32(115, 225, 140, 255);
    default:
      return IM_COL32(100, 185, 255, 255);
  }
}

double chooseNiceTickStep(double pixelsPerSec) noexcept {
  static constexpr double kSteps[] = {
      0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0};
  const double minPxBetweenMajors = 72.0;
  for (double step : kSteps) {
    if (step * pixelsPerSec >= minPxBetweenMajors) {
      return step;
    }
  }
  return 300.0;
}

double snapCandidateTime(double rawSec,
                         double playheadLocalSec,
                         double compDurationSec,
                         const iota::model::Composition& comp,
                         int ignoreElemIdx,
                         const TimelinePanelState& state) noexcept {
  if (!state.snapEnabled) {
    return std::max(0.0, rawSec);
  }
  const double thresholdSec = 8.0 / std::max(4.0, state.pixelsPerSec);
  double bestSec = std::max(0.0, rawSec);
  double bestDist = thresholdSec;

  auto trySnap = [&](double target) {
    if (target < 0.0) return;
    const double d = std::abs(rawSec - target);
    if (d < bestDist) {
      bestDist = d;
      bestSec = target;
    }
  };

  trySnap(0.0);
  trySnap(playheadLocalSec);
  trySnap(compDurationSec);

  if (state.showBeatGrid && state.bpm > 1.0f) {
    const double beatPeriod = 60.0 / static_cast<double>(state.bpm);
    const double rel = (rawSec - static_cast<double>(state.beatOffsetSec)) / beatPeriod;
    const double nearestBeat = static_cast<double>(state.beatOffsetSec) + std::round(rel) * beatPeriod;
    trySnap(nearestBeat);
  }

  for (int i = 0; i < static_cast<int>(comp.elements.size()); ++i) {
    if (i == ignoreElemIdx) continue;
    const auto& other = comp.elements[static_cast<size_t>(i)];
    if (!iota::model::elementSupportsTimelineTrim(other.type)) continue;
    const double oIn = std::max(0.0, static_cast<double>(other.props.getFloat("inPointSec", 0.0f)));
    const double oOut = static_cast<double>(other.props.getFloat("outPointSec", -1.0f));
    trySnap(oIn);
    if (oOut >= 0.0) {
      trySnap(oOut);
    }
  }

  return std::max(0.0, bestSec);
}

std::optional<int> findReferencedSubComp(const iota::model::Element& el, int compCount) noexcept {
  if (el.type == iota::model::ElementType::BlurEffect) {
    const int sIdx = el.props.getInt("sourceCompositionIndex", 1);
    if (sIdx > 0 && sIdx < compCount) return sIdx;
  }
  for (const char* key : {"customImage", "TargetImage", "targetImage", "MaskImage", "emitterLayer"}) {
    if (auto ref = parseCompRefUri(el.props.getString(key))) {
      if (*ref > 0 && *ref < compCount) return ref;
    }
  }
  return std::nullopt;
}

}  // namespace

void renderTimelinePanel(iota::model::Project& project,
                         iota::audio::AudioEngine& audio,
                         const iota::engine::RenderFrameStats& frameStats,
                         float& visOffsetMs,
                         HierarchyPanelState& hierarchyState,
                         TimelinePanelState& state,
                         TimelineActions& actions) {
  ImGui::Begin("Audio & Timeline");

  const int numComps = static_cast<int>(project.compositions.size());
  if (state.followHierarchyComp && hierarchyState.primaryCompIdx != state.lastSyncedSelectedCompIdx) {
    state.activeCompIdx = hierarchyState.primaryCompIdx;
    state.lastSyncedSelectedCompIdx = hierarchyState.primaryCompIdx;
  }
  if (numComps > 0) {
    state.activeCompIdx = std::clamp(state.activeCompIdx, 0, numComps - 1);
  } else {
    state.activeCompIdx = 0;
  }

  // Clamp selected keyframe indices safely
  if (state.selTrackIdx < 0 || state.selTrackIdx >= static_cast<int>(project.desktopTracks.size())) {
    state.selTrackIdx = -1;
    state.selKeyIdx = -1;
  } else {
    const int kCnt = static_cast<int>(project.desktopTracks[static_cast<size_t>(state.selTrackIdx)].keyframes.size());
    if (state.selKeyIdx < 0 || state.selKeyIdx >= kCnt) {
      state.selKeyIdx = (kCnt > 0) ? 0 : -1;
    }
  }

  // --- Compact Transport & Controls Row ---
  if (ImGui::SmallButton("Open Audio...")) {
    actions.requestOpenAudio = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton(audio.isPlaying() ? "Pause" : "Play")) {
    actions.requestPlayPause = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Stop")) {
    actions.requestStop = true;
  }
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  ImGui::SameLine();
  if (ImGui::SmallButton("Export MP4...")) {
    actions.requestExport = true;
  }
#endif

  const double globalPosSec = audio.currentTimeSeconds();
  const double audioDurSec = audio.durationSeconds();

  ImGui::SameLine();
  ImGui::Text("%s / %s",
              formatTimecode(globalPosSec).c_str(),
              formatTimecode(audioDurSec).c_str());

  ImGui::SameLine();
  float vol = audio.volume();
  ImGui::SetNextItemWidth(76.0f);
  if (ImGui::SliderFloat("##tl_vol", &vol, 0.0f, 1.2f, "Vol %.2f")) {
    audio.setVolume(vol);
  }

  ImGui::SameLine();
  ImGui::SetNextItemWidth(84.0f);
  ImGui::SliderFloat("##tl_off", &visOffsetMs, -250.0f, 250.0f, "%+.0f ms");

  ImGui::SameLine();
  ImGui::ProgressBar(std::clamp(frameStats.beat, 0.0f, 1.0f), ImVec2(56.0f, 0.0f), "Beat");

  ImGui::SameLine();
  ImGui::Checkbox("Snap", &state.snapEnabled);
  ImGui::SameLine();
  ImGui::Checkbox("Grid", &state.showBeatGrid);
  if (state.showBeatGrid) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(58.0f);
    ImGui::DragFloat("##tl_bpm", &state.bpm, 0.5f, 30.0f, 300.0f, "%.0f BPM");
  }
  ImGui::SameLine();
  ImGui::Checkbox("Curves", &state.showCurveEditor);
  ImGui::SameLine();
  ImGui::Checkbox("Spectrum", &state.showSpectrumMeter);

  ImGui::SameLine();
  if (ImGui::SmallButton("-##zoom_out")) {
    state.pixelsPerSec = std::clamp(state.pixelsPerSec * 0.78, 4.0, 400.0);
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("+##zoom_in")) {
    state.pixelsPerSec = std::clamp(state.pixelsPerSec * 1.28, 4.0, 400.0);
  }
  ImGui::SameLine();
  const bool requestFitZoom = ImGui::SmallButton("Fit");

  if (state.showSpectrumMeter && !frameStats.lastBars.empty()) {
    const float peakVal = *std::max_element(frameStats.lastBars.begin(), frameStats.lastBars.end());
    const float histMax = std::max(50.0f, peakVal * 1.15f);
    ImGui::PlotHistogram("##spectrum",
                         frameStats.lastBars.data(),
                         static_cast<int>(frameStats.lastBars.size()),
                         0,
                         nullptr,
                         0.0f,
                         histMax,
                         ImVec2(-FLT_MIN, 54.0f));
  }

  if (numComps <= 0) {
    ImGui::TextDisabled("No compositions in project.");
    ImGui::End();
    return;
  }

  // --- Per-Composition Tab Strip + Sub-Comp Start/Dur Controls ---
  if (ImGui::BeginTabBar("##comp_timeline_tabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) {
    for (int ci = 0; ci < numComps; ++ci) {
      const auto& comp = project.compositions[static_cast<size_t>(ci)];
      char tabLabel[128];
      std::snprintf(tabLabel, sizeof(tabLabel), "[%d] %s###tl_comp_%d", ci, comp.displayName.c_str(), ci);
      const ImGuiTabItemFlags flags = (ci == state.activeCompIdx) ? ImGuiTabItemFlags_SetSelected : 0;
      if (ImGui::BeginTabItem(tabLabel, nullptr, flags)) {
        if (ImGui::IsItemClicked() && state.activeCompIdx != ci) {
          state.activeCompIdx = ci;
          if (hierarchyState.primaryCompIdx != ci) {
            hierarchyState.selectComposition(ci);
            state.lastSyncedSelectedCompIdx = ci;
            actions.selectionChanged = true;
          }
        }
        ImGui::EndTabItem();
      } else if (ImGui::IsItemClicked()) {
        state.activeCompIdx = ci;
        if (hierarchyState.primaryCompIdx != ci) {
          hierarchyState.selectComposition(ci);
          state.lastSyncedSelectedCompIdx = ci;
          actions.selectionChanged = true;
        }
      }
    }
    ImGui::EndTabBar();
  }

  auto& activeComp = project.compositions[static_cast<size_t>(state.activeCompIdx)];
  float compStartFloat = std::max(0.0f, activeComp.props.getFloat("startOffsetSec", 0.0f));
  float compDurFloat = std::max(0.0f, activeComp.props.getFloat("durationSec", 0.0f));
  if (state.activeCompIdx > 0) {
    ImGui::TextDisabled("Sub-Comp Local Time:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0f);
    if (ImGui::DragFloat("Start (s)", &compStartFloat, 0.05f, 0.0f, 3600.0f, "%.2f")) {
      activeComp.props.setFloat("startOffsetSec", std::max(0.0f, compStartFloat), 0.0f, 3600.0f, "9_timeline");
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Adjust Sub-Comp Start Offset";
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0f);
    if (ImGui::DragFloat("Duration (s)", &compDurFloat, 0.05f, 0.0f, 3600.0f, "%.2f")) {
      activeComp.props.setFloat("durationSec", std::max(0.0f, compDurFloat), 0.0f, 3600.0f, "9_timeline");
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Adjust Sub-Comp Duration";
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("0.00 = auto (uses remaining audio track duration).");
    }
  }

  const double compStartSec = static_cast<double>(compStartFloat);
  const double compDurSec = (compDurFloat > 0.001f)
                                ? static_cast<double>(compDurFloat)
                                : std::max(10.0, audioDurSec - compStartSec);
  const double compLocalPosSec = globalPosSec - compStartSec;

  double maxLayerOutSec = compDurSec;
  for (const auto& el : activeComp.elements) {
    const double iPt = std::max(0.0, static_cast<double>(el.props.getFloat("inPointSec", 0.0f)));
    const double oPt = static_cast<double>(el.props.getFloat("outPointSec", -1.0f));
    maxLayerOutSec = std::max(maxLayerOutSec, (oPt >= 0.0) ? oPt : (iPt + 5.0));
  }
  for (const auto& tr : project.desktopTracks) {
    if (tr.compositionIndex == state.activeCompIdx && !tr.keyframes.empty()) {
      maxLayerOutSec = std::max(maxLayerOutSec, tr.keyframes.back().timeSec + 1.0);
    }
  }
  const double timelineSpanSec = std::max({10.0, audioDurSec, compDurSec, maxLayerOutSec});

  // --- Curve Editor Reserve Height ---
  const float curvePanelH = state.showCurveEditor ? 122.0f : 0.0f;
  const float availH = std::max(90.0f, ImGui::GetContentRegionAvail().y - curvePanelH);

  constexpr float kHeaderW = 240.0f;
  constexpr float kRulerH = 22.0f;
  const float waveformH = audio.hasTrack() ? 32.0f : 0.0f;
  constexpr float kRowH = 24.0f;
  constexpr float kSubRowH = 22.0f;

  // Gather tracks belonging to activeCompIdx (-1 for comp props, 0..N-1 for elements)
  std::vector<int> compPropTracks;
  const int nElems = static_cast<int>(activeComp.elements.size());
  std::vector<std::vector<int>> elemPropTracks(static_cast<size_t>(nElems));
  for (int ti = 0; ti < static_cast<int>(project.desktopTracks.size()); ++ti) {
    const auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
    if (tr.compositionIndex != state.activeCompIdx) continue;
    if (tr.elementIndex == -1) {
      compPropTracks.push_back(ti);
    } else if (tr.elementIndex >= 0 && tr.elementIndex < nElems) {
      elemPropTracks[static_cast<size_t>(tr.elementIndex)].push_back(ti);
    }
  }

  const bool hasCompRow = !compPropTracks.empty();
  const bool compRowExpanded =
      hasCompRow && state.expandedOwners.count(makeOwnerKey(state.activeCompIdx, -1)) > 0;

  // Compute total content height ahead of drawing so grid lines span full height cleanly
  float totalRowsH = 0.0f;
  if (hasCompRow) {
    totalRowsH += kRowH;
    if (compRowExpanded) totalRowsH += static_cast<float>(compPropTracks.size()) * kSubRowH;
  }
  for (int ei = 0; ei < nElems; ++ei) {
    totalRowsH += kRowH;
    const auto& trList = elemPropTracks[static_cast<size_t>(ei)];
    if (!trList.empty() && state.expandedOwners.count(makeOwnerKey(state.activeCompIdx, ei)) > 0) {
      totalRowsH += static_cast<float>(trList.size()) * kSubRowH;
    }
  }

  int delTrackIdx = -1;
  int ctxClipElem = -1;
  bool openKeyPopup = false;

  if (ImGui::BeginChild("##timeline_split_scroll", ImVec2(-FLT_MIN, availH), ImGuiChildFlags_Borders,
                        ImGuiWindowFlags_HorizontalScrollbar)) {
    const ImVec2 winPos = ImGui::GetCursorScreenPos();
    const float totalW = std::max(kHeaderW + 140.0f, ImGui::GetContentRegionAvail().x);
    const float trackW = totalW - kHeaderW;

    if (requestFitZoom) {
      state.viewStartSec = 0.0;
      state.pixelsPerSec = std::clamp((trackW - 16.0) / std::max(1.0, timelineSpanSec), 4.0, 400.0);
    }

    const float contentH = kRulerH + waveformH + std::max(kRowH, totalRowsH) + 8.0f;
    const float trackX0 = winPos.x + kHeaderW;
    const float trackX1 = winPos.x + totalW;

    auto secToX = [&](double localSec) -> float {
      return trackX0 + static_cast<float>((localSec - state.viewStartSec) * state.pixelsPerSec);
    };
    auto xToSec = [&](float screenX) -> double {
      return state.viewStartSec + static_cast<double>(screenX - trackX0) / std::max(1.0, state.pixelsPerSec);
    };

    const double viewEndSec = state.viewStartSec + static_cast<double>(trackW) / std::max(1.0, state.pixelsPerSec);

    const ImVec2 mousePos = ImGui::GetMousePos();
    const bool overCanvas = (mousePos.x >= trackX0 && mousePos.x <= trackX1 &&
                             mousePos.y >= winPos.y && mousePos.y <= winPos.y + contentH);
    if (overCanvas && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
      const ImGuiIO& io = ImGui::GetIO();
      if (io.MouseWheel != 0.0f) {
        if (io.KeyCtrl) {
          const double anchorSec = xToSec(mousePos.x);
          const double factor = (io.MouseWheel > 0.0f) ? 1.18 : 0.85;
          state.pixelsPerSec = std::clamp(state.pixelsPerSec * factor, 4.0, 400.0);
          state.viewStartSec = std::max(0.0, anchorSec - static_cast<double>(mousePos.x - trackX0) / state.pixelsPerSec);
        } else if (io.KeyShift || io.MouseWheelH != 0.0f) {
          const float delta = (io.MouseWheelH != 0.0f) ? io.MouseWheelH : io.MouseWheel;
          const double shiftSec = -static_cast<double>(delta) * (40.0 / state.pixelsPerSec);
          state.viewStartSec = std::max(0.0, state.viewStartSec + shiftSec);
        }
      }
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        state.dragKind = TimelinePanelState::DragKind::Pan;
        state.dragStartMouseX = mousePos.x;
        state.dragInitViewStartSec = state.viewStartSec;
      }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(winPos, ImVec2(trackX0, winPos.y + contentH), IM_COL32(22, 25, 31, 255));
    dl->AddRectFilled(ImVec2(trackX0, winPos.y), ImVec2(trackX1, winPos.y + contentH), IM_COL32(16, 19, 24, 255));
    dl->AddLine(ImVec2(trackX0, winPos.y), ImVec2(trackX0, winPos.y + contentH), IM_COL32(55, 65, 82, 255), 1.0f);

    dl->PushClipRect(ImVec2(trackX0, winPos.y), ImVec2(trackX1, winPos.y + contentH), true);
    dl->AddRectFilled(ImVec2(trackX0, winPos.y), ImVec2(trackX1, winPos.y + kRulerH), IM_COL32(28, 33, 42, 255));
    dl->AddLine(ImVec2(trackX0, winPos.y + kRulerH), ImVec2(trackX1, winPos.y + kRulerH), IM_COL32(60, 70, 88, 255));

    if (state.showBeatGrid && state.bpm > 1.0f) {
      const double period = 60.0 / static_cast<double>(state.bpm);
      const double firstBeat =
          static_cast<double>(state.beatOffsetSec) +
          std::floor((state.viewStartSec - static_cast<double>(state.beatOffsetSec)) / period) * period;
      int guard = 0;
      for (double bt = firstBeat; bt <= viewEndSec + period && guard < 1500; bt += period, ++guard) {
        if (bt < 0.0) continue;
        const float bx = secToX(bt);
        const bool isBar = ((guard % 4) == 0);
        dl->AddLine(ImVec2(bx, winPos.y + kRulerH),
                    ImVec2(bx, winPos.y + contentH),
                    isBar ? IM_COL32(62, 78, 102, 130) : IM_COL32(45, 56, 72, 80));
      }
    }

    const double tickStep = chooseNiceTickStep(state.pixelsPerSec);
    const double firstTick = std::max(0.0, std::floor(state.viewStartSec / tickStep) * tickStep);
    for (double t = firstTick; t <= viewEndSec + tickStep; t += tickStep) {
      const float tx = secToX(t);
      dl->AddLine(ImVec2(tx, winPos.y + kRulerH - 9.0f), ImVec2(tx, winPos.y + kRulerH), IM_COL32(165, 180, 200, 220));
      dl->AddLine(ImVec2(tx, winPos.y + kRulerH), ImVec2(tx, winPos.y + contentH), IM_COL32(36, 42, 52, 120));
      const std::string lbl = formatTimecode(t);
      dl->AddText(ImVec2(tx + 3.0f, winPos.y + 3.0f), IM_COL32(190, 202, 220, 255), lbl.c_str());

      const double subStep = tickStep * 0.25;
      for (int s = 1; s < 4; ++s) {
        const float sx = secToX(t + subStep * s);
        dl->AddLine(ImVec2(sx, winPos.y + kRulerH - 4.0f), ImVec2(sx, winPos.y + kRulerH), IM_COL32(110, 125, 145, 140));
      }
    }

    const float waveY0 = winPos.y + kRulerH;
    const float waveY1 = waveY0 + waveformH;
    if (audio.hasTrack()) {
      dl->AddRectFilled(ImVec2(trackX0, waveY0), ImVec2(trackX1, waveY1), IM_COL32(18, 24, 32, 255));
      const float waveMidY = 0.5f * (waveY0 + waveY1);
      const float waveHalfH = waveformH * 0.44f;
      const int bins = std::clamp(static_cast<int>(trackW * 0.5f), 32, 1024);
      audio.sampleWaveformPeaks(state.viewStartSec + compStartSec, viewEndSec + compStartSec, bins, state.waveformCache);
      const float binW = trackW / static_cast<float>(std::max(1, bins));
      for (int b = 0; b < bins; ++b) {
        const float x = trackX0 + static_cast<float>(b) * binW;
        const auto& pk = state.waveformCache[static_cast<size_t>(b)];
        const float yTop = waveMidY - std::clamp(pk.maxVal, -1.0f, 1.0f) * waveHalfH;
        const float yBot = waveMidY - std::clamp(pk.minVal, -1.0f, 1.0f) * waveHalfH;
        const float yLo = std::min(yTop, yBot);
        const float yHi = std::max(yTop, yBot);
        if (yHi - yLo < 1.0f) {
          dl->AddLine(ImVec2(x, waveMidY), ImVec2(x + std::max(1.0f, binW), waveMidY), IM_COL32(55, 145, 190, 180));
        } else {
          dl->AddRectFilled(ImVec2(x, yLo), ImVec2(x + std::max(1.2f, binW), yHi), IM_COL32(68, 175, 225, 210));
        }
      }
      dl->AddLine(ImVec2(trackX0, waveY1), ImVec2(trackX1, waveY1), IM_COL32(48, 56, 70, 255));
    }
    dl->PopClipRect();

    dl->AddRectFilled(winPos, ImVec2(trackX0, winPos.y + kRulerH), IM_COL32(28, 33, 42, 255));
    dl->AddText(ImVec2(winPos.x + 8.0f, winPos.y + 4.0f), IM_COL32(185, 198, 218, 255), "Layer / Property");
    if (audio.hasTrack()) {
      dl->AddRectFilled(ImVec2(winPos.x, waveY0), ImVec2(trackX0, waveY1), IM_COL32(20, 26, 35, 255));
      std::string title = audio.currentTitle();
      if (title.empty()) title = "Audio Track";
      dl->AddText(ImVec2(winPos.x + 8.0f, waveY0 + 8.0f), IM_COL32(105, 205, 240, 255), title.c_str());
      dl->AddLine(ImVec2(winPos.x, waveY1), ImVec2(trackX0, waveY1), IM_COL32(48, 56, 70, 255));
    }

    ImGui::SetCursorScreenPos(ImVec2(trackX0, winPos.y));
    ImGui::InvisibleButton("##ruler_scrub", ImVec2(std::max(1.0f, trackW), kRulerH + waveformH));
    if (ImGui::IsItemActivated()) {
      state.dragKind = TimelinePanelState::DragKind::Playhead;
      const double localSec = snapCandidateTime(
          xToSec(mousePos.x), compLocalPosSec, compDurSec, activeComp, -1, state);
      const double gTarget = std::clamp(localSec + compStartSec, 0.0, std::max(0.1, audioDurSec > 0.0 ? audioDurSec : timelineSpanSec));
      actions.requestSeek = true;
      actions.seekTargetSec = gTarget;
      actions.seekCommitResetSim = true;
      state.dragLastSeekSec = gTarget;
    }

    // Helper to render animated property dope-sheet sub-rows
    float cursorY = waveY1;
    auto drawPropertySubRows = [&](const std::vector<int>& trackIndices) {
      for (int ti : trackIndices) {
        auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
        const float sy0 = cursorY;
        const float sy1 = sy0 + kSubRowH;
        const float midY = 0.5f * (sy0 + sy1);
        cursorY = sy1;

        const bool rowHasSel = (state.selTrackIdx == ti);
        dl->AddRectFilled(ImVec2(winPos.x, sy0), ImVec2(trackX0 - 1.0f, sy1),
                          rowHasSel ? IM_COL32(30, 42, 58, 255) : IM_COL32(18, 21, 26, 255));
        dl->AddRectFilled(ImVec2(trackX0 + 1.0f, sy0), ImVec2(trackX1, sy1),
                          rowHasSel ? IM_COL32(22, 30, 42, 200) : IM_COL32(14, 17, 22, 255));
        dl->AddLine(ImVec2(winPos.x, sy1), ImVec2(trackX1, sy1), IM_COL32(30, 35, 44, 200));

        ImGui::PushID(10000 + ti);
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + 28.0f, sy0 + 2.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.85f, 0.96f, 1.0f));
        ImGui::TextUnformatted(tr.propertyPath.c_str());
        ImGui::PopStyleColor();

        // Compact controls aligned to right side of header: [<] [>] [Ease] [x]
        const float ctrlX = trackX0 - 102.0f;
        ImGui::SetCursorScreenPos(ImVec2(ctrlX, sy0 + 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
        if (ImGui::SmallButton("<##pk")) {
          for (int k = static_cast<int>(tr.keyframes.size()) - 1; k >= 0; --k) {
            if (tr.keyframes[static_cast<size_t>(k)].timeSec < compLocalPosSec - 0.01) {
              state.selTrackIdx = ti;
              state.selKeyIdx = k;
              actions.requestSeek = true;
              actions.seekTargetSec = std::max(0.0, tr.keyframes[static_cast<size_t>(k)].timeSec + compStartSec);
              actions.seekCommitResetSim = true;
              break;
            }
          }
        }
        ImGui::SameLine(0.0f, 2.0f);
        if (ImGui::SmallButton(">##nk")) {
          for (int k = 0; k < static_cast<int>(tr.keyframes.size()); ++k) {
            if (tr.keyframes[static_cast<size_t>(k)].timeSec > compLocalPosSec + 0.01) {
              state.selTrackIdx = ti;
              state.selKeyIdx = k;
              actions.requestSeek = true;
              actions.seekTargetSec = std::max(0.0, tr.keyframes[static_cast<size_t>(k)].timeSec + compStartSec);
              actions.seekCommitResetSim = true;
              break;
            }
          }
        }
        ImGui::SameLine(0.0f, 2.0f);
        const auto activeEase = (state.selTrackIdx == ti && state.selKeyIdx >= 0 &&
                                 state.selKeyIdx < static_cast<int>(tr.keyframes.size()))
                                    ? tr.keyframes[static_cast<size_t>(state.selKeyIdx)].easing
                                    : (tr.keyframes.empty() ? iota::model::KeyframeEasing::Linear
                                                            : tr.keyframes.front().easing);
        if (ImGui::SmallButton(shortEasingLabel(activeEase))) {
          const int nextE = (static_cast<int>(activeEase) + 1) % 6;
          const auto newEase = static_cast<iota::model::KeyframeEasing>(nextE);
          if (state.selTrackIdx == ti && state.selKeyIdx >= 0 &&
              state.selKeyIdx < static_cast<int>(tr.keyframes.size())) {
            tr.keyframes[static_cast<size_t>(state.selKeyIdx)].easing = newEase;
          } else {
            for (auto& kf : tr.keyframes) kf.easing = newEase;
          }
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Change Keyframe Easing";
        }
        ImGui::SameLine(0.0f, 2.0f);
        if (ImGui::SmallButton("x##deltr")) {
          delTrackIdx = ti;
        }
        ImGui::PopStyleVar();

        // Keyframe diamonds on right lane
        dl->PushClipRect(ImVec2(trackX0, sy0), ImVec2(trackX1, sy1), true);
        dl->AddLine(ImVec2(trackX0, midY), ImVec2(trackX1, midY), IM_COL32(42, 50, 62, 160));
        for (int ki = 0; ki < static_cast<int>(tr.keyframes.size()); ++ki) {
          const auto& kf = tr.keyframes[static_cast<size_t>(ki)];
          const float kx = secToX(kf.timeSec);
          if (kx < trackX0 - 8.0f || kx > trackX1 + 8.0f) continue;
          const bool kSel = (state.selTrackIdx == ti && state.selKeyIdx == ki);
          const ImU32 kCol = kSel ? IM_COL32(95, 220, 255, 255) : IM_COL32(250, 208, 68, 255);
          const float r = kSel ? 5.5f : 4.5f;
          dl->AddQuadFilled(ImVec2(kx, midY - r), ImVec2(kx + r, midY),
                            ImVec2(kx, midY + r), ImVec2(kx - r, midY), kCol);
          dl->AddQuad(ImVec2(kx, midY - r), ImVec2(kx + r, midY),
                      ImVec2(kx, midY + r), ImVec2(kx - r, midY),
                      kSel ? IM_COL32(255, 255, 255, 255) : IM_COL32(25, 20, 10, 220));

          ImGui::PushID(ki);
          ImGui::SetCursorScreenPos(ImVec2(kx - 6.0f, sy0 + 2.0f));
          ImGui::InvisibleButton("##kf_hit", ImVec2(12.0f, kSubRowH - 4.0f));
          if (ImGui::IsItemHovered() && ImGui::GetIO().MouseDown[0] == false) {
            ImGui::SetTooltip("%.2fs (%s)", kf.timeSec,
                              std::string(iota::model::keyframeEasingToString(kf.easing)).c_str());
          }
          if (ImGui::IsItemActivated()) {
            state.selTrackIdx = ti;
            state.selKeyIdx = ki;
            state.dragKind = TimelinePanelState::DragKind::Keyframe;
            state.dragTrackIdx = ti;
            state.dragKeyIdx = ki;
            state.dragStartMouseX = mousePos.x;
            state.dragInitKeyTimeSec = kf.timeSec;
            state.dragMutated = false;
          }
          if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            state.selTrackIdx = ti;
            state.selKeyIdx = ki;
            openKeyPopup = true;
          }
          ImGui::PopID();
        }
        dl->PopClipRect();
        ImGui::PopID();
      }
    };

    // --- Comp Properties Expandable Row (when comp has keyframes) ---
    if (hasCompRow) {
      const float ry0 = cursorY;
      const float ry1 = ry0 + kRowH;
      cursorY = ry1;
      const uint64_t compOwnerKey = makeOwnerKey(state.activeCompIdx, -1);
      const bool cSel = (hierarchyState.primaryCompIdx == state.activeCompIdx && hierarchyState.primaryElemIdx == -1);
      dl->AddRectFilled(ImVec2(winPos.x, ry0), ImVec2(trackX0 - 1.0f, ry1),
                        cSel ? IM_COL32(42, 62, 90, 140) : IM_COL32(24, 29, 38, 255));
      dl->AddRectFilled(ImVec2(trackX0 + 1.0f, ry0), ImVec2(trackX1, ry1), IM_COL32(20, 25, 33, 255));
      dl->AddLine(ImVec2(winPos.x, ry1), ImVec2(trackX1, ry1), IM_COL32(38, 46, 58, 200));

      ImGui::PushID(-1);
      ImGui::SetCursorScreenPos(ImVec2(winPos.x + 6.0f, ry0 + 2.0f));
      if (ImGui::SmallButton(compRowExpanded ? "v##exp" : ">##exp")) {
        if (compRowExpanded) state.expandedOwners.erase(compOwnerKey);
        else state.expandedOwners.insert(compOwnerKey);
      }
      ImGui::SetCursorScreenPos(ImVec2(winPos.x + 30.0f, ry0 + 2.0f));
      char cLbl[64];
      std::snprintf(cLbl, sizeof(cLbl), "Comp %d Properties (%zu)", state.activeCompIdx, compPropTracks.size());
      if (ImGui::Selectable(cLbl, cSel, 0, ImVec2(kHeaderW - 36.0f, kRowH - 4.0f))) {
        hierarchyState.selectComposition(state.activeCompIdx);
        actions.selectionChanged = true;
      }
      dl->PushClipRect(ImVec2(trackX0, ry0), ImVec2(trackX1, ry1), true);
      for (int ti : compPropTracks) {
        for (const auto& kf : project.desktopTracks[static_cast<size_t>(ti)].keyframes) {
          const float kx = secToX(kf.timeSec);
          if (kx < trackX0 - 4.0f || kx > trackX1 + 4.0f) continue;
          const float ky = 0.5f * (ry0 + ry1);
          dl->AddQuadFilled(ImVec2(kx, ky - 4.0f), ImVec2(kx + 4.0f, ky),
                            ImVec2(kx, ky + 4.0f), ImVec2(kx - 4.0f, ky), IM_COL32(250, 208, 68, 245));
        }
      }
      dl->PopClipRect();
      ImGui::PopID();

      if (compRowExpanded) {
        drawPropertySubRows(compPropTracks);
      }
    }

    // --- Layer Rows ---
    for (int ei = 0; ei < nElems; ++ei) {
      auto& el = activeComp.elements[static_cast<size_t>(ei)];
      const float rowY0 = cursorY;
      const float rowY1 = rowY0 + kRowH;
      cursorY = rowY1;

      const bool selected = hierarchyState.isElementSelected(state.activeCompIdx, ei);
      const bool trimmable = iota::model::elementSupportsTimelineTrim(el.type);
      bool vis = el.props.getBool("visible", true);
      const auto& trList = elemPropTracks[static_cast<size_t>(ei)];
      const uint64_t ownerKey = makeOwnerKey(state.activeCompIdx, ei);
      const bool expanded = !trList.empty() && state.expandedOwners.count(ownerKey) > 0;

      const ImU32 rowBg = selected
                              ? IM_COL32(42, 62, 90, 140)
                              : ((ei % 2 == 0) ? IM_COL32(20, 24, 30, 255) : IM_COL32(23, 27, 34, 255));
      dl->AddRectFilled(ImVec2(winPos.x, rowY0), ImVec2(trackX0 - 1.0f, rowY1), rowBg);
      dl->AddRectFilled(ImVec2(trackX0 + 1.0f, rowY0), ImVec2(trackX1, rowY1),
                        selected ? IM_COL32(30, 44, 62, 160) : IM_COL32(18, 21, 27, 255));
      dl->AddLine(ImVec2(winPos.x, rowY1), ImVec2(trackX1, rowY1), IM_COL32(36, 42, 52, 200));

      ImGui::PushID(ei);
      if (!trList.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + 4.0f, rowY0 + 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
        if (ImGui::SmallButton(expanded ? "v##exp" : ">##exp")) {
          if (expanded) state.expandedOwners.erase(ownerKey);
          else state.expandedOwners.insert(ownerKey);
        }
        ImGui::PopStyleVar();
      }
      if (el.type != iota::model::ElementType::AudioProvider) {
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + 23.0f, rowY0 + 3.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 1.0f));
        if (ImGui::Checkbox("##vis", &vis)) {
          el.props.setBool("visible", vis, "0_general",
                           el.type == iota::model::ElementType::AppLogo ? "pb" : "b");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = vis ? "Show Layer" : "Hide Layer";
        }
        ImGui::PopStyleVar();
      }
      dl->AddCircleFilled(ImVec2(winPos.x + 47.0f, rowY0 + kRowH * 0.5f), 4.0f, dotColorForElement(el.type));

      ImGui::SetCursorScreenPos(ImVec2(winPos.x + 56.0f, rowY0 + 2.0f));
      if (ImGui::Selectable(el.displayName.c_str(), selected, 0, ImVec2(kHeaderW - 62.0f, kRowH - 4.0f))) {
        hierarchyState.selectSingleElement(state.activeCompIdx, ei);
        state.lastSyncedSelectedCompIdx = state.activeCompIdx;
        actions.selectionChanged = true;
      }

      dl->PushClipRect(ImVec2(trackX0, rowY0), ImVec2(trackX1, rowY1), true);
      if (!trList.empty() && !trimmable) {
        for (int ti : trList) {
          for (const auto& kf : project.desktopTracks[static_cast<size_t>(ti)].keyframes) {
            const float kx = secToX(kf.timeSec);
            if (kx < trackX0 - 4.0f || kx > trackX1 + 4.0f) continue;
            const float ky = 0.5f * (rowY0 + rowY1);
            dl->AddQuadFilled(ImVec2(kx, ky - 4.0f), ImVec2(kx + 4.0f, ky),
                              ImVec2(kx, ky + 4.0f), ImVec2(kx - 4.0f, ky), IM_COL32(250, 208, 68, 245));
          }
        }
      }
      if (!trimmable) {
        const float bx0 = std::max(trackX0, secToX(0.0));
        const float bx1 = std::min(trackX1, secToX(compDurSec));
        if (bx1 > bx0 + 2.0f) {
          dl->AddRectFilled(ImVec2(bx0, rowY0 + 4.0f), ImVec2(bx1, rowY1 - 4.0f), IM_COL32(65, 68, 76, 120), 3.0f);
          dl->AddText(ImVec2(bx0 + 6.0f, rowY0 + 5.0f), IM_COL32(180, 185, 195, 190), "Global Audio Analysis");
        }
      } else {
        const float inPt = std::max(0.0f, el.props.getFloat("inPointSec", 0.0f));
        const float outPtRaw = el.props.getFloat("outPointSec", -1.0f);
        const bool outUnbounded = (outPtRaw < 0.0f);
        const double effOutSec = outUnbounded ? compDurSec : std::max(static_cast<double>(inPt) + 0.05, static_cast<double>(outPtRaw));
        const float fadeIn = std::max(0.0f, el.props.getFloat("fadeInSec", 0.0f));
        const float fadeOut = std::max(0.0f, el.props.getFloat("fadeOutSec", 0.0f));

        const float rawX0 = secToX(static_cast<double>(inPt));
        const float rawX1 = secToX(effOutSec);
        const float visX0 = std::max(trackX0, rawX0);
        const float visX1 = std::min(trackX1, rawX1);
        const float barY0 = rowY0 + 3.0f;
        const float barY1 = rowY1 - 3.0f;

        if (visX1 > visX0 + 1.0f) {
          const ImU32 barCol = colorForElementBar(el.type, selected, vis);
          dl->AddRectFilled(ImVec2(visX0, barY0), ImVec2(visX1, barY1), barCol, 3.0f);
          dl->AddRect(ImVec2(visX0, barY0), ImVec2(visX1, barY1),
                      selected ? IM_COL32(130, 215, 255, 255) : IM_COL32(15, 18, 24, 180), 3.0f);

          if (fadeIn > 0.01f) {
            const float fX = std::min(visX1, secToX(static_cast<double>(inPt) + static_cast<double>(fadeIn)));
            if (fX > rawX0 + 2.0f && rawX0 >= trackX0 - 400.0f) {
              dl->AddTriangleFilled(ImVec2(rawX0, barY0), ImVec2(fX, barY0), ImVec2(rawX0, barY1),
                                    IM_COL32(12, 16, 22, 130));
            }
          }
          if (fadeOut > 0.01f) {
            const float fX = std::max(visX0, secToX(effOutSec - static_cast<double>(fadeOut)));
            if (rawX1 > fX + 2.0f && rawX1 <= trackX1 + 400.0f) {
              dl->AddTriangleFilled(ImVec2(fX, barY0), ImVec2(rawX1, barY0), ImVec2(rawX1, barY1),
                                    IM_COL32(12, 16, 22, 130));
            }
          }

          if (rawX0 >= trackX0 - 2.0f && rawX0 <= trackX1) {
            dl->AddRectFilled(ImVec2(rawX0, barY0), ImVec2(std::min(visX1, rawX0 + 5.0f), barY1),
                              IM_COL32(230, 240, 255, 175), 2.0f);
          }
          if (rawX1 >= trackX0 && rawX1 <= trackX1 + 2.0f) {
            dl->AddRectFilled(ImVec2(std::max(visX0, rawX1 - 5.0f), barY0), ImVec2(rawX1, barY1),
                              outUnbounded ? IM_COL32(170, 190, 215, 110) : IM_COL32(230, 240, 255, 195), 2.0f);
          }

          for (int ti : trList) {
            for (const auto& kf : project.desktopTracks[static_cast<size_t>(ti)].keyframes) {
              const float kx = secToX(kf.timeSec);
              if (kx < trackX0 - 4.0f || kx > trackX1 + 4.0f) continue;
              const float ky = 0.5f * (barY0 + barY1);
              dl->AddQuadFilled(ImVec2(kx, ky - 4.0f), ImVec2(kx + 4.0f, ky),
                                ImVec2(kx, ky + 4.0f), ImVec2(kx - 4.0f, ky),
                                IM_COL32(250, 208, 68, 245));
            }
          }

          if (visX1 - visX0 > 38.0f) {
            dl->AddText(ImVec2(visX0 + 8.0f, barY0 + 2.0f), IM_COL32(242, 247, 255, vis ? 235 : 140),
                        el.displayName.c_str());
          }
        }

        constexpr float kHandleW = 7.0f;
        if (visX1 > visX0 + 2.0f) {
          const float ix0 = std::max(trackX0, rawX0 - 2.0f);
          const float ix1 = std::min(trackX1, rawX1 + 2.0f);
          const float iw = std::max(4.0f, ix1 - ix0);

          if (rawX0 >= trackX0 - 4.0f && rawX0 <= trackX1 + 4.0f) {
            ImGui::SetCursorScreenPos(ImVec2(ix0, barY0));
            ImGui::InvisibleButton("##trim_l", ImVec2(std::min(kHandleW, iw), barY1 - barY0));
            if (ImGui::IsItemHovered() ||
                (state.dragKind == TimelinePanelState::DragKind::TrimLeft && state.dragElemIdx == ei)) {
              ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            if (ImGui::IsItemActivated()) {
              state.dragKind = TimelinePanelState::DragKind::TrimLeft;
              state.dragCompIdx = state.activeCompIdx;
              state.dragElemIdx = ei;
              state.dragStartMouseX = mousePos.x;
              state.dragInitInSec = static_cast<double>(inPt);
              state.dragInitOutSec = static_cast<double>(outPtRaw);
              state.dragMutated = false;
              hierarchyState.selectSingleElement(state.activeCompIdx, ei);
              actions.selectionChanged = true;
            }
          }

          if (rawX1 >= trackX0 - 4.0f && rawX1 <= trackX1 + 4.0f) {
            const float rx0 = std::max(ix0, ix1 - std::min(kHandleW, iw));
            ImGui::SetCursorScreenPos(ImVec2(rx0, barY0));
            ImGui::InvisibleButton("##trim_r", ImVec2(std::max(4.0f, ix1 - rx0), barY1 - barY0));
            if (ImGui::IsItemHovered() ||
                (state.dragKind == TimelinePanelState::DragKind::TrimRight && state.dragElemIdx == ei)) {
              ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
              el.props.setFloat("outPointSec", -1.0f, -1.0f, 3600.0f, "9_timeline");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Reset Out-Point (Full Track)";
              state.dragKind = TimelinePanelState::DragKind::None;
            } else if (ImGui::IsItemActivated()) {
              state.dragKind = TimelinePanelState::DragKind::TrimRight;
              state.dragCompIdx = state.activeCompIdx;
              state.dragElemIdx = ei;
              state.dragStartMouseX = mousePos.x;
              state.dragInitInSec = static_cast<double>(inPt);
              state.dragInitOutSec = (outPtRaw < 0.0f) ? effOutSec : static_cast<double>(outPtRaw);
              state.dragMutated = false;
              hierarchyState.selectSingleElement(state.activeCompIdx, ei);
              actions.selectionChanged = true;
            }
          }

          const float bxStart = ix0 + ((rawX0 >= trackX0 - 4.0f) ? std::min(kHandleW, iw * 0.25f) : 0.0f);
          const float bxEnd = ix1 - ((rawX1 <= trackX1 + 4.0f) ? std::min(kHandleW, iw * 0.25f) : 0.0f);
          if (bxEnd > bxStart + 2.0f) {
            ImGui::SetCursorScreenPos(ImVec2(bxStart, barY0));
            ImGui::InvisibleButton("##clip_body", ImVec2(bxEnd - bxStart, barY1 - barY0));
            if (ImGui::IsItemActivated()) {
              state.dragKind = TimelinePanelState::DragKind::ClipBody;
              state.dragCompIdx = state.activeCompIdx;
              state.dragElemIdx = ei;
              state.dragStartMouseX = mousePos.x;
              state.dragInitInSec = static_cast<double>(inPt);
              state.dragInitOutSec = static_cast<double>(outPtRaw);
              state.dragMutated = false;
              hierarchyState.selectSingleElement(state.activeCompIdx, ei);
              actions.selectionChanged = true;
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
              hierarchyState.selectSingleElement(state.activeCompIdx, ei);
              actions.selectionChanged = true;
              ctxClipElem = ei;
            }
          }
        }
      }
      dl->PopClipRect();
      ImGui::PopID();

      if (expanded) {
        drawPropertySubRows(trList);
      }
    }

    if (ctxClipElem >= 0) {
      ImGui::OpenPopup("##tl_clip_ctx");
    }
    if (ImGui::BeginPopup("##tl_clip_ctx")) {
      const int ce = hierarchyState.primaryElemIdx;
      if (hierarchyState.primaryCompIdx == state.activeCompIdx && ce >= 0 && ce < nElems) {
        auto& cel = activeComp.elements[static_cast<size_t>(ce)];
        const float playLocalF = static_cast<float>(std::max(0.0, compLocalPosSec));
        const float curIn = std::max(0.0f, cel.props.getFloat("inPointSec", 0.0f));
        const float curOut = cel.props.getFloat("outPointSec", -1.0f);

        if (ImGui::MenuItem("Set In-Point to Playhead")) {
          const float newIn = (curOut >= 0.0f) ? std::min(playLocalF, std::max(0.0f, curOut - 0.05f)) : playLocalF;
          cel.props.setFloat("inPointSec", newIn, 0.0f, 3600.0f, "9_timeline");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Set Layer In-Point";
        }
        if (ImGui::MenuItem("Set Out-Point to Playhead")) {
          const float newOut = std::max(curIn + 0.05f, playLocalF);
          cel.props.setFloat("outPointSec", newOut, -1.0f, 3600.0f, "9_timeline");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Set Layer Out-Point";
        }
        if (ImGui::MenuItem("Reset Trim (Full Track)")) {
          cel.props.setFloat("inPointSec", 0.0f, 0.0f, 3600.0f, "9_timeline");
          cel.props.setFloat("outPointSec", -1.0f, -1.0f, 3600.0f, "9_timeline");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Reset Layer Trim";
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Set Fade In (0.5s)")) {
          cel.props.setFloat("fadeInSec", 0.5f, 0.0f, 30.0f, "9_timeline");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Set Fade In";
        }
        if (ImGui::MenuItem("Set Fade Out (0.5s)")) {
          cel.props.setFloat("fadeOutSec", 0.5f, 0.0f, 30.0f, "9_timeline");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Set Fade Out";
        }
        if (auto refComp = findReferencedSubComp(cel, numComps)) {
          ImGui::Separator();
          char syncLabel[96];
          std::snprintf(syncLabel, sizeof(syncLabel), "Sync Comp %d Start to In-Point (%.2fs)", *refComp, curIn);
          if (ImGui::MenuItem(syncLabel)) {
            project.compositions[static_cast<size_t>(*refComp)].props.setFloat(
                "startOffsetSec", curIn, 0.0f, 3600.0f, "9_timeline");
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Sync Sub-Comp Start Offset";
          }
        }
      }
      ImGui::EndPopup();
    }

    if (openKeyPopup) {
      ImGui::OpenPopup("##tl_key_ctx");
    }
    if (ImGui::BeginPopup("##tl_key_ctx")) {
      if (state.selTrackIdx >= 0 && state.selTrackIdx < static_cast<int>(project.desktopTracks.size())) {
        auto& tr = project.desktopTracks[static_cast<size_t>(state.selTrackIdx)];
        if (state.selKeyIdx >= 0 && state.selKeyIdx < static_cast<int>(tr.keyframes.size())) {
          auto& kf = tr.keyframes[static_cast<size_t>(state.selKeyIdx)];
          auto easeItem = [&](const char* label, iota::model::KeyframeEasing e) {
            if (ImGui::MenuItem(label, nullptr, kf.easing == e)) {
              kf.easing = e;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Set Keyframe Easing";
            }
          };
          easeItem("Linear", iota::model::KeyframeEasing::Linear);
          easeItem("Hold (Step)", iota::model::KeyframeEasing::Hold);
          easeItem("Ease In", iota::model::KeyframeEasing::EaseIn);
          easeItem("Ease Out", iota::model::KeyframeEasing::EaseOut);
          easeItem("Ease In-Out", iota::model::KeyframeEasing::EaseInOut);
          easeItem("Cubic Bezier", iota::model::KeyframeEasing::CubicBezier);
          ImGui::Separator();
          if (ImGui::MenuItem("Open Curve Editor")) {
            state.showCurveEditor = true;
          }
          if (ImGui::MenuItem("Delete Keyframe")) {
            tr.keyframes.erase(tr.keyframes.begin() + state.selKeyIdx);
            if (tr.keyframes.empty()) {
              delTrackIdx = state.selTrackIdx;
            }
            state.selKeyIdx = -1;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Delete Keyframe";
          }
        }
      }
      ImGui::EndPopup();
    }

    // Active Drag Processing
    if (state.dragKind != TimelinePanelState::DragKind::None) {
      if (state.dragKind == TimelinePanelState::DragKind::Playhead) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          const double localSec = snapCandidateTime(
              xToSec(mousePos.x), compLocalPosSec, compDurSec, activeComp, -1, state);
          const double gTarget = std::clamp(localSec + compStartSec, 0.0,
                                            std::max(0.1, audioDurSec > 0.0 ? audioDurSec : timelineSpanSec));
          if (std::abs(gTarget - state.dragLastSeekSec) > 1e-4) {
            actions.requestSeek = true;
            actions.seekTargetSec = gTarget;
            actions.seekCommitResetSim = false;
            state.dragLastSeekSec = gTarget;
          }
        } else {
          actions.requestSeek = true;
          actions.seekTargetSec = std::max(0.0, state.dragLastSeekSec);
          actions.seekCommitResetSim = true;
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::Pan) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
          const double dxSec = static_cast<double>(mousePos.x - state.dragStartMouseX) / std::max(1.0, state.pixelsPerSec);
          state.viewStartSec = std::max(0.0, state.dragInitViewStartSec - dxSec);
        } else {
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::Keyframe) {
        if (state.dragTrackIdx >= 0 && state.dragTrackIdx < static_cast<int>(project.desktopTracks.size())) {
          auto& kfs = project.desktopTracks[static_cast<size_t>(state.dragTrackIdx)].keyframes;
          if (state.dragKeyIdx >= 0 && state.dragKeyIdx < static_cast<int>(kfs.size())) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
              const double dxSec = static_cast<double>(mousePos.x - state.dragStartMouseX) / std::max(1.0, state.pixelsPerSec);
              if (std::abs(dxSec) > 1e-4) {
                state.dragMutated = true;
              }
              const double newT = snapCandidateTime(
                  std::max(0.0, state.dragInitKeyTimeSec + dxSec),
                  compLocalPosSec, compDurSec, activeComp, -1, state);
              kfs[static_cast<size_t>(state.dragKeyIdx)].timeSec = newT;
              // Maintain sorted order while keeping selKeyIdx / dragKeyIdx pointing at the moved key
              while (state.dragKeyIdx > 0 &&
                     kfs[static_cast<size_t>(state.dragKeyIdx)].timeSec <
                         kfs[static_cast<size_t>(state.dragKeyIdx - 1)].timeSec) {
                std::swap(kfs[static_cast<size_t>(state.dragKeyIdx)],
                          kfs[static_cast<size_t>(state.dragKeyIdx - 1)]);
                --state.dragKeyIdx;
              }
              while (state.dragKeyIdx + 1 < static_cast<int>(kfs.size()) &&
                     kfs[static_cast<size_t>(state.dragKeyIdx)].timeSec >
                         kfs[static_cast<size_t>(state.dragKeyIdx + 1)].timeSec) {
                std::swap(kfs[static_cast<size_t>(state.dragKeyIdx)],
                          kfs[static_cast<size_t>(state.dragKeyIdx + 1)]);
                ++state.dragKeyIdx;
              }
              state.selKeyIdx = state.dragKeyIdx;
            } else {
              if (state.dragMutated) {
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Move Keyframe";
              }
              state.dragKind = TimelinePanelState::DragKind::None;
            }
          } else {
            state.dragKind = TimelinePanelState::DragKind::None;
          }
        } else {
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::TrimLeft ||
                 state.dragKind == TimelinePanelState::DragKind::TrimRight ||
                 state.dragKind == TimelinePanelState::DragKind::ClipBody) {
        if (state.dragCompIdx == state.activeCompIdx &&
            state.dragElemIdx >= 0 && state.dragElemIdx < nElems) {
          auto& del = activeComp.elements[static_cast<size_t>(state.dragElemIdx)];
          if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const double dxSec = static_cast<double>(mousePos.x - state.dragStartMouseX) / std::max(1.0, state.pixelsPerSec);
            if (std::abs(dxSec) > 1e-4) {
              state.dragMutated = true;
            }
            if (state.dragKind == TimelinePanelState::DragKind::TrimLeft) {
              const double rawIn = state.dragInitInSec + dxSec;
              const double snappedIn = snapCandidateTime(rawIn, compLocalPosSec, compDurSec, activeComp, state.dragElemIdx, state);
              const double maxIn = (state.dragInitOutSec >= 0.0) ? std::max(0.0, state.dragInitOutSec - 0.05) : 3600.0;
              del.props.setFloat("inPointSec", static_cast<float>(std::clamp(snappedIn, 0.0, maxIn)),
                                 0.0f, 3600.0f, "9_timeline");
            } else if (state.dragKind == TimelinePanelState::DragKind::TrimRight) {
              const double rawOut = state.dragInitOutSec + dxSec;
              const double snappedOut = snapCandidateTime(rawOut, compLocalPosSec, compDurSec, activeComp, state.dragElemIdx, state);
              const double minOut = state.dragInitInSec + 0.05;
              del.props.setFloat("outPointSec", static_cast<float>(std::clamp(snappedOut, minOut, 3600.0)),
                                 -1.0f, 3600.0f, "9_timeline");
            } else if (state.dragKind == TimelinePanelState::DragKind::ClipBody) {
              const double rawIn = std::max(0.0, state.dragInitInSec + dxSec);
              const double snappedIn = snapCandidateTime(rawIn, compLocalPosSec, compDurSec, activeComp, state.dragElemIdx, state);
              const double shift = snappedIn - state.dragInitInSec;
              del.props.setFloat("inPointSec", static_cast<float>(std::clamp(snappedIn, 0.0, 3600.0)),
                                 0.0f, 3600.0f, "9_timeline");
              if (state.dragInitOutSec >= 0.0) {
                const double movedOut = std::max(snappedIn + 0.05, state.dragInitOutSec + shift);
                del.props.setFloat("outPointSec", static_cast<float>(std::clamp(movedOut, 0.05, 3600.0)),
                                   -1.0f, 3600.0f, "9_timeline");
              }
            }
          } else {
            if (state.dragMutated) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = (state.dragKind == TimelinePanelState::DragKind::TrimLeft)
                                      ? "Trim Layer In-Point"
                                      : (state.dragKind == TimelinePanelState::DragKind::TrimRight
                                             ? "Trim Layer Out-Point"
                                             : "Move Layer Bar");
            }
            state.dragKind = TimelinePanelState::DragKind::None;
          }
        } else {
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      }
    }

    // Playhead vertical cursor across full canvas height
    dl->PushClipRect(ImVec2(trackX0, winPos.y), ImVec2(trackX1, winPos.y + contentH), true);
    const float phX = secToX(compLocalPosSec);
    if (phX >= trackX0 - 8.0f && phX <= trackX1 + 8.0f) {
      dl->AddTriangleFilled(ImVec2(phX - 5.0f, winPos.y + 1.0f),
                            ImVec2(phX + 5.0f, winPos.y + 1.0f),
                            ImVec2(phX, winPos.y + 9.0f),
                            IM_COL32(250, 95, 95, 255));
      dl->AddLine(ImVec2(phX, winPos.y + 9.0f), ImVec2(phX, winPos.y + contentH), IM_COL32(250, 95, 95, 230), 1.5f);
    }
    dl->PopClipRect();

    ImGui::SetCursorScreenPos(ImVec2(winPos.x, winPos.y));
    ImGui::Dummy(ImVec2(totalW, contentH));
  }
  ImGui::EndChild();

  if (delTrackIdx >= 0 && delTrackIdx < static_cast<int>(project.desktopTracks.size())) {
    project.desktopTracks.erase(project.desktopTracks.begin() + delTrackIdx);
    state.selTrackIdx = -1;
    state.selKeyIdx = -1;
    actions.undoSnapshotNeeded = true;
    actions.editLabel = "Remove Keyframe Track";
  }

  // --- Interactive Cubic Bezier Easing Curve Editor ---
  if (state.showCurveEditor) {
    ImGui::Separator();
    if (ImGui::BeginChild("##curve_editor_pane", ImVec2(-FLT_MIN, curvePanelH - 6.0f), ImGuiChildFlags_Borders)) {
      if (state.selTrackIdx >= 0 && state.selTrackIdx < static_cast<int>(project.desktopTracks.size())) {
        auto& tr = project.desktopTracks[static_cast<size_t>(state.selTrackIdx)];
        if (state.selKeyIdx >= 0 && state.selKeyIdx < static_cast<int>(tr.keyframes.size())) {
          auto& kf = tr.keyframes[static_cast<size_t>(state.selKeyIdx)];
          const ImVec2 graphPos = ImGui::GetCursorScreenPos();
          constexpr float kGraphW = 136.0f;
          constexpr float kGraphH = 92.0f;
          constexpr float kPadY = 14.0f;  // allow subtle overshoot display

          ImDrawList* gdl = ImGui::GetWindowDrawList();
          const ImVec2 box0(graphPos.x, graphPos.y);
          const ImVec2 box1(graphPos.x + kGraphW, graphPos.y + kGraphH);
          gdl->AddRectFilled(box0, box1, IM_COL32(15, 18, 24, 255), 4.0f);
          gdl->AddRect(box0, box1, IM_COL32(55, 68, 86, 255), 4.0f);

          const float innerH = kGraphH - 2.0f * kPadY;
          auto uvToScreen = [&](float u, float y) -> ImVec2 {
            return ImVec2(graphPos.x + 8.0f + u * (kGraphW - 16.0f),
                          graphPos.y + kGraphH - kPadY - y * innerH);
          };
          auto screenToUv = [&](ImVec2 s) -> ImVec2 {
            return ImVec2((s.x - (graphPos.x + 8.0f)) / std::max(1.0f, kGraphW - 16.0f),
                          ((graphPos.y + kGraphH - kPadY) - s.y) / std::max(1.0f, innerH));
          };

          // Reference baseline 0..1 box & diagonal
          gdl->AddLine(uvToScreen(0.0f, 0.0f), uvToScreen(1.0f, 0.0f), IM_COL32(45, 52, 64, 180));
          gdl->AddLine(uvToScreen(0.0f, 1.0f), uvToScreen(1.0f, 1.0f), IM_COL32(45, 52, 64, 180));
          gdl->AddLine(uvToScreen(0.0f, 0.0f), uvToScreen(1.0f, 1.0f), IM_COL32(50, 58, 70, 120));

          // Plot sampled easing curve
          ImVec2 prevPt = uvToScreen(0.0f, iota::model::evalEasingFactor(0.0f, kf.easing, kf.cp1x, kf.cp1y, kf.cp2x, kf.cp2y));
          for (int s = 1; s <= 32; ++s) {
            const float u = static_cast<float>(s) / 32.0f;
            const float ev = iota::model::evalEasingFactor(u, kf.easing, kf.cp1x, kf.cp1y, kf.cp2x, kf.cp2y);
            const ImVec2 pt = uvToScreen(u, ev);
            gdl->AddLine(prevPt, pt, IM_COL32(85, 205, 245, 255), 2.0f);
            prevPt = pt;
          }

          // Interactive Bezier handles
          const ImVec2 p0s = uvToScreen(0.0f, 0.0f);
          const ImVec2 p3s = uvToScreen(1.0f, 1.0f);
          const ImVec2 p1s = uvToScreen(kf.cp1x, kf.cp1y);
          const ImVec2 p2s = uvToScreen(kf.cp2x, kf.cp2y);
          gdl->AddLine(p0s, p1s, IM_COL32(250, 185, 70, 190), 1.2f);
          gdl->AddLine(p3s, p2s, IM_COL32(250, 185, 70, 190), 1.2f);
          gdl->AddCircleFilled(p1s, 4.5f, IM_COL32(250, 195, 75, 255));
          gdl->AddCircleFilled(p2s, 4.5f, IM_COL32(250, 195, 75, 255));

          ImGui::InvisibleButton("##bezier_canvas", ImVec2(kGraphW, kGraphH));
          const ImVec2 mp = ImGui::GetMousePos();
          if (ImGui::IsItemActivated()) {
            const float d1 = std::hypot(mp.x - p1s.x, mp.y - p1s.y);
            const float d2 = std::hypot(mp.x - p2s.x, mp.y - p2s.y);
            state.dragKind = (d1 <= d2) ? TimelinePanelState::DragKind::BezierHandle1
                                        : TimelinePanelState::DragKind::BezierHandle2;
            state.dragMutated = false;
          }
          if (state.dragKind == TimelinePanelState::DragKind::BezierHandle1 ||
              state.dragKind == TimelinePanelState::DragKind::BezierHandle2) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
              const ImVec2 uv = screenToUv(mp);
              kf.easing = iota::model::KeyframeEasing::CubicBezier;
              if (state.dragKind == TimelinePanelState::DragKind::BezierHandle1) {
                kf.cp1x = std::clamp(uv.x, 0.0f, 1.0f);
                kf.cp1y = std::clamp(uv.y, -0.5f, 1.5f);
              } else {
                kf.cp2x = std::clamp(uv.x, 0.0f, 1.0f);
                kf.cp2y = std::clamp(uv.y, -0.5f, 1.5f);
              }
              state.dragMutated = true;
            } else {
              if (state.dragMutated) {
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Edit Keyframe Curve";
              }
              state.dragKind = TimelinePanelState::DragKind::None;
            }
          }

          ImGui::SetCursorScreenPos(ImVec2(graphPos.x + kGraphW + 12.0f, graphPos.y));
          ImGui::BeginGroup();
          ImGui::Text("%s  Key #%d @ %.2fs  (%s)",
                      tr.propertyPath.c_str(), state.selKeyIdx, kf.timeSec,
                      std::string(iota::model::keyframeEasingToString(kf.easing)).c_str());
          auto applyPreset = [&](const char* lbl, iota::model::KeyframeEasing e,
                                 float c1x, float c1y, float c2x, float c2y) {
            if (ImGui::SmallButton(lbl)) {
              kf.easing = e;
              kf.cp1x = c1x; kf.cp1y = c1y;
              kf.cp2x = c2x; kf.cp2y = c2y;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = std::string("Preset Curve: ") + lbl;
            }
          };
          applyPreset("Linear", iota::model::KeyframeEasing::Linear, 0.0f, 0.0f, 1.0f, 1.0f);
          ImGui::SameLine();
          applyPreset("Hold", iota::model::KeyframeEasing::Hold, 0.0f, 0.0f, 1.0f, 1.0f);
          ImGui::SameLine();
          applyPreset("Ease In", iota::model::KeyframeEasing::EaseIn, 0.42f, 0.0f, 1.0f, 1.0f);
          ImGui::SameLine();
          applyPreset("Ease Out", iota::model::KeyframeEasing::EaseOut, 0.0f, 0.0f, 0.58f, 1.0f);
          ImGui::SameLine();
          applyPreset("In-Out", iota::model::KeyframeEasing::EaseInOut, 0.42f, 0.0f, 0.58f, 1.0f);
          ImGui::SameLine();
          applyPreset("Overshoot", iota::model::KeyframeEasing::CubicBezier, 0.34f, 1.45f, 0.64f, 1.0f);
          ImGui::TextDisabled("Bezier: P1(%.2f, %.2f)  P2(%.2f, %.2f)", kf.cp1x, kf.cp1y, kf.cp2x, kf.cp2y);
          ImGui::EndGroup();
        }
      } else {
        ImGui::TextDisabled("Select a keyframe diamond in any expanded property track to edit its easing curve.");
      }
    }
    ImGui::EndChild();
  }

  ImGui::End();
}

}  // namespace iota::studio
