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

#include "graph_editor.hpp"
#include "timeline_panel.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace iota::studio {

namespace {

constexpr std::array<ImU32, 6> kTrackPalette = {
    IM_COL32(75, 205, 250, 255),
    IM_COL32(250, 175, 65, 255),
    IM_COL32(185, 130, 255, 255),
    IM_COL32(95, 225, 145, 255),
    IM_COL32(245, 105, 140, 255),
    IM_COL32(130, 195, 255, 255),
};

float evalCubicBezier1D(float u, float p0, float p1, float p2, float p3) noexcept {
  const float inv = 1.0f - u;
  return inv * inv * inv * p0 + 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u * p3;
}

float chooseNiceYStep(float span, float pixelH) noexcept {
  const float targetSteps = std::max(2.0f, pixelH / 36.0f);
  const float rawStep = std::max(1e-5f, span / targetSteps);
  const float pow10 = std::pow(10.0f, std::floor(std::log10(rawStep)));
  const float norm = rawStep / pow10;
  float nice = 1.0f;
  if (norm > 5.0f) nice = 10.0f;
  else if (norm > 2.0f) nice = 5.0f;
  else if (norm > 1.0f) nice = 2.0f;
  return std::max(1e-5f, nice * pow10);
}

float keyframeScalarValue(const iota::model::KeyframeTrack& tr, int keyIdx, int comp = 0) noexcept {
  const auto& v = tr.keyframes[static_cast<size_t>(keyIdx)].value;
  switch (tr.valueType) {
    case iota::model::KeyframeValueType::Int:
      if (const auto* iv = std::get_if<int64_t>(&v)) return static_cast<float>(*iv);
      return 0.0f;
    case iota::model::KeyframeValueType::Vec2:
      if (const auto* v2 = std::get_if<iota::core::Vec2>(&v)) return (comp == 1) ? v2->y : v2->x;
      return 0.0f;
    case iota::model::KeyframeValueType::Bool:
      if (const auto* bv = std::get_if<bool>(&v)) return *bv ? 1.0f : 0.0f;
      return 0.0f;
    case iota::model::KeyframeValueType::Float:
    default:
      if (const auto* fv = std::get_if<float>(&v)) return *fv;
      return 0.0f;
  }
}

void setKeyframeScalarValue(iota::model::KeyframeTrack& tr, int keyIdx, float val) noexcept {
  auto& kf = tr.keyframes[static_cast<size_t>(keyIdx)];
  switch (tr.valueType) {
    case iota::model::KeyframeValueType::Int:
      kf.value = static_cast<int64_t>(std::llround(static_cast<double>(val)));
      break;
    case iota::model::KeyframeValueType::Bool:
      kf.value = (val >= 0.5f);
      break;
    case iota::model::KeyframeValueType::Float:
    default:
      kf.value = val;
      break;
  }
}

bool isTrack1DValueEditable(const iota::model::KeyframeTrack& tr) noexcept {
  return tr.valueType == iota::model::KeyframeValueType::Float ||
         tr.valueType == iota::model::KeyframeValueType::Int;
}

bool isTrackGraphInterpolated(const iota::model::KeyframeTrack& tr) noexcept {
  return tr.valueType != iota::model::KeyframeValueType::Bool &&
         tr.valueType != iota::model::KeyframeValueType::String;
}

void drawGraphNodeIcon(ImDrawList* dl,
                       ImVec2 c,
                       float r,
                       iota::model::KeyframeEasing easing,
                       ImU32 fillCol,
                       bool selected) {
  const ImU32 edgeCol = selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(18, 22, 28, 235);
  switch (easing) {
    case iota::model::KeyframeEasing::Hold: {
      const float hr = r * 0.85f;
      dl->AddRectFilled(ImVec2(c.x - hr, c.y - hr), ImVec2(c.x + hr, c.y + hr), fillCol);
      dl->AddRect(ImVec2(c.x - hr, c.y - hr), ImVec2(c.x + hr, c.y + hr), edgeCol, 0.0f, 0, 1.2f);
      break;
    }
    case iota::model::KeyframeEasing::EaseInOut: {
      const float hx = r * 0.92f;
      const float hy = r * 1.0f;
      const float pinch = r * 0.28f;
      dl->AddTriangleFilled(ImVec2(c.x - hx, c.y - hy), ImVec2(c.x + hx, c.y - hy), c, fillCol);
      dl->AddTriangleFilled(ImVec2(c.x - hx, c.y + hy), ImVec2(c.x + hx, c.y + hy), c, fillCol);
      dl->AddRectFilled(ImVec2(c.x - pinch, c.y - hy * 0.5f), ImVec2(c.x + pinch, c.y + hy * 0.5f), fillCol);
      const ImVec2 pts[6] = {
          {c.x - hx, c.y - hy}, {c.x + hx, c.y - hy}, {c.x + pinch, c.y},
          {c.x + hx, c.y + hy}, {c.x - hx, c.y + hy}, {c.x - pinch, c.y},
      };
      dl->AddPolyline(pts, 6, edgeCol, ImDrawFlags_Closed, 1.2f);
      break;
    }
    case iota::model::KeyframeEasing::EaseIn: {
      const float hx = r * 0.95f;
      const float hy = r * 1.0f;
      const ImVec2 pts[4] = {
          {c.x + hx, c.y - hy}, {c.x - hx, c.y}, {c.x + hx, c.y + hy}, {c.x + hx * 0.45f, c.y},
      };
      dl->AddTriangleFilled(pts[0], pts[1], pts[3], fillCol);
      dl->AddTriangleFilled(pts[2], pts[1], pts[3], fillCol);
      dl->AddPolyline(pts, 4, edgeCol, ImDrawFlags_Closed, 1.2f);
      break;
    }
    case iota::model::KeyframeEasing::EaseOut: {
      const float hx = r * 0.95f;
      const float hy = r * 1.0f;
      const ImVec2 pts[4] = {
          {c.x - hx, c.y - hy}, {c.x + hx, c.y}, {c.x - hx, c.y + hy}, {c.x - hx * 0.45f, c.y},
      };
      dl->AddTriangleFilled(pts[0], pts[1], pts[3], fillCol);
      dl->AddTriangleFilled(pts[2], pts[1], pts[3], fillCol);
      dl->AddPolyline(pts, 4, edgeCol, ImDrawFlags_Closed, 1.2f);
      break;
    }
    case iota::model::KeyframeEasing::CubicBezier: {
      dl->AddCircleFilled(c, r * 0.92f, fillCol, 14);
      dl->AddCircle(c, r * 0.92f, edgeCol, 14, 1.2f);
      break;
    }
    case iota::model::KeyframeEasing::Linear:
    default: {
      dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                        ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), fillCol);
      dl->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                  ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), edgeCol, 1.1f);
      break;
    }
  }
}

void computeGraphYBounds(const iota::model::Project& project,
                         const std::vector<int>& visibleTrackIndices,
                         GraphEditorState::GraphMode mode,
                         float& outMin,
                         float& outMax) noexcept {
  float minV = 1e30f;
  float maxV = -1e30f;
  auto expand = [&](float v) {
    if (std::isfinite(v)) {
      minV = std::min(minV, v);
      maxV = std::max(maxV, v);
    }
  };

  for (int ti : visibleTrackIndices) {
    if (ti < 0 || ti >= static_cast<int>(project.desktopTracks.size())) continue;
    const auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
    const int n = static_cast<int>(tr.keyframes.size());
    if (n <= 0 || !isTrackGraphInterpolated(tr)) continue;

    if (mode == GraphEditorState::GraphMode::Value) {
      const int maxComp = (tr.valueType == iota::model::KeyframeValueType::Vec2) ? 2 : 1;
      for (int comp = 0; comp < maxComp; ++comp) {
        for (int ki = 0; ki < n; ++ki) {
          expand(keyframeScalarValue(tr, ki, comp));
        }
        for (int s = 0; s + 1 < n; ++s) {
          iota::model::KeyframeSegmentBezier seg;
          if (!iota::model::getSegmentCubicBezier(tr, s, seg, comp) || seg.isHold) continue;
          for (int step = 1; step < 24; ++step) {
            const float u = static_cast<float>(step) / 24.0f;
            expand(evalCubicBezier1D(u, seg.v0, seg.p1v, seg.p2v, seg.v1));
          }
        }
      }
    } else {
      expand(0.0f);
      for (int s = 0; s + 1 < n; ++s) {
        const double t0 = tr.keyframes[static_cast<size_t>(s)].timeSec;
        const double t1 = tr.keyframes[static_cast<size_t>(s + 1)].timeSec;
        const double dt = t1 - t0;
        if (dt <= 1e-9) continue;
        for (int step = 0; step <= 24; ++step) {
          const double t = t0 + dt * (static_cast<double>(step) / 24.0);
          expand(iota::model::evaluateKeyframeTrackSpeed(tr, t));
        }
      }
    }
  }

  if (minV > maxV) {
    outMin = 0.0f;
    outMax = 1.0f;
    return;
  }
  float span = maxV - minV;
  if (span < 0.02f) {
    const float mid = 0.5f * (minV + maxV);
    minV = mid - 0.5f;
    maxV = mid + 0.5f;
    span = 1.0f;
  }
  const float pad = span * 0.16f;
  outMin = minV - pad;
  outMax = maxV + pad;
}

double snapGraphTime(double rawSec,
                     double compLocalPosSec,
                     double compDurSec,
                     const iota::model::Composition& comp,
                     const iota::model::Project& project,
                     const TimelinePanelState& state,
                     bool ignoreSelected,
                     int targetFps) noexcept {
  if (!state.snapEnabled) {
    return std::max(0.0, rawSec);
  }
  const double thresholdSec = 8.0 / std::max(4.0, state.pixelsPerSec);
  double bestSec = std::max(0.0, rawSec);
  double bestDist = thresholdSec;
  bool hitMagnetic = false;

  auto trySnap = [&](double target) {
    if (target < 0.0) return;
    const double d = std::abs(rawSec - target);
    if (d < bestDist) {
      bestDist = d;
      bestSec = target;
      hitMagnetic = true;
    }
  };

  trySnap(0.0);
  trySnap(compLocalPosSec);
  trySnap(compDurSec);
  for (const auto& el : comp.elements) {
    if (!iota::model::elementSupportsTimelineTrim(el.type)) continue;
    trySnap(std::max(0.0, static_cast<double>(el.props.getFloat("inPointSec", 0.0f))));
    const double o = static_cast<double>(el.props.getFloat("outPointSec", -1.0f));
    if (o >= 0.0) trySnap(o);
  }
  for (int ti = 0; ti < static_cast<int>(project.desktopTracks.size()); ++ti) {
    const auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
    if (tr.compositionIndex != state.activeCompIdx) continue;
    for (int ki = 0; ki < static_cast<int>(tr.keyframes.size()); ++ki) {
      if (ignoreSelected && state.isKeySelected(ti, ki)) continue;
      trySnap(tr.keyframes[static_cast<size_t>(ki)].timeSec);
    }
  }
  if (!hitMagnetic && state.snapToFrames && targetFps > 0) {
    const double fpsD = static_cast<double>(std::clamp(targetFps, 1, 240));
    bestSec = std::max(0.0, std::round(rawSec * fpsD) / fpsD);
  }
  return std::max(0.0, bestSec);
}

void resortTracksKeepingGraphSelection(iota::model::Project& project,
                                       TimelinePanelState& state,
                                       const std::vector<int>& dirtyTrackIndices) {
  for (int ti : dirtyTrackIndices) {
    if (ti < 0 || ti >= static_cast<int>(project.desktopTracks.size())) continue;
    auto& kfs = project.desktopTracks[static_cast<size_t>(ti)].keyframes;
    const int n = static_cast<int>(kfs.size());
    if (n <= 1) continue;
    bool sorted = true;
    for (int i = 1; i < n; ++i) {
      if (kfs[static_cast<size_t>(i)].timeSec < kfs[static_cast<size_t>(i - 1)].timeSec) {
        sorted = false;
        break;
      }
    }
    if (sorted) continue;

    std::vector<int> perm(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) perm[static_cast<size_t>(i)] = i;
    std::stable_sort(perm.begin(), perm.end(), [&](int a, int b) {
      return kfs[static_cast<size_t>(a)].timeSec < kfs[static_cast<size_t>(b)].timeSec;
    });

    std::vector<iota::model::Keyframe> reordered;
    reordered.reserve(static_cast<size_t>(n));
    std::vector<int> invPerm(static_cast<size_t>(n), 0);
    for (int ni = 0; ni < n; ++ni) {
      reordered.push_back(std::move(kfs[static_cast<size_t>(perm[static_cast<size_t>(ni)])]));
      invPerm[static_cast<size_t>(perm[static_cast<size_t>(ni)])] = ni;
    }
    kfs = std::move(reordered);

    for (auto& sel : state.selectedKeys) {
      if (sel.trackIdx == ti && sel.keyIdx >= 0 && sel.keyIdx < n) {
        sel.keyIdx = invPerm[static_cast<size_t>(sel.keyIdx)];
      }
    }
    for (auto& snap : state.graphEditor.nodeSnaps) {
      if (snap.trackIdx == ti && snap.keyIdx >= 0 && snap.keyIdx < n) {
        snap.keyIdx = invPerm[static_cast<size_t>(snap.keyIdx)];
      }
    }
    if (state.graphEditor.dragTrackIdx == ti &&
        state.graphEditor.dragKeyIdx >= 0 && state.graphEditor.dragKeyIdx < n) {
      state.graphEditor.dragKeyIdx = invPerm[static_cast<size_t>(state.graphEditor.dragKeyIdx)];
    }
  }
  state.syncPrimaryKeyFromSelection();
}

void getKeySpeedDisplayPair(const iota::model::KeyframeTrack& tr,
                            int keyIdx,
                            float& outInSpeed,
                            float& outOutSpeed) noexcept {
  const int n = static_cast<int>(tr.keyframes.size());
  const auto& kf = tr.keyframes[static_cast<size_t>(keyIdx)];
  if (kf.hasTangents) {
    outInSpeed = kf.inSpeed;
    outOutSpeed = kf.outSpeed;
    return;
  }
  outInSpeed = (keyIdx > 0)
                   ? iota::model::evaluateKeyframeTrackSpeed(tr, kf.timeSec - 1e-4)
                   : 0.0f;
  outOutSpeed = (keyIdx + 1 < n)
                    ? iota::model::evaluateKeyframeTrackSpeed(tr, kf.timeSec + 1e-4)
                    : 0.0f;
}

void seedTangentsIfNeeded(iota::model::KeyframeTrack& tr, int keyIdx) noexcept {
  auto& kf = tr.keyframes[static_cast<size_t>(keyIdx)];
  if (kf.hasTangents) return;
  float inSpd = 0.0f;
  float outSpd = 0.0f;
  getKeySpeedDisplayPair(tr, keyIdx, inSpd, outSpd);
  kf.inSpeed = inSpd;
  kf.outSpeed = outSpd;
  kf.inInfluence = 1.0f / 3.0f;
  kf.outInfluence = 1.0f / 3.0f;
  kf.hasTangents = true;
  kf.easing = iota::model::KeyframeEasing::CubicBezier;
  kf.tangentMode = (std::abs(inSpd - outSpd) < 1e-3f)
                       ? iota::model::KeyframeTangentMode::Continuous
                       : iota::model::KeyframeTangentMode::Broken;
}

}  // namespace

void renderTimelineGraphEditorCanvas(
    iota::model::Project& project,
    const iota::model::Composition& activeComp,
    const std::vector<int>& visibleTrackIndices,
    double /*compStartSec*/,
    double compLocalPosSec,
    double compDurSec,
    int targetFps,
    float canvasX0,
    float canvasY0,
    float canvasX1,
    float canvasY1,
    TimelinePanelState& state,
    TimelineActions& actions) {
  auto& ge = state.graphEditor;
  const float w = std::max(40.0f, canvasX1 - canvasX0);
  const float h = std::max(60.0f, canvasY1 - canvasY0);
  constexpr float kPadTop = 14.0f;
  constexpr float kPadBot = 14.0f;
  const float plotY0 = canvasY0 + kPadTop;
  const float plotY1 = std::max(plotY0 + 20.0f, canvasY1 - kPadBot);
  const float plotH = plotY1 - plotY0;

  if (ge.autoFitY || ge.fitYRequested) {
    computeGraphYBounds(project, visibleTrackIndices, ge.mode, ge.yMin, ge.yMax);
    ge.fitYRequested = false;
  }
  const float ySpan = std::max(1e-4f, ge.yMax - ge.yMin);

  auto secToX = [&](double localSec) -> float {
    return canvasX0 + static_cast<float>((localSec - state.viewStartSec) * state.pixelsPerSec);
  };
  auto xToSec = [&](float sx) -> double {
    return state.viewStartSec + static_cast<double>(sx - canvasX0) / std::max(1.0, state.pixelsPerSec);
  };
  auto valToY = [&](float val) -> float {
    const float norm = (val - ge.yMin) / ySpan;
    return plotY1 - norm * plotH;
  };
  auto yToVal = [&](float sy) -> float {
    const float norm = (plotY1 - sy) / std::max(1.0f, plotH);
    return ge.yMin + norm * ySpan;
  };

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(ImVec2(canvasX0, canvasY0), ImVec2(canvasX1, canvasY1), true);
  dl->AddRectFilled(ImVec2(canvasX0, canvasY0), ImVec2(canvasX1, canvasY1), IM_COL32(13, 16, 21, 255));

  // Mouse-wheel vertical Y zoom (Alt + Wheel) or right-drag Y pan
  const ImVec2 mp = ImGui::GetMousePos();
  const bool overGraph = (mp.x >= canvasX0 && mp.x <= canvasX1 && mp.y >= canvasY0 && mp.y <= canvasY1);
  const ImGuiIO& io = ImGui::GetIO();
  if (overGraph && io.KeyAlt && io.MouseWheel != 0.0f) {
    const float anchorVal = yToVal(mp.y);
    const float zoomFactor = (io.MouseWheel > 0.0f) ? 0.85f : 1.18f;
    ge.autoFitY = false;
    ge.yMin = anchorVal - (anchorVal - ge.yMin) * zoomFactor;
    ge.yMax = anchorVal + (ge.yMax - anchorVal) * zoomFactor;
  }

  // Horizontal value/speed grid lines & left-edge translucent axis badges
  const float yStep = chooseNiceYStep(ySpan, plotH);
  const float firstY = std::floor(ge.yMin / yStep) * yStep;
  for (float yv = firstY; yv <= ge.yMax + yStep * 0.5f; yv += yStep) {
    const float sy = valToY(yv);
    if (sy < canvasY0 + 2.0f || sy > canvasY1 - 2.0f) continue;
    const bool isZero = std::abs(yv) < yStep * 0.05f;
    dl->AddLine(ImVec2(canvasX0, sy), ImVec2(canvasX1, sy),
                isZero ? IM_COL32(80, 96, 120, 180) : IM_COL32(34, 40, 50, 140),
                isZero ? 1.2f : 1.0f);
    char yBuf[24];
    std::snprintf(yBuf, sizeof(yBuf), (yStep >= 1.0f) ? "%.1f" : "%.2f", yv);
    const ImVec2 ts = ImGui::CalcTextSize(yBuf);
    dl->AddRectFilled(ImVec2(canvasX0 + 3.0f, sy - ts.y * 0.5f - 1.0f),
                      ImVec2(canvasX0 + ts.x + 9.0f, sy + ts.y * 0.5f + 1.0f),
                      IM_COL32(18, 22, 29, 210), 2.0f);
    dl->AddText(ImVec2(canvasX0 + 6.0f, sy - ts.y * 0.5f), IM_COL32(165, 180, 200, 220), yBuf);
  }

  if (visibleTrackIndices.empty()) {
    dl->AddText(ImVec2(canvasX0 + 18.0f, canvasY0 + 18.0f), IM_COL32(150, 165, 185, 220),
                "Expand a layer or add keyframes to inspect curves in the Graph Editor.");
    dl->PopClipRect();
    return;
  }

  // Background catch area for marquee box selection & vertical Y panning
  ImGui::SetCursorScreenPos(ImVec2(canvasX0, canvasY0));
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##ge_bg", ImVec2(w, h));
  if (ImGui::IsItemActivated()) {
    ge.dragKind = GraphEditorState::GraphDragKind::Marquee;
    ge.dragStartMouseX = mp.x;
    ge.dragStartMouseY = mp.y;
    ge.dragCurMouseX = mp.x;
    ge.dragCurMouseY = mp.y;
    ge.dragMarqueeAdditive = io.KeyShift;
    if (!ge.dragMarqueeAdditive) {
      state.clearKeySelection();
    }
  }
  if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    ge.dragKind = GraphEditorState::GraphDragKind::PanY;
    ge.dragStartMouseY = mp.y;
    ge.dragInitYMin = ge.yMin;
    ge.dragInitYMax = ge.yMax;
    ge.autoFitY = false;
  }

  struct GraphNodeHit {
    int trackIdx = -1;
    int keyIdx = -1;
    float x = 0.0f;
    float y = 0.0f;
    float yVal = 0.0f;
  };
  std::vector<GraphNodeHit> nodeHits;

  bool hasCombinedVec2Notice = false;
  bool openGeKeyCtx = false;

  // --- Draw Curves & Keyframe Nodes ---
  for (int vIdx = 0; vIdx < static_cast<int>(visibleTrackIndices.size()); ++vIdx) {
    const int ti = visibleTrackIndices[static_cast<size_t>(vIdx)];
    if (ti < 0 || ti >= static_cast<int>(project.desktopTracks.size())) continue;
    auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
    const int n = static_cast<int>(tr.keyframes.size());
    if (n <= 0 || !isTrackGraphInterpolated(tr)) continue;

    const ImU32 baseCol = kTrackPalette[static_cast<size_t>(vIdx) % kTrackPalette.size()];

    if (ge.mode == GraphEditorState::GraphMode::Value) {
      const bool is1D = isTrack1DValueEditable(tr);
      const bool isV2 = (tr.valueType == iota::model::KeyframeValueType::Vec2);
      if (isV2) hasCombinedVec2Notice = true;
      const int compCount = isV2 ? 2 : 1;

      for (int comp = 0; comp < compCount; ++comp) {
        const ImU32 curveCol = isV2 ? (comp == 0 ? IM_COL32(240, 88, 88, 255) : IM_COL32(88, 225, 118, 255))
                                    : baseCol;
        const float firstX = secToX(tr.keyframes.front().timeSec);
        const float firstY = valToY(keyframeScalarValue(tr, 0, comp));
        if (firstX > canvasX0) {
          dl->AddLine(ImVec2(canvasX0, firstY), ImVec2(firstX, firstY), curveCol, 1.5f);
        }
        const float lastX = secToX(tr.keyframes.back().timeSec);
        const float lastY = valToY(keyframeScalarValue(tr, n - 1, comp));
        if (lastX < canvasX1) {
          dl->AddLine(ImVec2(lastX, lastY), ImVec2(canvasX1, lastY), curveCol, 1.5f);
        }

        for (int s = 0; s + 1 < n; ++s) {
          iota::model::KeyframeSegmentBezier seg;
          if (!iota::model::getSegmentCubicBezier(tr, s, seg, comp)) continue;
          const float sx0 = secToX(seg.t0);
          const float sx1 = secToX(seg.t1);
          if (seg.isHold) {
            const float sy0 = valToY(seg.v0);
            const float sy1 = valToY(seg.v1);
            dl->AddLine(ImVec2(sx0, sy0), ImVec2(sx1, sy0), curveCol, 2.0f);
            dl->AddLine(ImVec2(sx1, sy0), ImVec2(sx1, sy1), curveCol, 2.0f);
          } else {
            constexpr int kSubdivs = 36;
            const double dt = seg.t1 - seg.t0;
            ImVec2 prevPt(sx0, valToY(seg.v0));
            for (int k = 1; k <= kSubdivs; ++k) {
              const float u = static_cast<float>(k) / static_cast<float>(kSubdivs);
              const float xt = evalCubicBezier1D(u, 0.0f, seg.x1, seg.x2, 1.0f);
              const float yv = evalCubicBezier1D(u, seg.v0, seg.p1v, seg.p2v, seg.v1);
              const ImVec2 pt(secToX(seg.t0 + dt * static_cast<double>(xt)), valToY(yv));
              dl->AddLine(prevPt, pt, curveCol, 2.2f);
              prevPt = pt;
            }
          }
        }
      }

      if (!is1D) {
        // Draw non-editable key markers on Vec2/Color curves for time alignment awareness
        for (int ki = 0; ki < n; ++ki) {
          const auto& kf = tr.keyframes[static_cast<size_t>(ki)];
          const float kx = secToX(kf.timeSec);
          if (isV2) {
            dl->AddCircleFilled(ImVec2(kx, valToY(keyframeScalarValue(tr, ki, 0))), 3.5f, IM_COL32(240, 88, 88, 220));
            dl->AddCircleFilled(ImVec2(kx, valToY(keyframeScalarValue(tr, ki, 1))), 3.5f, IM_COL32(88, 225, 118, 220));
          }
        }
        continue;
      }

      // 1D Value Nodes + Selected Tangent Handles
      for (int ki = 0; ki < n; ++ki) {
        const auto& kf = tr.keyframes[static_cast<size_t>(ki)];
        const float kv = keyframeScalarValue(tr, ki, 0);
        const float kx = secToX(kf.timeSec);
        const float ky = valToY(kv);
        const bool selected = state.isKeySelected(ti, ki);
        nodeHits.push_back({ti, ki, kx, ky, kv});

        if (selected && kf.easing != iota::model::KeyframeEasing::Hold) {
          // Draw Incoming handle if ki > 0
          if (ki > 0) {
            const auto& kPrev = tr.keyframes[static_cast<size_t>(ki - 1)];
            if (kPrev.easing != iota::model::KeyframeEasing::Hold) {
              iota::model::KeyframeSegmentBezier seg;
              if (iota::model::getSegmentCubicBezier(tr, ki - 1, seg, 0)) {
                const double dtPrev = std::max(1e-5, seg.t1 - seg.t0);
                const float hx = secToX(seg.t0 + dtPrev * static_cast<double>(seg.x2));
                const float hy = valToY(seg.p2v);
                dl->AddLine(ImVec2(kx, ky), ImVec2(hx, hy), IM_COL32(245, 200, 75, 220), 1.4f);
                dl->AddCircleFilled(ImVec2(hx, hy), 4.8f, IM_COL32(250, 205, 70, 255));
                dl->AddCircle(ImVec2(hx, hy), 4.8f, IM_COL32(20, 20, 20, 230), 12, 1.1f);

                ImGui::PushID(ti * 10000 + ki * 10 + 1);
                ImGui::SetCursorScreenPos(ImVec2(hx - 6.0f, hy - 6.0f));
                ImGui::InvisibleButton("##h_in", ImVec2(12.0f, 12.0f));
                if (ImGui::IsItemHovered() && !io.MouseDown[0]) {
                  float inSpd = 0.0f, outSpd = 0.0f;
                  getKeySpeedDisplayPair(tr, ki, inSpd, outSpd);
                  const float infPct = (1.0f - seg.x2) * 100.0f;
                  ImGui::SetTooltip("In Handle: %.0f%% | %.2f /s\nDrag to adjust (Alt to Break/Unlink)", infPct, inSpd);
                }
                if (ImGui::IsItemActivated()) {
                  ge.dragKind = GraphEditorState::GraphDragKind::HandleIn;
                  ge.dragTrackIdx = ti;
                  ge.dragKeyIdx = ki;
                  ge.dragMutated = false;
                }
                ImGui::PopID();
              }
            }
          }

          // Draw Outgoing handle if ki + 1 < n
          if (ki + 1 < n) {
            iota::model::KeyframeSegmentBezier seg;
            if (iota::model::getSegmentCubicBezier(tr, ki, seg, 0)) {
              const double dtNext = std::max(1e-5, seg.t1 - seg.t0);
              const float hx = secToX(seg.t0 + dtNext * static_cast<double>(seg.x1));
              const float hy = valToY(seg.p1v);
              dl->AddLine(ImVec2(kx, ky), ImVec2(hx, hy), IM_COL32(245, 200, 75, 220), 1.4f);
              dl->AddCircleFilled(ImVec2(hx, hy), 4.8f, IM_COL32(250, 205, 70, 255));
              dl->AddCircle(ImVec2(hx, hy), 4.8f, IM_COL32(20, 20, 20, 230), 12, 1.1f);

              ImGui::PushID(ti * 10000 + ki * 10 + 2);
              ImGui::SetCursorScreenPos(ImVec2(hx - 6.0f, hy - 6.0f));
              ImGui::InvisibleButton("##h_out", ImVec2(12.0f, 12.0f));
              if (ImGui::IsItemHovered() && !io.MouseDown[0]) {
                float inSpd = 0.0f, outSpd = 0.0f;
                getKeySpeedDisplayPair(tr, ki, inSpd, outSpd);
                const float infPct = seg.x1 * 100.0f;
                ImGui::SetTooltip("Out Handle: %.0f%% | %.2f /s\nDrag to adjust (Alt to Break/Unlink)", infPct, outSpd);
              }
              if (ImGui::IsItemActivated()) {
                ge.dragKind = GraphEditorState::GraphDragKind::HandleOut;
                ge.dragTrackIdx = ti;
                ge.dragKeyIdx = ki;
                ge.dragMutated = false;
              }
              ImGui::PopID();
            }
          }
        }

        drawGraphNodeIcon(dl, ImVec2(kx, ky), selected ? 5.6f : 4.5f, kf.easing,
                          selected ? IM_COL32(95, 225, 255, 255) : baseCol, selected);

        ImGui::PushID(ti * 10000 + ki * 10 + 3);
        ImGui::SetCursorScreenPos(ImVec2(kx - 6.0f, ky - 6.0f));
        ImGui::InvisibleButton("##gnode", ImVec2(12.0f, 12.0f));
        if (ImGui::IsItemHovered() && !io.MouseDown[0]) {
          ImGui::SetTooltip("%s @ %.3fs = %.3f (%s)", tr.propertyPath.c_str(), kf.timeSec, kv,
                            std::string(iota::model::keyframeEasingToString(kf.easing)).c_str());
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          state.selectSingleKey(ti, ki);
          state.openKeyEditPopup = true;
          state.editKeyTrackIdx = ti;
          state.editKeyIdx = ki;
          ge.dragKind = GraphEditorState::GraphDragKind::None;
        } else if (ImGui::IsItemActivated()) {
          if (io.KeyShift || io.KeyCtrl) {
            auto itSel = std::find(state.selectedKeys.begin(), state.selectedKeys.end(),
                                   TimelinePanelState::SelectedKeyRef{ti, ki});
            if (itSel != state.selectedKeys.end()) {
              state.selectedKeys.erase(itSel);
            } else {
              state.selectedKeys.push_back({ti, ki});
            }
            state.syncPrimaryKeyFromSelection();
          } else if (!selected) {
            state.selectSingleKey(ti, ki);
          }
          if (state.isKeySelected(ti, ki)) {
            ge.dragKind = GraphEditorState::GraphDragKind::KeyNode;
            ge.dragTrackIdx = ti;
            ge.dragKeyIdx = ki;
            ge.dragStartMouseX = mp.x;
            ge.dragStartMouseY = mp.y;
            ge.dragAxisLock = 0;
            ge.dragMutated = false;
            ge.nodeSnaps.clear();
            for (const auto& s : state.selectedKeys) {
              if (s.trackIdx < 0 || s.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
              const auto& str = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
              if (s.keyIdx < 0 || s.keyIdx >= static_cast<int>(str.keyframes.size())) continue;
              float iSpd = 0.0f, oSpd = 0.0f;
              getKeySpeedDisplayPair(str, s.keyIdx, iSpd, oSpd);
              ge.nodeSnaps.push_back({s.trackIdx, s.keyIdx,
                                      str.keyframes[static_cast<size_t>(s.keyIdx)].timeSec,
                                      keyframeScalarValue(str, s.keyIdx, 0),
                                      iSpd, oSpd});
            }
          }
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
          if (!selected) state.selectSingleKey(ti, ki);
          openGeKeyCtx = true;
        }
        ImGui::PopID();
      }
    } else {
      // --- SPEED GRAPH MODE ---
      for (int s = 0; s + 1 < n; ++s) {
        const double t0 = tr.keyframes[static_cast<size_t>(s)].timeSec;
        const double t1 = tr.keyframes[static_cast<size_t>(s + 1)].timeSec;
        const double dt = t1 - t0;
        if (dt <= 1e-9) continue;
        constexpr int kSubdivs = 36;
        ImVec2 prevPt(secToX(t0 + dt * 1e-4),
                      valToY(iota::model::evaluateKeyframeTrackSpeed(tr, t0 + dt * 1e-4)));
        for (int k = 1; k <= kSubdivs; ++k) {
          const double frac = (k == kSubdivs) ? (1.0 - 1e-4) : (static_cast<double>(k) / static_cast<double>(kSubdivs));
          const double t = t0 + dt * frac;
          const ImVec2 pt(secToX(t), valToY(iota::model::evaluateKeyframeTrackSpeed(tr, t)));
          dl->AddLine(prevPt, pt, baseCol, 2.2f);
          prevPt = pt;
        }
        // Subtle dashed connector across speed discontinuity at key boundaries
        if (s + 2 < n) {
          const double tBoundary = t1;
          const float spEnd = iota::model::evaluateKeyframeTrackSpeed(tr, tBoundary - dt * 1e-4);
          const double dtNext = std::max(1e-5, tr.keyframes[static_cast<size_t>(s + 2)].timeSec - tBoundary);
          const float spStart = iota::model::evaluateKeyframeTrackSpeed(tr, tBoundary + dtNext * 1e-4);
          if (std::abs(spEnd - spStart) > 1e-3f) {
            dl->AddLine(ImVec2(secToX(tBoundary), valToY(spEnd)),
                        ImVec2(secToX(tBoundary), valToY(spStart)),
                        IM_COL32(130, 145, 165, 95), 1.0f);
          }
        }
      }

      for (int ki = 0; ki < n; ++ki) {
        const auto& kf = tr.keyframes[static_cast<size_t>(ki)];
        float inSpd = 0.0f, outSpd = 0.0f;
        getKeySpeedDisplayPair(tr, ki, inSpd, outSpd);
        const float nodeSpd = (ki == 0) ? outSpd : ((ki == n - 1) ? inSpd : 0.5f * (inSpd + outSpd));
        const float kx = secToX(kf.timeSec);
        const float ky = valToY(nodeSpd);
        const bool selected = state.isKeySelected(ti, ki);
        nodeHits.push_back({ti, ki, kx, ky, nodeSpd});

        if (selected && kf.easing != iota::model::KeyframeEasing::Hold) {
          if (ki > 0) {
            const float inInf = kf.hasTangents ? std::clamp(kf.inInfluence, 0.01f, 1.0f) : (1.0f / 3.0f);
            const double dtPrev = std::max(1e-5, kf.timeSec - tr.keyframes[static_cast<size_t>(ki - 1)].timeSec);
            const float hx = secToX(kf.timeSec - dtPrev * static_cast<double>(inInf));
            const float hy = valToY(inSpd);
            dl->AddLine(ImVec2(kx, hy), ImVec2(hx, hy), IM_COL32(245, 200, 75, 230), 1.5f);
            dl->AddCircleFilled(ImVec2(hx, hy), 4.8f, IM_COL32(250, 205, 70, 255));
            dl->AddCircle(ImVec2(hx, hy), 4.8f, IM_COL32(20, 20, 20, 230), 12, 1.1f);

            ImGui::PushID(ti * 10000 + ki * 10 + 1);
            ImGui::SetCursorScreenPos(ImVec2(hx - 6.0f, hy - 6.0f));
            ImGui::InvisibleButton("##sh_in", ImVec2(12.0f, 12.0f));
            if (ImGui::IsItemHovered() && !io.MouseDown[0]) {
              ImGui::SetTooltip("In Influence: %.0f%% | Speed: %.2f u/s\nDrag horizontally/vertically (Alt to Break)", inInf * 100.0f, inSpd);
            }
            if (ImGui::IsItemActivated()) {
              ge.dragKind = GraphEditorState::GraphDragKind::HandleIn;
              ge.dragTrackIdx = ti;
              ge.dragKeyIdx = ki;
              ge.dragMutated = false;
            }
            ImGui::PopID();
          }

          if (ki + 1 < n) {
            const float outInf = kf.hasTangents ? std::clamp(kf.outInfluence, 0.01f, 1.0f) : (1.0f / 3.0f);
            const double dtNext = std::max(1e-5, tr.keyframes[static_cast<size_t>(ki + 1)].timeSec - kf.timeSec);
            const float hx = secToX(kf.timeSec + dtNext * static_cast<double>(outInf));
            const float hy = valToY(outSpd);
            dl->AddLine(ImVec2(kx, hy), ImVec2(hx, hy), IM_COL32(245, 200, 75, 230), 1.5f);
            dl->AddCircleFilled(ImVec2(hx, hy), 4.8f, IM_COL32(250, 205, 70, 255));
            dl->AddCircle(ImVec2(hx, hy), 4.8f, IM_COL32(20, 20, 20, 230), 12, 1.1f);

            ImGui::PushID(ti * 10000 + ki * 10 + 2);
            ImGui::SetCursorScreenPos(ImVec2(hx - 6.0f, hy - 6.0f));
            ImGui::InvisibleButton("##sh_out", ImVec2(12.0f, 12.0f));
            if (ImGui::IsItemHovered() && !io.MouseDown[0]) {
              ImGui::SetTooltip("Out Influence: %.0f%% | Speed: %.2f u/s\nDrag horizontally/vertically (Alt to Break)", outInf * 100.0f, outSpd);
            }
            if (ImGui::IsItemActivated()) {
              ge.dragKind = GraphEditorState::GraphDragKind::HandleOut;
              ge.dragTrackIdx = ti;
              ge.dragKeyIdx = ki;
              ge.dragMutated = false;
            }
            ImGui::PopID();
          }
        }

        drawGraphNodeIcon(dl, ImVec2(kx, ky), selected ? 5.6f : 4.5f, kf.easing,
                          selected ? IM_COL32(95, 225, 255, 255) : baseCol, selected);

        ImGui::PushID(ti * 10000 + ki * 10 + 3);
        ImGui::SetCursorScreenPos(ImVec2(kx - 6.0f, ky - 6.0f));
        ImGui::InvisibleButton("##snode", ImVec2(12.0f, 12.0f));
        if (ImGui::IsItemHovered() && !io.MouseDown[0]) {
          ImGui::SetTooltip("%s @ %.3fs | In %.2f/s | Out %.2f/s",
                            tr.propertyPath.c_str(), kf.timeSec, inSpd, outSpd);
        }
        if (ImGui::IsItemActivated()) {
          if (io.KeyShift || io.KeyCtrl) {
            auto itSel = std::find(state.selectedKeys.begin(), state.selectedKeys.end(),
                                   TimelinePanelState::SelectedKeyRef{ti, ki});
            if (itSel != state.selectedKeys.end()) {
              state.selectedKeys.erase(itSel);
            } else {
              state.selectedKeys.push_back({ti, ki});
            }
            state.syncPrimaryKeyFromSelection();
          } else if (!selected) {
            state.selectSingleKey(ti, ki);
          }
          if (state.isKeySelected(ti, ki)) {
            ge.dragKind = GraphEditorState::GraphDragKind::KeyNode;
            ge.dragTrackIdx = ti;
            ge.dragKeyIdx = ki;
            ge.dragStartMouseX = mp.x;
            ge.dragStartMouseY = mp.y;
            ge.dragAxisLock = 0;
            ge.dragMutated = false;
            ge.nodeSnaps.clear();
            for (const auto& s : state.selectedKeys) {
              if (s.trackIdx < 0 || s.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
              const auto& str = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
              if (s.keyIdx < 0 || s.keyIdx >= static_cast<int>(str.keyframes.size())) continue;
              float iSpd = 0.0f, oSpd = 0.0f;
              getKeySpeedDisplayPair(str, s.keyIdx, iSpd, oSpd);
              const float nSpd = (s.keyIdx == 0) ? oSpd : ((s.keyIdx + 1 == static_cast<int>(str.keyframes.size())) ? iSpd : 0.5f * (iSpd + oSpd));
              ge.nodeSnaps.push_back({s.trackIdx, s.keyIdx,
                                      str.keyframes[static_cast<size_t>(s.keyIdx)].timeSec,
                                      nSpd, iSpd, oSpd});
            }
          }
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
          if (!selected) state.selectSingleKey(ti, ki);
          openGeKeyCtx = true;
        }
        ImGui::PopID();
      }
    }
  }

  if (hasCombinedVec2Notice && ge.mode == GraphEditorState::GraphMode::Value) {
    const char* msg = "Vec2 plotted as X (Red) / Y (Green) — switch to Speed Graph or Separate Dimensions to edit Value handles";
    dl->AddRectFilled(ImVec2(canvasX0 + 52.0f, canvasY0 + 4.0f),
                      ImVec2(canvasX1 - 8.0f, canvasY0 + 22.0f),
                      IM_COL32(22, 27, 36, 200), 3.0f);
    dl->AddText(ImVec2(canvasX0 + 58.0f, canvasY0 + 6.0f), IM_COL32(175, 195, 220, 230), msg);
  }

  // Context menu inside Graph Editor for right-clicked keyframe(s)
  if (openGeKeyCtx) {
    ImGui::OpenPopup("##ge_key_ctx");
  }
  if (ImGui::BeginPopup("##ge_key_ctx")) {
    if (!state.selectedKeys.empty()) {
      auto applyPresetToSel = [&](iota::model::KeyframeEasing e) {
        for (const auto& s : state.selectedKeys) {
          if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project.desktopTracks.size())) {
            iota::model::applyKeyframeEasingPreset(project.desktopTracks[static_cast<size_t>(s.trackIdx)], s.keyIdx, e);
          }
        }
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Set Keyframe Easing";
      };
      if (ImGui::MenuItem("Linear")) applyPresetToSel(iota::model::KeyframeEasing::Linear);
      if (ImGui::MenuItem("Hold")) applyPresetToSel(iota::model::KeyframeEasing::Hold);
      if (ImGui::MenuItem("Easy Ease\tF9")) applyPresetToSel(iota::model::KeyframeEasing::EaseInOut);
      if (ImGui::MenuItem("Easy Ease In\tShift+F9")) applyPresetToSel(iota::model::KeyframeEasing::EaseIn);
      if (ImGui::MenuItem("Easy Ease Out\tCtrl+Shift+F9")) applyPresetToSel(iota::model::KeyframeEasing::EaseOut);
      ImGui::Separator();
      if (ImGui::MenuItem("Keyframe Velocity...\tCtrl+Shift+K")) {
        ge.openVelocityModal = true;
      }
      if (ImGui::MenuItem("Delete Selected Keyframes\tDel")) {
        actions.requestDeleteKeyframes = true;
      }
    }
    ImGui::EndPopup();
  }

  // --- Process Active Graph Dragging ---
  if (ge.dragKind != GraphEditorState::GraphDragKind::None) {
    if (ge.dragKind == GraphEditorState::GraphDragKind::Marquee) {
      ge.dragCurMouseX = mp.x;
      ge.dragCurMouseY = mp.y;
      const float rx0 = std::min(ge.dragStartMouseX, ge.dragCurMouseX);
      const float rx1 = std::max(ge.dragStartMouseX, ge.dragCurMouseX);
      const float ry0 = std::min(ge.dragStartMouseY, ge.dragCurMouseY);
      const float ry1 = std::max(ge.dragStartMouseY, ge.dragCurMouseY);
      dl->AddRectFilled(ImVec2(rx0, ry0), ImVec2(rx1, ry1), IM_COL32(75, 175, 240, 45));
      dl->AddRect(ImVec2(rx0, ry0), ImVec2(rx1, ry1), IM_COL32(95, 205, 255, 210), 0.0f, 0, 1.2f);
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (!ge.dragMarqueeAdditive) state.selectedKeys.clear();
        for (const auto& nh : nodeHits) {
          if (nh.x >= rx0 && nh.x <= rx1 && nh.y >= ry0 && nh.y <= ry1) {
            if (!state.isKeySelected(nh.trackIdx, nh.keyIdx)) {
              state.selectedKeys.push_back({nh.trackIdx, nh.keyIdx});
            }
          }
        }
        state.syncPrimaryKeyFromSelection();
      } else {
        ge.dragKind = GraphEditorState::GraphDragKind::None;
      }
    } else if (ge.dragKind == GraphEditorState::GraphDragKind::PanY) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        const float dyVal = (mp.y - ge.dragStartMouseY) / std::max(1.0f, plotH) * (ge.dragInitYMax - ge.dragInitYMin);
        ge.yMin = ge.dragInitYMin + dyVal;
        ge.yMax = ge.dragInitYMax + dyVal;
      } else {
        ge.dragKind = GraphEditorState::GraphDragKind::None;
      }
    } else if (ge.dragKind == GraphEditorState::GraphDragKind::KeyNode) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ge.nodeSnaps.empty()) {
        const float dxPx = mp.x - ge.dragStartMouseX;
        const float dyPx = mp.y - ge.dragStartMouseY;
        if (std::abs(dxPx) > 1.5f || std::abs(dyPx) > 1.5f) ge.dragMutated = true;

        if (io.KeyShift && ge.dragAxisLock == 0 && (std::abs(dxPx) > 4.0f || std::abs(dyPx) > 4.0f)) {
          ge.dragAxisLock = (std::abs(dxPx) >= std::abs(dyPx)) ? 1 : 2;
        } else if (!io.KeyShift) {
          ge.dragAxisLock = 0;
        }

        double grabbedInitT = ge.nodeSnaps.front().initTimeSec;
        for (const auto& sn : ge.nodeSnaps) {
          if (sn.trackIdx == ge.dragTrackIdx && sn.keyIdx == ge.dragKeyIdx) {
            grabbedInitT = sn.initTimeSec;
            break;
          }
        }
        double minInitT = ge.nodeSnaps.front().initTimeSec;
        for (const auto& sn : ge.nodeSnaps) minInitT = std::min(minInitT, sn.initTimeSec);

        const double dxSec = (ge.dragAxisLock == 2) ? 0.0 : static_cast<double>(dxPx) / std::max(1.0, state.pixelsPerSec);
        const double snappedT = snapGraphTime(
            std::max(0.0, grabbedInitT + dxSec), compLocalPosSec, compDurSec,
            activeComp, project, state, true, targetFps);
        const double dtShift = std::max(snappedT - grabbedInitT, -minInitT);
        const float dv = (ge.dragAxisLock == 1) ? 0.0f : -(dyPx / std::max(1.0f, plotH)) * ySpan;

        std::vector<int> dirtyTracks;
        for (const auto& sn : ge.nodeSnaps) {
          if (sn.trackIdx < 0 || sn.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
          auto& tr = project.desktopTracks[static_cast<size_t>(sn.trackIdx)];
          if (sn.keyIdx < 0 || sn.keyIdx >= static_cast<int>(tr.keyframes.size())) continue;
          auto& kf = tr.keyframes[static_cast<size_t>(sn.keyIdx)];
          kf.timeSec = std::max(0.0, sn.initTimeSec + dtShift);
          if (ge.mode == GraphEditorState::GraphMode::Value && isTrack1DValueEditable(tr)) {
            setKeyframeScalarValue(tr, sn.keyIdx, sn.initVal + dv);
          } else if (ge.mode == GraphEditorState::GraphMode::Speed && std::abs(dv) > 1e-5f) {
            seedTangentsIfNeeded(tr, sn.keyIdx);
            const bool clampNonNeg = !isTrack1DValueEditable(tr);
            float nIn = sn.initInSpeed + dv;
            float nOut = sn.initOutSpeed + dv;
            if (clampNonNeg) {
              nIn = std::max(0.0f, nIn);
              nOut = std::max(0.0f, nOut);
            }
            kf.inSpeed = nIn;
            kf.outSpeed = nOut;
            if (kf.tangentMode == iota::model::KeyframeTangentMode::Auto) {
              kf.tangentMode = iota::model::KeyframeTangentMode::Continuous;
            }
          }
          if (std::find(dirtyTracks.begin(), dirtyTracks.end(), sn.trackIdx) == dirtyTracks.end()) {
            dirtyTracks.push_back(sn.trackIdx);
          }
        }
        resortTracksKeepingGraphSelection(project, state, dirtyTracks);
        for (int ti : dirtyTracks) {
          iota::model::recomputeAutoTangents(project.desktopTracks[static_cast<size_t>(ti)]);
        }
      } else {
        if (ge.dragMutated) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Edit Graph Keyframe";
        }
        ge.dragKind = GraphEditorState::GraphDragKind::None;
      }
    } else if (ge.dragKind == GraphEditorState::GraphDragKind::HandleIn ||
               ge.dragKind == GraphEditorState::GraphDragKind::HandleOut) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
          ge.dragTrackIdx >= 0 && ge.dragTrackIdx < static_cast<int>(project.desktopTracks.size())) {
        auto& tr = project.desktopTracks[static_cast<size_t>(ge.dragTrackIdx)];
        const int n = static_cast<int>(tr.keyframes.size());
        if (ge.dragKeyIdx >= 0 && ge.dragKeyIdx < n) {
          seedTangentsIfNeeded(tr, ge.dragKeyIdx);
          auto& kf = tr.keyframes[static_cast<size_t>(ge.dragKeyIdx)];
          const bool isIn = (ge.dragKind == GraphEditorState::GraphDragKind::HandleIn);
          if ((isIn && ge.dragKeyIdx > 0) || (!isIn && ge.dragKeyIdx + 1 < n)) {
            const double segT0 = isIn ? tr.keyframes[static_cast<size_t>(ge.dragKeyIdx - 1)].timeSec : kf.timeSec;
            const double segT1 = isIn ? kf.timeSec : tr.keyframes[static_cast<size_t>(ge.dragKeyIdx + 1)].timeSec;
            const double dtSeg = std::max(1e-5, segT1 - segT0);
            const double mTime = xToSec(mp.x);
            const float mVal = yToVal(mp.y);

            const double dxSec = isIn ? (kf.timeSec - mTime) : (mTime - kf.timeSec);
            const float inf = std::clamp(static_cast<float>(dxSec / dtSeg), 0.01f, 1.0f);
            float spd = 0.0f;
            if (ge.mode == GraphEditorState::GraphMode::Value) {
              const float kVal = keyframeScalarValue(tr, ge.dragKeyIdx, 0);
              const float dVal = isIn ? (kVal - mVal) : (mVal - kVal);
              spd = dVal / (static_cast<float>(dtSeg) * inf);
            } else {
              spd = mVal;
              if (!isTrack1DValueEditable(tr)) spd = std::max(0.0f, spd);
            }

            if (io.KeyAlt) {
              kf.tangentMode = iota::model::KeyframeTangentMode::Broken;
            } else if (kf.tangentMode == iota::model::KeyframeTangentMode::Auto) {
              kf.tangentMode = iota::model::KeyframeTangentMode::Continuous;
            }

            if (isIn) {
              kf.inInfluence = inf;
              kf.inSpeed = spd;
              if (kf.tangentMode == iota::model::KeyframeTangentMode::Continuous && !io.KeyAlt) {
                kf.outSpeed = spd;
              }
            } else {
              kf.outInfluence = inf;
              kf.outSpeed = spd;
              if (kf.tangentMode == iota::model::KeyframeTangentMode::Continuous && !io.KeyAlt) {
                kf.inSpeed = spd;
              }
            }
            ge.dragMutated = true;

            ImGui::BeginTooltip();
            ImGui::Text("%s: %.0f%%  |  %.2f /s  (%s)",
                        isIn ? "In" : "Out", inf * 100.0f, spd,
                        std::string(iota::model::keyframeTangentModeToString(kf.tangentMode)).c_str());
            ImGui::EndTooltip();
          }
        }
      } else {
        if (ge.dragMutated) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Edit Keyframe Tangent";
        }
        ge.dragKind = GraphEditorState::GraphDragKind::None;
      }
    }
  }

  dl->PopClipRect();
}

void renderGraphEditorToolbarAndModals(
    iota::model::Project& project,
    const std::vector<int>& visibleTrackIndices,
    TimelinePanelState& state,
    TimelineActions& actions) {
  auto& ge = state.graphEditor;
  if (state.graphEditorActive) {
    ImGui::Separator();

    auto modeBtn = [&](const char* lbl, GraphEditorState::GraphMode m) {
      const bool active = (ge.mode == m);
      if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.52f, 0.72f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.62f, 0.84f, 1.0f));
      }
      if (ImGui::SmallButton(lbl)) {
        ge.mode = m;
        ge.fitYRequested = true;
      }
      if (active) ImGui::PopStyleColor(2);
    };

    modeBtn("Value Graph", GraphEditorState::GraphMode::Value);
    ImGui::SameLine();
    modeBtn("Speed Graph", GraphEditorState::GraphMode::Speed);
    ImGui::SameLine();
    if (ImGui::SmallButton("Fit Y")) {
      ge.fitYRequested = true;
      ge.autoFitY = true;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-Fit", &ge.autoFitY);

    const bool hasSel = !state.selectedKeys.empty();
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    auto applyEaseAll = [&](iota::model::KeyframeEasing e, const char* editLbl) {
      for (const auto& s : state.selectedKeys) {
        if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project.desktopTracks.size())) {
          iota::model::applyKeyframeEasingPreset(project.desktopTracks[static_cast<size_t>(s.trackIdx)], s.keyIdx, e);
        }
      }
      if (ge.autoFitY) ge.fitYRequested = true;
      actions.undoSnapshotNeeded = true;
      actions.editLabel = editLbl;
    };

    ImGui::BeginDisabled(!hasSel);
    if (ImGui::SmallButton("Linear")) applyEaseAll(iota::model::KeyframeEasing::Linear, "Linear Keyframes");
    ImGui::SameLine();
    if (ImGui::SmallButton("Hold")) applyEaseAll(iota::model::KeyframeEasing::Hold, "Hold Keyframes");
    ImGui::SameLine();
    if (ImGui::SmallButton("Auto")) {
      std::vector<int> touched;
      for (const auto& s : state.selectedKeys) {
        if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project.desktopTracks.size())) {
          auto& tr = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
          if (s.keyIdx >= 0 && s.keyIdx < static_cast<int>(tr.keyframes.size())) {
            auto& kf = tr.keyframes[static_cast<size_t>(s.keyIdx)];
            kf.hasTangents = true;
            kf.easing = iota::model::KeyframeEasing::CubicBezier;
            kf.tangentMode = iota::model::KeyframeTangentMode::Auto;
            touched.push_back(s.trackIdx);
          }
        }
      }
      for (int ti : touched) iota::model::recomputeAutoTangents(project.desktopTracks[static_cast<size_t>(ti)]);
      if (ge.autoFitY) ge.fitYRequested = true;
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Auto-Bezier Keyframes";
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Easy Ease (F9)")) applyEaseAll(iota::model::KeyframeEasing::EaseInOut, "Easy Ease");
    ImGui::SameLine();
    if (ImGui::SmallButton("Ease In")) applyEaseAll(iota::model::KeyframeEasing::EaseIn, "Easy Ease In");
    ImGui::SameLine();
    if (ImGui::SmallButton("Ease Out")) applyEaseAll(iota::model::KeyframeEasing::EaseOut, "Easy Ease Out");
    ImGui::SameLine();
    if (ImGui::SmallButton("Link/Break")) {
      for (const auto& s : state.selectedKeys) {
        if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project.desktopTracks.size())) {
          auto& tr = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
          if (s.keyIdx >= 0 && s.keyIdx < static_cast<int>(tr.keyframes.size())) {
            seedTangentsIfNeeded(tr, s.keyIdx);
            auto& kf = tr.keyframes[static_cast<size_t>(s.keyIdx)];
            if (kf.tangentMode == iota::model::KeyframeTangentMode::Broken) {
              kf.tangentMode = iota::model::KeyframeTangentMode::Continuous;
              kf.outSpeed = kf.inSpeed;
            } else {
              kf.tangentMode = iota::model::KeyframeTangentMode::Broken;
            }
          }
        }
      }
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Toggle Tangent Lock";
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Velocity... (Ctrl+Shift+K)")) {
      ge.openVelocityModal = true;
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::TextDisabled("(%zu track%s)", visibleTrackIndices.size(), visibleTrackIndices.size() == 1 ? "" : "s");
  }

  // --- Keyframe Velocity Modal (Ctrl+Shift+K) ---
  if (ge.openVelocityModal) {
    ge.openVelocityModal = false;
    if (!state.selectedKeys.empty()) {
      const auto& pRef = state.selectedKeys.front();
      if (pRef.trackIdx >= 0 && pRef.trackIdx < static_cast<int>(project.desktopTracks.size())) {
        const auto& tr = project.desktopTracks[static_cast<size_t>(pRef.trackIdx)];
        if (pRef.keyIdx >= 0 && pRef.keyIdx < static_cast<int>(tr.keyframes.size())) {
          const auto& kf = tr.keyframes[static_cast<size_t>(pRef.keyIdx)];
          float iSpd = 0.0f, oSpd = 0.0f;
          getKeySpeedDisplayPair(tr, pRef.keyIdx, iSpd, oSpd);
          ge.velInSpeed = iSpd;
          ge.velOutSpeed = oSpd;
          ge.velInInfluencePct = (kf.hasTangents ? kf.inInfluence : (1.0f / 3.0f)) * 100.0f;
          ge.velOutInfluencePct = (kf.hasTangents ? kf.outInfluence : (1.0f / 3.0f)) * 100.0f;
          ge.velMode = static_cast<int>(kf.tangentMode);
        }
      }
      ImGui::OpenPopup("##tl_key_velocity_modal");
    }
  }

  if (ImGui::BeginPopupModal("##tl_key_velocity_modal", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Keyframe Velocity (%zu selected)", state.selectedKeys.size());
    ImGui::Separator();

    const char* modeItems[] = {"Auto Bezier", "Continuous Bezier", "Broken (Independent)"};
    ImGui::Combo("Tangent Lock", &ge.velMode, modeItems, 3);
    ImGui::InputFloat("Incoming Speed (u/s)", &ge.velInSpeed, 0.1f, 1.0f, "%.3f");
    if (ImGui::InputFloat("Incoming Influence (%)", &ge.velInInfluencePct, 1.0f, 10.0f, "%.2f")) {
      ge.velInInfluencePct = std::clamp(ge.velInInfluencePct, 1.0f, 100.0f);
    }
    ImGui::Separator();
    ImGui::InputFloat("Outgoing Speed (u/s)", &ge.velOutSpeed, 0.1f, 1.0f, "%.3f");
    if (ImGui::InputFloat("Outgoing Influence (%)", &ge.velOutInfluencePct, 1.0f, 10.0f, "%.2f")) {
      ge.velOutInfluencePct = std::clamp(ge.velOutInfluencePct, 1.0f, 100.0f);
    }
    if (ge.velMode == static_cast<int>(iota::model::KeyframeTangentMode::Continuous)) {
      ImGui::TextDisabled("Continuous mode links incoming/outgoing speed on OK unless broken.");
    }

    ImGui::Spacing();
    if (ImGui::Button("OK", ImVec2(110.0f, 0.0f))) {
      const auto tm = static_cast<iota::model::KeyframeTangentMode>(std::clamp(ge.velMode, 0, 2));
      std::vector<int> touched;
      for (const auto& s : state.selectedKeys) {
        if (s.trackIdx < 0 || s.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
        auto& tr = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
        if (s.keyIdx < 0 || s.keyIdx >= static_cast<int>(tr.keyframes.size())) continue;
        auto& kf = tr.keyframes[static_cast<size_t>(s.keyIdx)];
        kf.hasTangents = true;
        kf.easing = iota::model::KeyframeEasing::CubicBezier;
        kf.tangentMode = tm;
        kf.inInfluence = std::clamp(ge.velInInfluencePct / 100.0f, 0.01f, 1.0f);
        kf.outInfluence = std::clamp(ge.velOutInfluencePct / 100.0f, 0.01f, 1.0f);
        kf.inSpeed = ge.velInSpeed;
        kf.outSpeed = (tm == iota::model::KeyframeTangentMode::Continuous) ? ge.velInSpeed : ge.velOutSpeed;
        touched.push_back(s.trackIdx);
      }
      if (tm == iota::model::KeyframeTangentMode::Auto) {
        for (int ti : touched) iota::model::recomputeAutoTangents(project.desktopTracks[static_cast<size_t>(ti)]);
      }
      if (ge.autoFitY) ge.fitYRequested = true;
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Edit Keyframe Velocity";
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

}  // namespace iota::studio
