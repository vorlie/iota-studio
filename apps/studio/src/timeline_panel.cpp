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

#include "asset_browser_panel.hpp"

#include "iota/core/types.hpp"
#include "iota/model/hierarchy_ops.hpp"
#include "iota/model/measured_var.hpp"
#include "iota/model/property_docs.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <unordered_map>

namespace iota::studio {

namespace {

bool eqCI(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool containsCI(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) return true;
  if (haystack.size() < needle.size()) return false;
  for (size_t i = 0; i <= haystack.size() - needle.size(); ++i) {
    bool ok = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
          std::tolower(static_cast<unsigned char>(needle[j]))) {
        ok = false;
        break;
      }
    }
    if (ok) return true;
  }
  return false;
}

std::string makeSepDimKey(int compIdx, int elemIdx, std::string_view propPath) {
  std::string out = std::to_string(compIdx) + ":" + std::to_string(elemIdx) + ":";
  out.reserve(out.size() + propPath.size());
  for (char c : propPath) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

bool isVec2PropertySeparated(const std::vector<iota::model::KeyframeTrack>& tracks,
                             const std::unordered_set<std::string>& sepSet,
                             int compIdx,
                             int elemIdx,
                             std::string_view propPath) {
  const std::string px = std::string(propPath) + ".x";
  const std::string py = std::string(propPath) + ".y";
  if (const auto* tx = iota::model::findKeyframeTrack(tracks, compIdx, elemIdx, px);
      tx != nullptr && !tx->keyframes.empty()) {
    return true;
  }
  if (const auto* ty = iota::model::findKeyframeTrack(tracks, compIdx, elemIdx, py);
      ty != nullptr && !ty->keyframes.empty()) {
    return true;
  }
  return sepSet.count(makeSepDimKey(compIdx, elemIdx, propPath)) > 0;
}

std::string formatTimecode(double sec, TimelinePanelState::TimecodeFormat fmt, int fps) {
  const double s = std::max(0.0, sec);
  const int safeFps = std::clamp(fps, 1, 240);
  char buf[40];
  switch (fmt) {
    case TimelinePanelState::TimecodeFormat::Frames: {
      const int totalFrames = static_cast<int>(std::llround(s * static_cast<double>(safeFps)));
      std::snprintf(buf, sizeof(buf), "%df", totalFrames);
      return buf;
    }
    case TimelinePanelState::TimecodeFormat::Seconds: {
      const int totalCs = static_cast<int>(std::llround(s * 100.0));
      const int cs = totalCs % 100;
      const int totalS = totalCs / 100;
      const int secs = totalS % 60;
      const int mins = totalS / 60;
      std::snprintf(buf, sizeof(buf), "%02d:%02d.%02d", mins, secs, cs);
      return buf;
    }
    case TimelinePanelState::TimecodeFormat::Smpte:
    default: {
      const int totalFrames = static_cast<int>(std::llround(s * static_cast<double>(safeFps)));
      const int ff = totalFrames % safeFps;
      const int totalS = totalFrames / safeFps;
      const int secs = totalS % 60;
      const int mins = totalS / 60;
      std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", mins, secs, ff);
      return buf;
    }
  }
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
    case iota::model::ElementType::ParticleForm:
      c = ImVec4(0.16f, 0.56f, 0.78f, 0.88f);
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
    case iota::model::ElementType::ParticleForm:
      return IM_COL32(85, 205, 255, 255);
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
    case iota::model::ElementType::Null:
      return IM_COL32(240, 82, 72, 255);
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

ImU32 markerColorU32(int colorIdx) noexcept {
  switch (std::clamp(colorIdx, 0, 4)) {
    case 1: return IM_COL32(250, 195, 72, 245);   // Amber
    case 2: return IM_COL32(95, 220, 130, 245);   // Green
    case 3: return IM_COL32(245, 105, 135, 245);  // Rose
    case 4: return IM_COL32(185, 130, 250, 245);  // Violet
    default: return IM_COL32(85, 210, 250, 245);  // Cyan
  }
}

bool isShaderAssetUri(std::string_view uri) noexcept {
  const auto dot = uri.rfind('.');
  if (dot == std::string_view::npos) return false;
  const std::string_view ext = uri.substr(dot);
  return eqCI(ext, ".glsl") || eqCI(ext, ".frag") || eqCI(ext, ".fs");
}

iota::model::Element createConfiguredElementForTimeline(const iota::model::Project& project,
                                                        iota::model::ElementType chosen) {
  auto newEl = iota::model::createDefaultElement(chosen);
  iota::model::assignFreshElementId(project, newEl);
  if (chosen == iota::model::ElementType::BlurEffect) {
    newEl.props.setInt("sourceCompositionIndex", 0, 0, 16, "1_appearance");
  } else if (chosen == iota::model::ElementType::CustomShader) {
    newEl.props.setString("TargetImage", "composition:0", "img", "1_appearance");
  }
  return newEl;
}

int instantiateAssetIntoComp(iota::model::Project& project, int compIdx, std::string_view uri) {
  if (compIdx < 0 || compIdx >= static_cast<int>(project.compositions.size()) || uri.empty()) {
    return -1;
  }
  // Prevent direct or indirect circular composition nesting
  const int refCompIdx = iota::model::resolveCompositionRefIndex(project, uri);
  if (refCompIdx >= 0 && iota::model::wouldCreateCompositionCycle(project, compIdx, refCompIdx)) {
    return -1;
  }
  iota::model::ElementType targetType = iota::model::ElementType::Image;
  if (iota::model::isVideoAssetUri(uri)) {
    targetType = iota::model::ElementType::Video;
  } else if (isShaderAssetUri(uri)) {
    targetType = iota::model::ElementType::CustomShader;
  }
  auto newEl = createConfiguredElementForTimeline(project, targetType);
  if (targetType == iota::model::ElementType::CustomShader) {
    newEl.props.setString("ShaderAsset", std::string(uri), "asset", "1_appearance");
  } else {
    iota::model::assignAssetToElement(newEl, uri, false);
  }
  std::string dispName(uri);
  if (dispName.rfind("local:", 0) == 0) {
    dispName = dispName.substr(6);
  } else if (dispName.rfind("internalres:", 0) == 0) {
    dispName = dispName.substr(12);
  } else if (refCompIdx >= 0 && refCompIdx < static_cast<int>(project.compositions.size())) {
    dispName = project.compositions[static_cast<size_t>(refCompIdx)].displayName;
  }
  if (!dispName.empty()) {
    newEl.displayName = dispName;
  }
  auto& elems = project.compositions[static_cast<size_t>(compIdx)].elements;
  elems.push_back(std::move(newEl));
  return static_cast<int>(elems.size()) - 1;
}

double snapCandidateTime(double rawSec,
                         double playheadLocalSec,
                         double compDurationSec,
                         const iota::model::Composition& comp,
                         int ignoreElemIdx,
                         const TimelinePanelState& state,
                         const std::vector<iota::model::KeyframeTrack>* tracks = nullptr,
                         bool ignoreSelectedKeys = false,
                         int targetFps = 60,
                         const std::vector<iota::model::TimelineMarker>* markers = nullptr,
                         double compStartSec = 0.0) noexcept {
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

  if (tracks != nullptr) {
    for (int ti = 0; ti < static_cast<int>(tracks->size()); ++ti) {
      const auto& tr = (*tracks)[static_cast<size_t>(ti)];
      if (tr.compositionIndex != state.activeCompIdx) continue;
      for (int ki = 0; ki < static_cast<int>(tr.keyframes.size()); ++ki) {
        if (ignoreSelectedKeys && state.isKeySelected(ti, ki)) continue;
        trySnap(tr.keyframes[static_cast<size_t>(ki)].timeSec);
      }
    }
  }

  if (markers != nullptr) {
    for (const auto& mk : *markers) {
      trySnap(mk.timeSec - compStartSec);
    }
  }

  if (!hitMagnetic && state.snapToFrames && targetFps > 0) {
    const double fpsD = static_cast<double>(std::clamp(targetFps, 1, 240));
    bestSec = std::max(0.0, std::round(rawSec * fpsD) / fpsD);
  }

  return std::max(0.0, bestSec);
}

std::optional<int> findReferencedSubComp(const iota::model::Project& project,
                                         const iota::model::Element& el) noexcept {
  const int compCount = static_cast<int>(project.compositions.size());
  if (el.type == iota::model::ElementType::BlurEffect) {
    const int sIdx = el.props.getInt("sourceCompositionIndex", 1);
    if (sIdx > 0 && sIdx < compCount) return sIdx;
  }
  for (const char* key : {"customImage", "TargetImage", "targetImage", "TargetImage1", "TargetImage2", "TargetImage3", "MaskImage", "emitterLayer"}) {
    const int idx = iota::model::resolveCompositionRefIndex(project, el.props.getString(key));
    if (idx >= 0 && idx < compCount) return idx;
  }
  return std::nullopt;
}

void drawKeyframeIcon(ImDrawList* dl,
                      ImVec2 center,
                      float r,
                      iota::model::KeyframeEasing easing,
                      bool selected) {
  const ImU32 fillCol = selected ? IM_COL32(95, 220, 255, 255) : IM_COL32(250, 208, 68, 255);
  const ImU32 lineCol = selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(25, 20, 10, 230);
  const float cx = center.x;
  const float cy = center.y;

  switch (easing) {
    case iota::model::KeyframeEasing::Hold: {
      const float hr = r * 0.85f;
      dl->AddRectFilled(ImVec2(cx - hr, cy - hr), ImVec2(cx + hr, cy + hr), fillCol);
      dl->AddRect(ImVec2(cx - hr, cy - hr), ImVec2(cx + hr, cy + hr), lineCol, 0.0f, 0, 1.1f);
      break;
    }
    case iota::model::KeyframeEasing::EaseInOut: {
      // Pinched hourglass shape (concave left & right sides)
      const float hx = r * 0.92f;
      const float hy = r * 1.0f;
      const float pinch = r * 0.28f;
      dl->AddTriangleFilled(ImVec2(cx - hx, cy - hy), ImVec2(cx + hx, cy - hy), ImVec2(cx, cy), fillCol);
      dl->AddTriangleFilled(ImVec2(cx - hx, cy + hy), ImVec2(cx + hx, cy + hy), ImVec2(cx, cy), fillCol);
      dl->AddRectFilled(ImVec2(cx - pinch, cy - hy * 0.5f), ImVec2(cx + pinch, cy + hy * 0.5f), fillCol);
      const ImVec2 pts[6] = {
          {cx - hx, cy - hy}, {cx + hx, cy - hy}, {cx + pinch, cy},
          {cx + hx, cy + hy}, {cx - hx, cy + hy}, {cx - pinch, cy},
      };
      dl->AddPolyline(pts, 6, lineCol, ImDrawFlags_Closed, 1.1f);
      break;
    }
    case iota::model::KeyframeEasing::EaseIn: {
      // Left-pointing half hourglass
      const float hx = r * 0.95f;
      const float hy = r * 1.0f;
      const ImVec2 pts[4] = {
          {cx + hx, cy - hy}, {cx - hx, cy}, {cx + hx, cy + hy}, {cx + hx * 0.45f, cy},
      };
      dl->AddTriangleFilled(pts[0], pts[1], pts[3], fillCol);
      dl->AddTriangleFilled(pts[2], pts[1], pts[3], fillCol);
      dl->AddPolyline(pts, 4, lineCol, ImDrawFlags_Closed, 1.1f);
      break;
    }
    case iota::model::KeyframeEasing::EaseOut: {
      // Right-pointing half hourglass
      const float hx = r * 0.95f;
      const float hy = r * 1.0f;
      const ImVec2 pts[4] = {
          {cx - hx, cy - hy}, {cx + hx, cy}, {cx - hx, cy + hy}, {cx - hx * 0.45f, cy},
      };
      dl->AddTriangleFilled(pts[0], pts[1], pts[3], fillCol);
      dl->AddTriangleFilled(pts[2], pts[1], pts[3], fillCol);
      dl->AddPolyline(pts, 4, lineCol, ImDrawFlags_Closed, 1.1f);
      break;
    }
    case iota::model::KeyframeEasing::CubicBezier: {
      dl->AddCircleFilled(center, r * 0.92f, fillCol, 14);
      dl->AddCircle(center, r * 0.92f, lineCol, 14, 1.1f);
      break;
    }
    case iota::model::KeyframeEasing::Linear:
    default: {
      dl->AddQuadFilled(ImVec2(cx, cy - r), ImVec2(cx + r, cy),
                        ImVec2(cx, cy + r), ImVec2(cx - r, cy), fillCol);
      dl->AddQuad(ImVec2(cx, cy - r), ImVec2(cx + r, cy),
                  ImVec2(cx, cy + r), ImVec2(cx - r, cy), lineCol, 1.0f);
      break;
    }
  }
}

bool drawSmallStopwatch(ImDrawList* dl,
                        ImVec2 pos,
                        float size,
                        bool armed,
                        bool* outClicked) {
  *outClicked = ImGui::InvisibleButton("##sw_tl", ImVec2(size, size));
  const bool hovered = ImGui::IsItemHovered();
  const ImVec2 c(pos.x + size * 0.5f, pos.y + size * 0.54f);
  const float r = size * 0.31f;
  if (hovered) {
    dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), IM_COL32(60, 74, 96, 130), 3.0f);
  }
  const ImU32 col = armed
                        ? (hovered ? IM_COL32(120, 230, 255, 255) : IM_COL32(65, 195, 245, 255))
                        : (hovered ? IM_COL32(210, 220, 235, 235) : IM_COL32(138, 148, 165, 210));
  dl->AddCircle(c, r, col, 14, armed ? 1.6f : 1.2f);
  dl->AddLine(ImVec2(c.x - r * 0.45f, c.y - r - 1.5f), ImVec2(c.x + r * 0.45f, c.y - r - 1.5f), col, 1.4f);
  dl->AddLine(c, ImVec2(c.x + r * 0.45f, c.y - r * 0.45f), col, 1.3f);
  return hovered;
}

std::string formatPropLabelForRow(iota::model::ElementType ownerType, std::string_view propPath) {
  const size_t dot = propPath.find('.');
  if (dot != std::string_view::npos) {
    const std::string base(propPath.substr(0, dot));
    const std::string_view suffix = propPath.substr(dot + 1);
    std::string disp = iota::model::formatPropertyDisplayName(ownerType, base);
    if (eqCI(suffix, "x")) disp += " X";
    else if (eqCI(suffix, "y")) disp += " Y";
    else disp += "." + std::string(suffix);
    return disp;
  }
  return iota::model::formatPropertyDisplayName(ownerType, std::string(propPath));
}

bool isPropertyKeyKeyframeable(const iota::model::PropertyEntry& entry) noexcept {
  const auto spec = iota::model::parseTypeTag(entry.typeTag);
  using iota::model::PropertyTypeTag;
  switch (spec.tag) {
    case PropertyTypeTag::Float:
    case PropertyTypeTag::Int:
    case PropertyTypeTag::Vec2f:
    case PropertyTypeTag::MVarFloat:
    case PropertyTypeTag::MVarVec2f:
    case PropertyTypeTag::ColorRgb:
    case PropertyTypeTag::ColorRgba:
    case PropertyTypeTag::ColorRgbHl:
    case PropertyTypeTag::ColorHsla4f:
    case PropertyTypeTag::ColorHslaAlpha4f:
    case PropertyTypeTag::Bool:
    case PropertyTypeTag::ProBool:
      return true;
    default:
      return false;
  }
}

void moveAndResortTracksWithSelection(iota::model::Project& project,
                                      TimelinePanelState& state,
                                      const std::vector<int>& dirtyTrackIndices) {
  for (int ti : dirtyTrackIndices) {
    if (ti < 0 || ti >= static_cast<int>(project.desktopTracks.size())) continue;
    auto& kfs = project.desktopTracks[static_cast<size_t>(ti)].keyframes;
    const int n = static_cast<int>(kfs.size());
    if (n <= 1) continue;

    bool alreadySorted = true;
    for (int i = 1; i < n; ++i) {
      if (kfs[static_cast<size_t>(i)].timeSec < kfs[static_cast<size_t>(i - 1)].timeSec) {
        alreadySorted = false;
        break;
      }
    }
    if (alreadySorted) continue;

    std::vector<int> perm(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) perm[static_cast<size_t>(i)] = i;
    std::stable_sort(perm.begin(), perm.end(), [&](int a, int b) {
      return kfs[static_cast<size_t>(a)].timeSec < kfs[static_cast<size_t>(b)].timeSec;
    });

    std::vector<iota::model::Keyframe> reordered;
    reordered.reserve(static_cast<size_t>(n));
    std::vector<int> invPerm(static_cast<size_t>(n), 0);
    for (int newIdx = 0; newIdx < n; ++newIdx) {
      const int oldIdx = perm[static_cast<size_t>(newIdx)];
      reordered.push_back(std::move(kfs[static_cast<size_t>(oldIdx)]));
      invPerm[static_cast<size_t>(oldIdx)] = newIdx;
    }
    kfs = std::move(reordered);

    for (auto& sel : state.selectedKeys) {
      if (sel.trackIdx == ti && sel.keyIdx >= 0 && sel.keyIdx < n) {
        sel.keyIdx = invPerm[static_cast<size_t>(sel.keyIdx)];
      }
    }
    for (auto& snap : state.dragKeySnapshots) {
      if (snap.trackIdx == ti && snap.keyIdx >= 0 && snap.keyIdx < n) {
        snap.keyIdx = invPerm[static_cast<size_t>(snap.keyIdx)];
      }
    }
    if (state.dragTrackIdx == ti && state.dragKeyIdx >= 0 && state.dragKeyIdx < n) {
      state.dragKeyIdx = invPerm[static_cast<size_t>(state.dragKeyIdx)];
    }
  }
  state.syncPrimaryKeyFromSelection();
}

void pruneInvalidSelectedKeys(const iota::model::Project& project, TimelinePanelState& state) {
  std::vector<TimelinePanelState::SelectedKeyRef> clean;
  clean.reserve(state.selectedKeys.size());
  for (const auto& s : state.selectedKeys) {
    if (s.trackIdx < 0 || s.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
    const auto& tr = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
    if (s.keyIdx < 0 || s.keyIdx >= static_cast<int>(tr.keyframes.size())) continue;
    bool dup = false;
    for (const auto& existing : clean) {
      if (existing == s) {
        dup = true;
        break;
      }
    }
    if (!dup) clean.push_back(s);
  }
  state.selectedKeys = std::move(clean);
  state.syncPrimaryKeyFromSelection();
}

struct MarqueeKeyHit {
  int trackIdx = -1;
  int keyIdx = -1;
  float x = 0.0f;
  float y = 0.0f;
};

}  // namespace

void renderTimelinePanel(iota::model::Project& project,
                         iota::audio::AudioEngine& audio,
                         const iota::engine::RenderFrameStats& frameStats,
                         float& visOffsetMs,
                         HierarchyPanelState& hierarchyState,
                         TimelinePanelState& state,
                         TimelineActions& actions,
                         bool hasLayerClipboard,
                         int targetFps,
                         std::unordered_set<std::string>& separatedVec2Props) {
  ImGui::Begin("Timeline");
  state.windowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  state.windowHovered = ImGui::IsWindowHovered(ImGuiFocusedFlags_RootAndChildWindows);

  const int numComps = static_cast<int>(project.compositions.size());
  const int safeFps = std::clamp(targetFps, 1, 240);
  const double kfTol = iota::model::keyframeTimeToleranceForFps(static_cast<double>(safeFps));

  if (state.followHierarchyComp && hierarchyState.primaryCompIdx != state.lastSyncedSelectedCompIdx) {
    state.activeCompIdx = hierarchyState.primaryCompIdx;
    state.lastSyncedSelectedCompIdx = hierarchyState.primaryCompIdx;
  }
  if (numComps > 0) {
    state.activeCompIdx = std::clamp(state.activeCompIdx, 0, numComps - 1);
  } else {
    state.activeCompIdx = 0;
  }

  pruneInvalidSelectedKeys(project, state);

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
  const std::string tcText = formatTimecode(globalPosSec, state.timecodeFormat, safeFps) + " / " +
                             formatTimecode(audioDurSec, state.timecodeFormat, safeFps) + "##tc_toggle";
  if (ImGui::SmallButton(tcText.c_str())) {
    state.timecodeFormat = static_cast<TimelinePanelState::TimecodeFormat>(
        (static_cast<int>(state.timecodeFormat) + 1) % 3);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Click to toggle display format: SMPTE (%dfps) / Seconds / Frames", safeFps);
  }

  ImGui::SameLine();
  float vol = audio.volume();
  ImGui::SetNextItemWidth(74.0f);
  if (ImGui::SliderFloat("##tl_vol", &vol, 0.0f, 1.2f, "Vol %.2f")) {
    audio.setVolume(vol);
  }

  ImGui::SameLine();
  ImGui::SetNextItemWidth(80.0f);
  ImGui::SliderFloat("##tl_off", &visOffsetMs, -250.0f, 250.0f, "%+.0f ms");

  ImGui::SameLine();
  ImGui::ProgressBar(std::clamp(frameStats.beat, 0.0f, 1.0f), ImVec2(52.0f, 0.0f), "Beat");

  ImGui::SameLine();
  ImGui::Checkbox("Snap", &state.snapEnabled);
  ImGui::SameLine();
  ImGui::Checkbox("Frames", &state.snapToFrames);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Quantize timeline/keyframe drags to %d fps frame grid when not snapping to a marker", safeFps);
  }
  ImGui::SameLine();
  ImGui::Checkbox("Grid", &state.showBeatGrid);
  if (state.showBeatGrid) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(56.0f);
    ImGui::DragFloat("##tl_bpm", &state.bpm, 0.5f, 30.0f, 300.0f, "%.0f BPM");
  }
  ImGui::SameLine();
  if (state.graphEditorActive) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.52f, 0.72f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.62f, 0.84f, 1.0f));
  }
  if (ImGui::SmallButton("Graph Editor")) {
    state.graphEditorActive = !state.graphEditorActive;
    if (state.graphEditorActive) {
      state.graphEditor.fitYRequested = true;
    }
  }
  if (state.graphEditorActive) {
    ImGui::PopStyleColor(2);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Toggle Timeline Graph Editor (Value & Speed Curves)");
  }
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

  auto makeInlineEffect = [&](iota::model::ElementType fxType) -> iota::model::Element {
    auto fx = iota::model::createDefaultElement(fxType);
    iota::model::assignFreshElementId(project, fx);
    if (fxType == iota::model::ElementType::BlurEffect) {
      fx.props.setInt("sourceCompositionIndex", 0, 0, 16, "1_appearance");
    } else {
      fx.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
      if (fx.props.contains("targetImage")) {
        fx.props.setString("targetImage", "composition:0", "img composition:0", "1_appearance");
      }
      if (fxType == iota::model::ElementType::MirrorEffect) {
        fx.props.setString("blendMode", "Opaque", "_child Alpha PreMulAlpha Screen Add AddAlpha Opaque", "1_appearance");
      }
    }
    return fx;
  };

  // --- Per-Composition Tab Strip + Sub-Comp Start/Dur Controls ---
  int compTabToDup = -1;
  int compTabToDel = -1;
  bool compTabAddNew = false;
  if (ImGui::BeginTabBar("##comp_timeline_tabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) {
    for (int ci = 0; ci < numComps; ++ci) {
      auto& comp = project.compositions[static_cast<size_t>(ci)];
      char tabLabel[160];
      std::snprintf(tabLabel, sizeof(tabLabel), "[%d] %s%s###tl_comp_%d",
                    ci, comp.displayName.c_str(), comp.effects.empty() ? "" : " [fx]", ci);
      const ImGuiTabItemFlags flags = (ci == state.activeCompIdx) ? ImGuiTabItemFlags_SetSelected : 0;
      const bool open = ImGui::BeginTabItem(tabLabel, nullptr, flags);
      if (ImGui::IsItemClicked()) {
        state.activeCompIdx = ci;
        if (hierarchyState.primaryCompIdx != ci || hierarchyState.primaryElemIdx != -1) {
          hierarchyState.selectComposition(ci);
          state.lastSyncedSelectedCompIdx = ci;
          actions.selectionChanged = true;
        }
      }
      if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Composition Settings & Effects")) {
          state.activeCompIdx = ci;
          hierarchyState.selectComposition(ci);
          state.lastSyncedSelectedCompIdx = ci;
          actions.selectionChanged = true;
        }
        if (ImGui::BeginMenu("Add Comp Effect")) {
          for (iota::model::ElementType fxType : iota::model::addableEffectTypes()) {
            const std::string fxName(iota::model::elementTypeToString(fxType));
            if (ImGui::MenuItem(fxName.c_str())) {
              comp.effects.push_back(makeInlineEffect(fxType));
              state.activeCompIdx = ci;
              hierarchyState.selectComposition(ci);
              state.lastSyncedSelectedCompIdx = ci;
              actions.selectionChanged = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Add Composition Effect: " + fxName;
              actions.statusMessage = "Added " + fxName + " to " + comp.displayName;
            }
          }
          ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Rename Composition...")) {
          state.openRenameCompPopup = true;
          state.renameCompIdx = ci;
          std::snprintf(state.renameCompBuf, sizeof(state.renameCompBuf), "%s", comp.displayName.c_str());
        }
        if (ImGui::MenuItem("Duplicate Composition")) {
          compTabToDup = ci;
        }
        if (project.compositions.size() > 1) {
          ImGui::Separator();
          if (ImGui::MenuItem("Delete Composition")) {
            compTabToDel = ci;
          }
        }
        ImGui::EndPopup();
      }
      if (open) {
        ImGui::EndTabItem();
      }
    }
    if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
      compTabAddNew = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Add new composition");
    }
    ImGui::EndTabBar();
  }

  if (compTabAddNew) {
    const int newIdx = iota::model::addComposition(project);
    state.activeCompIdx = newIdx;
    hierarchyState.selectComposition(newIdx);
    state.lastSyncedSelectedCompIdx = newIdx;
    actions.selectionChanged = true;
    actions.undoSnapshotNeeded = true;
    actions.editLabel = "Add Composition";
    actions.statusMessage = "Added Composition " + std::to_string(newIdx);
  } else if (compTabToDup >= 0 && compTabToDup < static_cast<int>(project.compositions.size())) {
    const int dupIdx = iota::model::duplicateComposition(project, compTabToDup);
    if (dupIdx >= 0) {
      state.activeCompIdx = dupIdx;
      hierarchyState.selectComposition(dupIdx);
      state.lastSyncedSelectedCompIdx = dupIdx;
      actions.selectionChanged = true;
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Duplicate Composition";
    }
  } else if (compTabToDel >= 0 && compTabToDel < static_cast<int>(project.compositions.size()) &&
             project.compositions.size() > 1) {
    const auto& dc = project.compositions[static_cast<size_t>(compTabToDel)];
    const int refCount = iota::model::countCompositionReferences(project, dc.id);
    if (refCount > 0) {
      state.openDeleteCompConfirm = true;
      state.deleteCompId = dc.id;
      state.deleteCompName = dc.displayName;
      state.deleteCompRefCount = refCount;
    } else if (iota::model::deleteCompositionById(project, dc.id)) {
      state.activeCompIdx = std::clamp(state.activeCompIdx, 0, static_cast<int>(project.compositions.size()) - 1);
      hierarchyState.selectComposition(state.activeCompIdx);
      state.lastSyncedSelectedCompIdx = state.activeCompIdx;
      actions.selectionChanged = true;
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Delete Composition";
    }
  }

  if (state.openDeleteCompConfirm) {
    ImGui::OpenPopup("##tl_confirm_del_comp");
    state.openDeleteCompConfirm = false;
  }
  if (ImGui::BeginPopupModal("##tl_confirm_del_comp", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Delete composition \"%s\"?", state.deleteCompName.c_str());
    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f),
                       "Referenced %d time(s) in other compositions.", state.deleteCompRefCount);
    ImGui::TextDisabled("All references to this composition will be safely cleared.");
    ImGui::Spacing();
    if (ImGui::Button("Delete & Clear References", ImVec2(190.0f, 0.0f))) {
      if (iota::model::deleteCompositionById(project, state.deleteCompId)) {
        state.activeCompIdx = std::clamp(state.activeCompIdx, 0, static_cast<int>(project.compositions.size()) - 1);
        hierarchyState.selectComposition(state.activeCompIdx);
        state.lastSyncedSelectedCompIdx = state.activeCompIdx;
        actions.selectionChanged = true;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Delete Composition";
      }
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  if (state.openRenameCompPopup) {
    ImGui::OpenPopup("##tl_rename_comp");
    state.openRenameCompPopup = false;
  }
  if (ImGui::BeginPopup("##tl_rename_comp")) {
    if (state.renameCompIdx >= 0 && state.renameCompIdx < static_cast<int>(project.compositions.size())) {
      ImGui::Text("Rename Composition [%d]", state.renameCompIdx);
      ImGui::SetNextItemWidth(220.0f);
      const bool enter = ImGui::InputText("##tl_ren_comp_in", state.renameCompBuf, sizeof(state.renameCompBuf),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
      if (ImGui::Button("Rename") || enter) {
        if (iota::model::renameComposition(project, state.renameCompIdx, state.renameCompBuf)) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Rename Composition";
        }
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    } else {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  const int curNumComps = static_cast<int>(project.compositions.size());
  state.activeCompIdx = std::clamp(state.activeCompIdx, 0, std::max(0, curNumComps - 1));
  auto& activeComp = project.compositions[static_cast<size_t>(state.activeCompIdx)];

  // --- AE Layer Action & Column Controls Row ---
  while (!state.compNavHistory.empty() &&
         iota::model::findCompositionIndexById(project, state.compNavHistory.back()) < 0) {
    state.compNavHistory.pop_back();
  }
  if (!state.compNavHistory.empty()) {
    const int parentIdx = iota::model::findCompositionIndexById(project, state.compNavHistory.back());
    if (parentIdx >= 0 && parentIdx != state.activeCompIdx) {
      const std::string backLbl = "<- " + project.compositions[static_cast<size_t>(parentIdx)].displayName;
      if (ImGui::SmallButton(backLbl.c_str())) {
        state.compNavHistory.pop_back();
        state.activeCompIdx = parentIdx;
        hierarchyState.selectComposition(parentIdx);
        state.lastSyncedSelectedCompIdx = parentIdx;
        actions.selectionChanged = true;
      }
      ImGui::SameLine();
    }
  }
  if (ImGui::SmallButton("+ Layer")) {
    ImGui::OpenPopup("##tl_add_layer_popup");
  }
  if (ImGui::BeginPopup("##tl_add_layer_popup")) {
    for (iota::model::ElementType chosen : iota::model::addableElementTypes()) {
      const std::string name(iota::model::elementTypeToString(chosen));
      if (ImGui::MenuItem(name.c_str())) {
        auto newEl = createConfiguredElementForTimeline(project, chosen);
        activeComp.elements.push_back(std::move(newEl));
        const int insertedIdx = static_cast<int>(activeComp.elements.size()) - 1;
        hierarchyState.selectSingleElement(state.activeCompIdx, insertedIdx);
        state.lastSyncedSelectedCompIdx = state.activeCompIdx;
        actions.selectionChanged = true;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Add " + name;
        actions.statusMessage = "Added " + name;
      }
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  {
    const bool compSelected = (hierarchyState.primaryCompIdx == state.activeCompIdx && hierarchyState.primaryElemIdx < 0);
    char compFxLbl[48];
    std::snprintf(compFxLbl, sizeof(compFxLbl), "Comp FX (%zu)", activeComp.effects.size());
    if (compSelected || !activeComp.effects.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Button,
                            compSelected ? ImVec4(0.18f, 0.50f, 0.72f, 1.0f) : ImVec4(0.16f, 0.34f, 0.46f, 1.0f));
    }
    if (ImGui::SmallButton(compFxLbl)) {
      hierarchyState.selectComposition(state.activeCompIdx);
      state.lastSyncedSelectedCompIdx = state.activeCompIdx;
      actions.selectionChanged = true;
    }
    if (compSelected || !activeComp.effects.empty()) {
      ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Select this composition in the Inspector to add/edit Composition Effects & Settings");
    }
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(135.0f);
  ImGui::InputTextWithHint("##tl_layer_search", "Filter layers...", state.layerSearchFilter, sizeof(state.layerSearchFilter));
  ImGui::SameLine();
  if (state.hideShyLayers) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.68f, 1.0f));
  }
  if (ImGui::SmallButton("Shy")) {
    state.hideShyLayers = !state.hideShyLayers;
  }
  if (state.hideShyLayers) ImGui::PopStyleColor();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Hide layers marked as Shy (toggle in Switches mode)");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton(state.showModesColumn ? "Modes (F4)" : "Switches (F4)")) {
    state.showModesColumn = !state.showModesColumn;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Toggle Timeline header column: Blend Modes vs. Lock/Shy Switches (F4)");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("+ Marker")) {
    iota::model::TimelineMarker mk;
    mk.timeSec = std::max(0.0, globalPosSec);
    mk.label = "Marker " + std::to_string(project.metadata.markers.size() + 1);
    project.metadata.markers.push_back(std::move(mk));
    std::sort(project.metadata.markers.begin(), project.metadata.markers.end(),
              [](const auto& a, const auto& b) { return a.timeSec < b.timeSec; });
    actions.undoSnapshotNeeded = true;
    actions.editLabel = "Add Timeline Marker";
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Drop a timeline marker at the playhead (M or Numpad *)");
  }
  {
    const bool hasWorkArea = (project.metadata.workAreaStartSec >= 0.0 || project.metadata.workAreaEndSec >= 0.0);
    if (hasWorkArea) {
      ImGui::SameLine();
      if (ImGui::Checkbox("Loop WA", &project.metadata.workAreaLoop)) {
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Toggle Work Area Loop";
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("Clear WA")) {
        project.metadata.workAreaStartSec = -1.0;
        project.metadata.workAreaEndSec = -1.0;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Reset Work Area";
      }
    }
  }

  float compStartFloat = std::max(0.0f, activeComp.props.getFloat("startOffsetSec", 0.0f));
  float compDurFloat = std::max(0.0f, activeComp.props.getFloat("durationSec", 0.0f));
  if (state.activeCompIdx > 0) {
    ImGui::SameLine();
    ImGui::TextDisabled("| Local:");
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

  const float geToolbarH = state.graphEditorActive ? 34.0f : 0.0f;
  const float availH = std::max(90.0f, ImGui::GetContentRegionAvail().y - geToolbarH);

  constexpr float kRulerH = 22.0f;
  const float waveformH = audio.hasTrack() ? 32.0f : 0.0f;
  constexpr float kRowH = 24.0f;
  constexpr float kSubRowH = 22.0f;
  const int nElems = static_cast<int>(activeComp.elements.size());

  // Gather tracks belonging to activeCompIdx (-1 for comp props, 0..N-1 for elements)
  std::vector<int> compPropTracks;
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

  // Build ordered visible property rows per expanded owner
  struct SubRowSpec {
    std::string propPath;
    int trackIdx = -1;
    bool fromTransform = false;
    bool fromPinned = false;
  };
  auto buildElemSubRows = [&](int ei) -> std::vector<SubRowSpec> {
    std::vector<SubRowSpec> rows;
    if (ei < 0 || ei >= nElems) return rows;
    const auto& el = activeComp.elements[static_cast<size_t>(ei)];
    const uint64_t oKey = makeTimelineOwnerKey(state.activeCompIdx, ei);
    const auto itRev = state.layerReveal.find(oKey);
    if (itRev == state.layerReveal.end() || !itRev->second.expanded) return rows;
    const auto& rev = itRev->second;
    const auto& trList = elemPropTracks[static_cast<size_t>(ei)];

    auto findTrackIdxFor = [&](std::string_view pPath) -> int {
      for (int ti : trList) {
        if (eqCI(project.desktopTracks[static_cast<size_t>(ti)].propertyPath, pPath)) {
          return ti;
        }
      }
      return -1;
    };
    auto appendProp = [&](const std::string& pPath, bool fromT, bool fromPin) {
      for (const auto& r : rows) {
        if (eqCI(r.propPath, pPath)) return;
      }
      const int ti = findTrackIdxFor(pPath);
      rows.push_back({pPath, ti, fromT, fromPin});
    };

    if (!rev.onlyAnimated) {
      if (rev.showTransform) {
        auto appendTransformProp = [&](const char* keyName) {
          if (!el.props.contains(keyName)) return;
          const auto* entry = el.props.find(keyName);
          const auto spec = entry ? iota::model::parseTypeTag(entry->typeTag) : iota::model::ParsedTypeSpec{};
          const bool canSep = (spec.tag == iota::model::PropertyTypeTag::Vec2f ||
                               spec.tag == iota::model::PropertyTypeTag::MVarVec2f);
          if (canSep && isVec2PropertySeparated(project.desktopTracks, separatedVec2Props,
                                                state.activeCompIdx, ei, keyName)) {
            appendProp(std::string(keyName) + ".x", true, false);
            appendProp(std::string(keyName) + ".y", true, false);
          } else {
            appendProp(keyName, true, false);
          }
        };
        appendTransformProp("position");
        appendTransformProp("scale");
        appendTransformProp("rotation");
        appendTransformProp("opacity");
      }
      std::vector<std::string> sortedPins(rev.pinnedProps.begin(), rev.pinnedProps.end());
      std::sort(sortedPins.begin(), sortedPins.end());
      for (const auto& pin : sortedPins) {
        const auto* entry = el.props.find(pin);
        const auto spec = entry ? iota::model::parseTypeTag(entry->typeTag) : iota::model::ParsedTypeSpec{};
        const bool canSep = (spec.tag == iota::model::PropertyTypeTag::Vec2f ||
                             spec.tag == iota::model::PropertyTypeTag::MVarVec2f);
        if (canSep && isVec2PropertySeparated(project.desktopTracks, separatedVec2Props,
                                              state.activeCompIdx, ei, pin)) {
          appendProp(pin + ".x", false, true);
          appendProp(pin + ".y", false, true);
        } else {
          appendProp(pin, false, true);
        }
      }
    }

    for (int ti : trList) {
      const auto& pPath = project.desktopTracks[static_cast<size_t>(ti)].propertyPath;
      appendProp(pPath, false, false);
    }
    return rows;
  };

  std::vector<std::vector<SubRowSpec>> elemSubRows(static_cast<size_t>(nElems));
  for (int ei = 0; ei < nElems; ++ei) {
    elemSubRows[static_cast<size_t>(ei)] = buildElemSubRows(ei);
  }

  const bool hasCompRow = !compPropTracks.empty();
  const auto compRevIt = state.layerReveal.find(makeTimelineOwnerKey(state.activeCompIdx, -1));
  const bool compRowExpanded = hasCompRow && compRevIt != state.layerReveal.end() && compRevIt->second.expanded;

  // Build AE display order: top row = frontmost (highest index in elements), respecting search & Shy filter.
  std::vector<int> displayOrder;
  displayOrder.reserve(static_cast<size_t>(nElems));
  for (int ei = nElems - 1; ei >= 0; --ei) {
    const auto& el = activeComp.elements[static_cast<size_t>(ei)];
    if (state.hideShyLayers && el.props.getBool("shy", false)) {
      continue;
    }
    if (state.layerSearchFilter[0] != '\0') {
      const std::string_view typeStr = iota::model::elementTypeToString(el.type);
      if (!containsCI(el.displayName, state.layerSearchFilter) &&
          !containsCI(typeStr, state.layerSearchFilter)) {
        continue;
      }
    }
    displayOrder.push_back(ei);
  }

  float totalRowsH = 0.0f;
  if (hasCompRow) {
    totalRowsH += kRowH;
    if (compRowExpanded) totalRowsH += static_cast<float>(compPropTracks.size()) * kSubRowH;
  }
  for (int ei : displayOrder) {
    totalRowsH += kRowH;
    const auto& sr = elemSubRows[static_cast<size_t>(ei)];
    const auto revIt = state.layerReveal.find(makeTimelineOwnerKey(state.activeCompIdx, ei));
    const bool expanded = (revIt != state.layerReveal.end() && revIt->second.expanded);
    if (expanded) {
      totalRowsH += static_cast<float>(sr.size()) * kSubRowH;
      const auto& el = activeComp.elements[static_cast<size_t>(ei)];
      if (!revIt->second.onlyAnimated && el.type != iota::model::ElementType::AudioProvider) {
        totalRowsH += kSubRowH;  // "+ Property..." row
      }
    }
  }

  std::vector<int> graphVisibleTracks;
  auto pushUniqueGraphTrack = [&](int ti) {
    if (ti < 0) return;
    if (std::find(graphVisibleTracks.begin(), graphVisibleTracks.end(), ti) == graphVisibleTracks.end()) {
      graphVisibleTracks.push_back(ti);
    }
  };
  if (compRowExpanded) {
    for (int ti : compPropTracks) pushUniqueGraphTrack(ti);
  }
  for (int ei = 0; ei < nElems; ++ei) {
    for (const auto& sr : elemSubRows[static_cast<size_t>(ei)]) {
      if (sr.trackIdx >= 0) pushUniqueGraphTrack(sr.trackIdx);
    }
  }
  if (graphVisibleTracks.empty()) {
    for (int ei = 0; ei < nElems; ++ei) {
      if (!hierarchyState.isElementSelected(state.activeCompIdx, ei)) continue;
      for (int ti : elemPropTracks[static_cast<size_t>(ei)]) pushUniqueGraphTrack(ti);
    }
  }
  if (graphVisibleTracks.empty()) {
    for (int ti : compPropTracks) pushUniqueGraphTrack(ti);
    for (int ei = 0; ei < nElems; ++ei) {
      for (int ti : elemPropTracks[static_cast<size_t>(ei)]) pushUniqueGraphTrack(ti);
    }
  }

  int ctxLayerElem = -1;
  bool openKeyPopup = false;
  bool openPropCtxPopup = false;
  int propCtxElemIdx = -1;
  std::string propCtxPath;
  bool propCtxCanSeparate = false;
  bool propCtxIsSeparated = false;

  std::vector<MarqueeKeyHit> marqueeHits;
  std::vector<float> layerRowBoundariesY;
  std::vector<int> layerRowInsertIdx;
  layerRowBoundariesY.reserve(displayOrder.size() + 1);
  layerRowInsertIdx.reserve(displayOrder.size() + 1);
  bool openRulerCtxPopup = false;
  double rulerCtxClickSec = 0.0;

  if (ImGui::BeginChild("##timeline_split_scroll", ImVec2(-FLT_MIN, availH), ImGuiChildFlags_Borders,
                        ImGuiWindowFlags_HorizontalScrollbar)) {
    const ImVec2 winPos = ImGui::GetCursorScreenPos();
    const float totalW = std::max(380.0f, ImGui::GetContentRegionAvail().x);
    state.headerWidth = std::clamp(state.headerWidth, 220.0f, std::min(640.0f, totalW - 140.0f));
    const float headerW = state.headerWidth;
    const float trackW = totalW - headerW;

    if (requestFitZoom) {
      state.viewStartSec = 0.0;
      state.pixelsPerSec = std::clamp((trackW - 16.0) / std::max(1.0, timelineSpanSec), 4.0, 400.0);
    }

    const float contentH = kRulerH + waveformH + std::max(kRowH, totalRowsH) + 12.0f;
    const float trackX0 = winPos.x + headerW;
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

    if (!state.graphEditorActive && state.showBeatGrid && state.bpm > 1.0f) {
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
      const std::string lbl = formatTimecode(t, state.timecodeFormat, safeFps);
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

    const bool showParentCol = (headerW >= 340.0f);
    const bool showMatteCol = (headerW >= 420.0f);
    const bool showModeSwCol = (headerW >= 290.0f);
    const float parentColW = showParentCol ? 82.0f : 0.0f;
    const float matteColW = showMatteCol ? 84.0f : 0.0f;
    const float modeSwColW = showModeSwCol ? 78.0f : 0.0f;
    const float totalRightColsW = parentColW + matteColW + modeSwColW;

    dl->AddRectFilled(winPos, ImVec2(trackX0, winPos.y + kRulerH), IM_COL32(28, 33, 42, 255));
    dl->AddText(ImVec2(winPos.x + 8.0f, winPos.y + 4.0f), IM_COL32(185, 198, 218, 255), "#  Layer / Property");
    {
      float hdrColX = trackX0 - totalRightColsW + 4.0f;
      if (showModeSwCol) {
        dl->AddText(ImVec2(hdrColX, winPos.y + 4.0f), IM_COL32(145, 165, 192, 220),
                    state.showModesColumn ? "Mode" : "Switches");
        hdrColX += modeSwColW;
      }
      if (showMatteCol) {
        dl->AddText(ImVec2(hdrColX, winPos.y + 4.0f), IM_COL32(145, 165, 192, 220), "TrkMat");
        hdrColX += matteColW;
      }
      if (showParentCol) {
        dl->AddText(ImVec2(hdrColX, winPos.y + 4.0f), IM_COL32(145, 165, 192, 220), "Parent");
      }
    }
    if (audio.hasTrack()) {
      dl->AddRectFilled(ImVec2(winPos.x, waveY0), ImVec2(trackX0, waveY1), IM_COL32(20, 26, 35, 255));
      std::string title = audio.currentTitle();
      if (title.empty()) title = "Audio Track";
      dl->PushClipRect(ImVec2(winPos.x, waveY0), ImVec2(trackX0 - 4.0f, waveY1), true);
      dl->AddText(ImVec2(winPos.x + 8.0f, waveY0 + 8.0f), IM_COL32(105, 205, 240, 255), title.c_str());
      dl->PopClipRect();
      dl->AddLine(ImVec2(winPos.x, waveY1), ImVec2(trackX0, waveY1), IM_COL32(48, 56, 70, 255));
    }

    // --- Work Area Bar & Handles on Ruler ---
    const bool hasWorkArea = (project.metadata.workAreaStartSec >= 0.0 || project.metadata.workAreaEndSec >= 0.0);
    if (hasWorkArea) {
      const double waStartGlobal = (project.metadata.workAreaStartSec >= 0.0) ? project.metadata.workAreaStartSec : 0.0;
      const double waEndGlobal = (project.metadata.workAreaEndSec >= 0.0)
                                     ? project.metadata.workAreaEndSec
                                     : std::max(waStartGlobal + 0.1, audioDurSec > 0.0 ? audioDurSec : timelineSpanSec);
      const float waX0 = secToX(waStartGlobal - compStartSec);
      const float waX1 = secToX(waEndGlobal - compStartSec);
      const float waVis0 = std::clamp(waX0, trackX0, trackX1);
      const float waVis1 = std::clamp(waX1, trackX0, trackX1);
      dl->PushClipRect(ImVec2(trackX0, winPos.y), ImVec2(trackX1, winPos.y + contentH), true);
      if (waVis1 > waVis0 + 1.0f) {
        dl->AddRectFilled(ImVec2(waVis0, winPos.y), ImVec2(waVis1, winPos.y + 6.0f), IM_COL32(65, 175, 235, 195));
        dl->AddRectFilled(ImVec2(waVis0, winPos.y + kRulerH), ImVec2(waVis1, winPos.y + contentH),
                          IM_COL32(55, 140, 195, 16));
      }
      if (waX0 >= trackX0 - 4.0f && waX0 <= trackX1 + 4.0f) {
        dl->AddRectFilled(ImVec2(waX0 - 3.0f, winPos.y), ImVec2(waX0 + 3.0f, winPos.y + 11.0f),
                          IM_COL32(110, 215, 255, 245), 1.5f);
      }
      if (waX1 >= trackX0 - 4.0f && waX1 <= trackX1 + 4.0f) {
        dl->AddRectFilled(ImVec2(waX1 - 3.0f, winPos.y), ImVec2(waX1 + 3.0f, winPos.y + 11.0f),
                          IM_COL32(110, 215, 255, 245), 1.5f);
      }
      dl->PopClipRect();

      if (waX0 >= trackX0 - 6.0f && waX0 <= trackX1 + 6.0f) {
        ImGui::SetCursorScreenPos(ImVec2(waX0 - 5.0f, winPos.y));
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##wa_left", ImVec2(10.0f, 12.0f));
        if (ImGui::IsItemHovered() || state.dragKind == TimelinePanelState::DragKind::WorkAreaLeft) {
          ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
          ImGui::SetTooltip("Work Area Start (%.2fs) - drag or press B", waStartGlobal);
        }
        if (ImGui::IsItemActivated()) {
          state.dragKind = TimelinePanelState::DragKind::WorkAreaLeft;
          state.dragMutated = false;
        }
      }
      if (waX1 >= trackX0 - 6.0f && waX1 <= trackX1 + 6.0f) {
        ImGui::SetCursorScreenPos(ImVec2(waX1 - 5.0f, winPos.y));
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##wa_right", ImVec2(10.0f, 12.0f));
        if (ImGui::IsItemHovered() || state.dragKind == TimelinePanelState::DragKind::WorkAreaRight) {
          ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
          ImGui::SetTooltip("Work Area End (%.2fs) - drag or press N", waEndGlobal);
        }
        if (ImGui::IsItemActivated()) {
          state.dragKind = TimelinePanelState::DragKind::WorkAreaRight;
          state.dragMutated = false;
        }
      }
    }

    // --- Timeline Markers on Ruler ---
    {
      dl->PushClipRect(ImVec2(trackX0, winPos.y), ImVec2(trackX1, winPos.y + contentH), true);
      for (int mi = 0; mi < static_cast<int>(project.metadata.markers.size()); ++mi) {
        const auto& mk = project.metadata.markers[static_cast<size_t>(mi)];
        const float mx = secToX(mk.timeSec - compStartSec);
        if (mx < trackX0 - 8.0f || mx > trackX1 + 8.0f) continue;
        const ImU32 mCol = markerColorU32(mk.colorIndex);
        dl->AddLine(ImVec2(mx, winPos.y + kRulerH), ImVec2(mx, winPos.y + contentH),
                    (mCol & 0x00FFFFFFu) | (0x48u << 24), 1.0f);
        dl->AddTriangleFilled(ImVec2(mx - 5.0f, winPos.y + 10.0f),
                              ImVec2(mx + 5.0f, winPos.y + 10.0f),
                              ImVec2(mx, winPos.y + kRulerH),
                              mCol);
        if (!mk.label.empty()) {
          dl->AddText(ImVec2(mx + 6.0f, winPos.y + 8.0f), mCol, mk.label.c_str());
        }
      }
      dl->PopClipRect();

      for (int mi = 0; mi < static_cast<int>(project.metadata.markers.size()); ++mi) {
        const auto& mk = project.metadata.markers[static_cast<size_t>(mi)];
        const float mx = secToX(mk.timeSec - compStartSec);
        if (mx < trackX0 - 6.0f || mx > trackX1 + 6.0f) continue;
        ImGui::PushID(40000 + mi);
        ImGui::SetCursorScreenPos(ImVec2(mx - 6.0f, winPos.y + 8.0f));
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##mk_hit", ImVec2(12.0f, kRulerH - 8.0f));
        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("%s @ %.3fs\nDrag to move, double-click or right-click to edit",
                            mk.label.empty() ? "Marker" : mk.label.c_str(), mk.timeSec);
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          state.openMarkerEditPopup = true;
          state.editMarkerIdx = mi;
          std::snprintf(state.markerLabelBuf, sizeof(state.markerLabelBuf), "%s", mk.label.c_str());
          state.markerColorIdx = mk.colorIndex;
          state.dragKind = TimelinePanelState::DragKind::None;
        } else if (ImGui::IsItemActivated()) {
          state.dragKind = TimelinePanelState::DragKind::Marker;
          state.dragMarkerIdx = mi;
          state.dragStartMouseX = mousePos.x;
          state.dragInitMarkerSec = mk.timeSec;
          state.dragMutated = false;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
          state.openMarkerEditPopup = true;
          state.editMarkerIdx = mi;
          std::snprintf(state.markerLabelBuf, sizeof(state.markerLabelBuf), "%s", mk.label.c_str());
          state.markerColorIdx = mk.colorIndex;
        }
        ImGui::PopID();
      }
    }

    // Ruler scrub
    ImGui::SetCursorScreenPos(ImVec2(trackX0, winPos.y));
    ImGui::InvisibleButton("##ruler_scrub", ImVec2(std::max(1.0f, trackW), kRulerH + waveformH));
    if (ImGui::IsItemActivated()) {
      state.dragKind = TimelinePanelState::DragKind::Playhead;
      const double localSec = snapCandidateTime(
          xToSec(mousePos.x), compLocalPosSec, compDurSec, activeComp, -1, state,
          &project.desktopTracks, false, safeFps, &project.metadata.markers, compStartSec);
      const double gTarget = std::clamp(localSec + compStartSec, 0.0,
                                        std::max(0.1, audioDurSec > 0.0 ? audioDurSec : timelineSpanSec));
      actions.requestSeek = true;
      actions.seekTargetSec = gTarget;
      actions.seekCommitResetSim = true;
      state.dragLastSeekSec = gTarget;
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      openRulerCtxPopup = true;
      rulerCtxClickSec = std::max(0.0, xToSec(mousePos.x) + compStartSec);
    }

    // Background marquee catch area on track canvas (allows overlapping foreground items)
    if (!state.graphEditorActive) {
      ImGui::SetCursorScreenPos(ImVec2(trackX0 + 3.0f, waveY1));
      ImGui::SetNextItemAllowOverlap();
      ImGui::InvisibleButton("##tl_marquee_bg", ImVec2(std::max(1.0f, trackW - 3.0f), std::max(kRowH, totalRowsH + 8.0f)));
      if (ImGui::IsItemActivated()) {
        state.dragKind = TimelinePanelState::DragKind::MarqueeSelect;
        state.marqueeStartX = mousePos.x;
        state.marqueeStartY = mousePos.y;
        state.marqueeCurX = mousePos.x;
        state.marqueeCurY = mousePos.y;
        state.marqueeAdditive = ImGui::GetIO().KeyShift;
        if (!state.marqueeAdditive) {
          state.clearKeySelection();
        }
      }
    }

    // Resizable Header Splitter
    ImGui::SetCursorScreenPos(ImVec2(trackX0 - 3.0f, winPos.y));
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##hdr_split", ImVec2(6.0f, contentH));
    if (ImGui::IsItemHovered() || state.dragKind == TimelinePanelState::DragKind::HeaderResize) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      dl->AddLine(ImVec2(trackX0, winPos.y), ImVec2(trackX0, winPos.y + contentH), IM_COL32(95, 195, 245, 220), 2.0f);
    }
    if (ImGui::IsItemActivated()) {
      state.dragKind = TimelinePanelState::DragKind::HeaderResize;
      state.dragStartMouseX = mousePos.x;
      state.dragInitHeaderWidth = state.headerWidth;
    }

    // Helper to begin keyframe drag or Alt-stretch from current selection
    auto startKeyDrag = [&](int grabbedTrackIdx, int grabbedKeyIdx, double grabbedTimeSec) {
      state.dragTrackIdx = grabbedTrackIdx;
      state.dragKeyIdx = grabbedKeyIdx;
      state.dragStartMouseX = mousePos.x;
      state.dragInitKeyTimeSec = grabbedTimeSec;
      state.dragMutated = false;
      state.dragKeySnapshots.clear();

      double minT = grabbedTimeSec;
      double maxT = grabbedTimeSec;
      for (const auto& sel : state.selectedKeys) {
        if (sel.trackIdx < 0 || sel.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
        const auto& kfs = project.desktopTracks[static_cast<size_t>(sel.trackIdx)].keyframes;
        if (sel.keyIdx < 0 || sel.keyIdx >= static_cast<int>(kfs.size())) continue;
        const double t = kfs[static_cast<size_t>(sel.keyIdx)].timeSec;
        state.dragKeySnapshots.push_back({sel.trackIdx, sel.keyIdx, t});
        minT = std::min(minT, t);
        maxT = std::max(maxT, t);
      }
      state.dragMinSelectedInitTimeSec = minT;

      if (ImGui::GetIO().KeyAlt && state.dragKeySnapshots.size() >= 2 && (maxT - minT) > 1e-4) {
        state.dragKind = TimelinePanelState::DragKind::KeyframeStretch;
        state.dragStretchAnchorSec = (grabbedTimeSec <= 0.5 * (minT + maxT)) ? maxT : minT;
        state.dragStretchInitSpanSec = grabbedTimeSec - state.dragStretchAnchorSec;
      } else {
        state.dragKind = TimelinePanelState::DragKind::Keyframe;
      }
    };

    // Helper to render property dope-sheet sub-rows for comp (-1) or layer (elemIdx >= 0)
    float cursorY = waveY1;
    auto drawSubRows = [&](int ownerElemIdx,
                           iota::model::ElementType ownerType,
                           iota::model::PropertyBag& ownerBag,
                           const std::vector<SubRowSpec>& specs) {
      for (int si = 0; si < static_cast<int>(specs.size()); ++si) {
        const auto& rowSpec = specs[static_cast<size_t>(si)];
        const std::string& pPath = rowSpec.propPath;
        const auto* trPtr = iota::model::findKeyframeTrack(
            project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath);
        int ti = -1;
        if (trPtr != nullptr) {
          ti = static_cast<int>(trPtr - project.desktopTracks.data());
        }
        const bool hasTrack = (trPtr != nullptr && !trPtr->keyframes.empty());

        const float sy0 = cursorY;
        const float sy1 = sy0 + kSubRowH;
        const float midY = 0.5f * (sy0 + sy1);
        cursorY = sy1;

        bool rowHasSel = false;
        if (ti >= 0) {
          for (const auto& sel : state.selectedKeys) {
            if (sel.trackIdx == ti) {
              rowHasSel = true;
              break;
            }
          }
        }
        dl->AddRectFilled(ImVec2(winPos.x, sy0), ImVec2(trackX0 - 1.0f, sy1),
                          rowHasSel ? IM_COL32(30, 42, 58, 255) : IM_COL32(18, 21, 26, 255));
        dl->AddRectFilled(ImVec2(trackX0 + 1.0f, sy0), ImVec2(trackX1, sy1),
                          rowHasSel ? IM_COL32(22, 30, 42, 200) : IM_COL32(14, 17, 22, 255));
        dl->AddLine(ImVec2(winPos.x, sy1), ImVec2(trackX1, sy1), IM_COL32(30, 35, 44, 200));

        ImGui::PushID(10000 + (ownerElemIdx + 2) * 512 + si);

        // Determine current value & type for stopwatch / inline scrubber
        iota::model::KeyframeValueType valType =
            hasTrack ? trPtr->valueType : iota::model::inferKeyframeValueType(ownerBag, pPath);
        iota::model::KeyframeValue curVal =
            hasTrack ? iota::model::evaluateKeyframeTrack(*trPtr, std::max(0.0, compLocalPosSec))
                     : iota::model::readPropertyAsKeyframeValue(ownerBag, pPath, &valType);

        // Check bounds & separate-dimensions capability on underlying entry
        iota::model::ParsedTypeSpec pSpec{};
        bool canSeparate = false;
        bool isSeparated = false;
        {
          const size_t dot = pPath.find('.');
          const std::string baseKey = (dot == std::string::npos) ? pPath : pPath.substr(0, dot);
          if (const auto* e = ownerBag.find(baseKey)) {
            pSpec = iota::model::parseTypeTag(e->typeTag);
            if (dot == std::string::npos &&
                (pSpec.tag == iota::model::PropertyTypeTag::Vec2f ||
                 pSpec.tag == iota::model::PropertyTypeTag::MVarVec2f)) {
              canSeparate = true;
              isSeparated = isVec2PropertySeparated(project.desktopTracks, separatedVec2Props,
                                                    state.activeCompIdx, ownerElemIdx, pPath);
            }
          }
        }

        // 1. Stopwatch icon at left of sub-row header
        const ImVec2 swPos(winPos.x + 14.0f, sy0 + 2.0f);
        ImGui::SetCursorScreenPos(swPos);
        bool swClicked = false;
        if (drawSmallStopwatch(dl, swPos, 18.0f, hasTrack, &swClicked)) {
          ImGui::SetTooltip("%s", hasTrack ? "Toggle Stopwatch Off (clear track)"
                                           : "Time-Vary Stopwatch (animate property)");
        }
        if (swClicked) {
          if (!hasTrack) {
            iota::model::upsertKeyframePreservingEasing(
                project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath,
                valType, std::max(0.0, compLocalPosSec), curVal, kfTol);
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Animate " + pPath;
          } else if (trPtr->keyframes.size() <= 1) {
            iota::model::applyKeyframeValueToPropertyBag(ownerBag, pPath, curVal);
            iota::model::removeKeyframeTrack(
                project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath);
            pruneInvalidSelectedKeys(project, state);
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Clear Keyframes on " + pPath;
          } else {
            state.openClearTrackConfirm = true;
            state.confirmClearCompIdx = state.activeCompIdx;
            state.confirmClearElemIdx = ownerElemIdx;
            state.confirmClearKeyCount = static_cast<int>(trPtr->keyframes.size());
            state.confirmClearPropPath = pPath;
            state.confirmClearBakedVal = curVal;
          }
        }

        // Right-aligned controls layout: [value widget] [<] [◆] [>]
        constexpr float kNavW = 46.0f;
        const float valWidgetW = std::clamp(headerW * 0.29f, 52.0f, 108.0f);
        const float navX = trackX0 - kNavW - 3.0f;
        const float valX = navX - valWidgetW - 4.0f;
        const float labelX = winPos.x + 35.0f;
        const float labelMaxW = std::max(28.0f, valX - labelX - 4.0f);

        // 2. Clickable Property Label (selects all keyframes on track / context menu)
        const std::string dispLbl = formatPropLabelForRow(ownerType, pPath);
        ImGui::SetCursorScreenPos(ImVec2(labelX, sy0 + 1.0f));
        dl->PushClipRect(ImVec2(labelX, sy0), ImVec2(valX - 2.0f, sy1), true);
        if (ImGui::InvisibleButton("##prop_lbl_hit", ImVec2(labelMaxW, kSubRowH - 2.0f))) {
          if (ti >= 0) {
            if (!ImGui::GetIO().KeyShift) state.selectedKeys.clear();
            const int kc = static_cast<int>(project.desktopTracks[static_cast<size_t>(ti)].keyframes.size());
            for (int ki = 0; ki < kc; ++ki) {
              if (!state.isKeySelected(ti, ki)) {
                state.selectedKeys.push_back({ti, ki});
              }
            }
            state.syncPrimaryKeyFromSelection();
          }
        }
        const bool lblHovered = ImGui::IsItemHovered();
        const ImU32 lblCol = hasTrack
                                 ? (lblHovered ? IM_COL32(140, 230, 255, 255) : IM_COL32(115, 210, 248, 255))
                                 : (lblHovered ? IM_COL32(230, 238, 248, 255) : IM_COL32(185, 198, 218, 235));
        dl->AddText(ImVec2(labelX, sy0 + 4.0f), lblCol, dispLbl.c_str());
        dl->PopClipRect();
        if (lblHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
          openPropCtxPopup = true;
          propCtxElemIdx = ownerElemIdx;
          propCtxPath = pPath;
          propCtxCanSeparate = canSeparate;
          propCtxIsSeparated = isSeparated;
        }
        if (lblHovered && ImGui::GetIO().MouseDown[0] == false) {
          ImGui::SetTooltip("%s (%s) — Click to select track keyframes", dispLbl.c_str(), pPath.c_str());
        }

        // 3. Inline Scrubbable Value Widget
        ImGui::SetCursorScreenPos(ImVec2(valX, sy0 + 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
        ImGui::SetNextItemWidth(valWidgetW);
        if (hasTrack) {
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
        }
        bool inlineEdited = false;
        iota::model::KeyframeValue newInlineVal = curVal;
        switch (valType) {
          case iota::model::KeyframeValueType::Bool: {
            bool bv = std::get_if<bool>(&curVal) ? *std::get_if<bool>(&curVal) : false;
            if (ImGui::Checkbox("##iv", &bv)) {
              inlineEdited = true;
              newInlineVal = bv;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Toggle " + pPath;
            }
            break;
          }
          case iota::model::KeyframeValueType::Int: {
            int iv = 0;
            if (const auto* p = std::get_if<int64_t>(&curVal)) iv = static_cast<int>(*p);
            const int loI = pSpec.hasBounds ? static_cast<int>(pSpec.minVal) : -10000;
            const int hiI = pSpec.hasBounds ? static_cast<int>(pSpec.maxVal) : 10000;
            if (ImGui::DragInt("##iv", &iv, 0.25f, loI, hiI)) {
              inlineEdited = true;
              newInlineVal = static_cast<int64_t>(iv);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = (hasTrack ? "Keyframe " : "Edit ") + pPath;
            }
            break;
          }
          case iota::model::KeyframeValueType::Vec2: {
            iota::core::Vec2 v2{};
            if (const auto* p = std::get_if<iota::core::Vec2>(&curVal)) v2 = *p;
            float arr[2] = {v2.x, v2.y};
            const float lo = pSpec.hasBounds ? pSpec.minVal : -10.0f;
            const float hi = pSpec.hasBounds ? pSpec.maxVal : 10.0f;
            if (ImGui::DragFloat2("##iv", arr, 0.005f, lo, hi, "%.2f")) {
              inlineEdited = true;
              newInlineVal = iota::core::Vec2{arr[0], arr[1]};
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = (hasTrack ? "Keyframe " : "Edit ") + pPath;
            }
            break;
          }
          case iota::model::KeyframeValueType::ColorRgba: {
            iota::core::ColorRgba c{255, 255, 255, 255};
            if (const auto* p = std::get_if<iota::core::ColorRgba>(&curVal)) c = *p;
            float f4[4]{};
            c.toFloat4(f4);
            if (ImGui::ColorEdit4("##iv", f4, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaPreviewHalf)) {
              inlineEdited = true;
              newInlineVal = iota::core::ColorRgba::fromFloat4(f4);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = (hasTrack ? "Keyframe " : "Edit ") + pPath;
            }
            break;
          }
          case iota::model::KeyframeValueType::ColorHsla: {
            iota::core::ColorHslaNorm h{};
            if (const auto* p = std::get_if<iota::core::ColorHslaNorm>(&curVal)) h = *p;
            float f4[4]{};
            h.toRgba().toFloat4(f4);
            if (ImGui::ColorEdit4("##iv", f4, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaPreviewHalf)) {
              inlineEdited = true;
              newInlineVal = iota::core::ColorHslaNorm::fromRgba(iota::core::ColorRgba::fromFloat4(f4));
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = (hasTrack ? "Keyframe " : "Edit ") + pPath;
            }
            break;
          }
          case iota::model::KeyframeValueType::Float:
          default: {
            float fv = 0.0f;
            if (const auto* p = std::get_if<float>(&curVal)) fv = *p;
            const float lo = pSpec.hasBounds ? pSpec.minVal : -1000.0f;
            const float hi = pSpec.hasBounds ? pSpec.maxVal : 1000.0f;
            const float spd = (hi - lo <= 2.5f) ? 0.005f : 0.05f;
            if (ImGui::DragFloat("##iv", &fv, spd, lo, hi, "%.2f")) {
              inlineEdited = true;
              newInlineVal = fv;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = (hasTrack ? "Keyframe " : "Edit ") + pPath;
            }
            break;
          }
        }
        if (hasTrack) {
          ImGui::PopStyleColor();
        }
        if (inlineEdited) {
          if (hasTrack) {
            iota::model::upsertKeyframePreservingEasing(
                project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath,
                valType, std::max(0.0, compLocalPosSec), newInlineVal, kfTol);
          } else {
            iota::model::applyKeyframeValueToPropertyBag(ownerBag, pPath, newInlineVal);
          }
        }

        // 4. [<] [◆] [>] navigation & playhead key toggle
        const auto prevT = hasTrack
                               ? iota::model::findPrevKeyframeTime(
                                     project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath, compLocalPosSec, kfTol * 0.5)
                               : std::nullopt;
        const auto nextT = hasTrack
                               ? iota::model::findNextKeyframeTime(
                                     project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath, compLocalPosSec, kfTol * 0.5)
                               : std::nullopt;
        const bool onKey = hasTrack && (iota::model::findKeyframeIndexAtTime(*trPtr, compLocalPosSec, kfTol) >= 0);

        ImGui::SetCursorScreenPos(ImVec2(navX, sy0 + 2.0f));
        ImGui::BeginDisabled(!prevT.has_value());
        if (ImGui::SmallButton("<##pk")) {
          actions.requestSeek = true;
          actions.seekTargetSec = std::max(0.0, *prevT + compStartSec);
          actions.seekCommitResetSim = true;
        }
        ImGui::EndDisabled();

        ImGui::SameLine(0.0f, 1.0f);
        const ImVec2 dPos = ImGui::GetCursorScreenPos();
        const bool dClk = ImGui::InvisibleButton("##tk", ImVec2(14.0f, kSubRowH - 4.0f));
        const bool dHov = ImGui::IsItemHovered();
        {
          const ImVec2 c(dPos.x + 7.0f, midY);
          const float r = 4.2f;
          if (onKey) {
            dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                              ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                              IM_COL32(75, 210, 255, 255));
          } else {
            dl->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                        ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                        dHov ? IM_COL32(250, 220, 120, 255) : IM_COL32(215, 180, 75, 220), 1.3f);
          }
        }
        if (dClk) {
          if (onKey) {
            if (iota::model::removeKeyframeAtTime(
                    project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath, compLocalPosSec, kfTol)) {
              pruneInvalidSelectedKeys(project, state);
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Remove Keyframe";
            }
          } else {
            iota::model::upsertKeyframePreservingEasing(
                project.desktopTracks, state.activeCompIdx, ownerElemIdx, pPath,
                valType, std::max(0.0, compLocalPosSec), curVal, kfTol);
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Add Keyframe";
          }
        }

        ImGui::SameLine(0.0f, 1.0f);
        ImGui::BeginDisabled(!nextT.has_value());
        if (ImGui::SmallButton(">##nk")) {
          actions.requestSeek = true;
          actions.seekTargetSec = std::max(0.0, *nextT + compStartSec);
          actions.seekCommitResetSim = true;
        }
        ImGui::EndDisabled();
        ImGui::PopStyleVar();

        // 5. Keyframe icons & interaction on the right lane
        if (!state.graphEditorActive) {
          if (ti >= 0) {
            trPtr = &project.desktopTracks[static_cast<size_t>(ti)];
            dl->PushClipRect(ImVec2(trackX0, sy0), ImVec2(trackX1, sy1), true);
            dl->AddLine(ImVec2(trackX0, midY), ImVec2(trackX1, midY), IM_COL32(42, 50, 62, 160));
            for (int ki = 0; ki < static_cast<int>(trPtr->keyframes.size()); ++ki) {
              const auto& kf = trPtr->keyframes[static_cast<size_t>(ki)];
              const float kx = secToX(kf.timeSec);
              marqueeHits.push_back({ti, ki, kx, midY});
              if (kx < trackX0 - 8.0f || kx > trackX1 + 8.0f) continue;

              const bool kSel = state.isKeySelected(ti, ki);
              const float r = kSel ? 5.6f : 4.6f;
              drawKeyframeIcon(dl, ImVec2(kx, midY), r, kf.easing, kSel);

              ImGui::PushID(ki);
              ImGui::SetCursorScreenPos(ImVec2(kx - 6.0f, sy0 + 2.0f));
              ImGui::InvisibleButton("##kf_hit", ImVec2(12.0f, kSubRowH - 4.0f));
              if (ImGui::IsItemHovered() && !ImGui::GetIO().MouseDown[0]) {
                ImGui::SetTooltip("%.3fs (f%d) [%s]", kf.timeSec,
                                  static_cast<int>(std::llround(kf.timeSec * static_cast<double>(safeFps))),
                                  std::string(iota::model::keyframeEasingToString(kf.easing)).c_str());
              }
              if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                state.selectSingleKey(ti, ki);
                state.openKeyEditPopup = true;
                state.editKeyTrackIdx = ti;
                state.editKeyIdx = ki;
                state.dragKind = TimelinePanelState::DragKind::None;
              } else if (ImGui::IsItemActivated()) {
                const ImGuiIO& io = ImGui::GetIO();
                if (io.KeyShift || io.KeyCtrl) {
                  auto itSel = std::find(state.selectedKeys.begin(), state.selectedKeys.end(),
                                         TimelinePanelState::SelectedKeyRef{ti, ki});
                  if (itSel != state.selectedKeys.end()) {
                    state.selectedKeys.erase(itSel);
                  } else {
                    state.selectedKeys.push_back({ti, ki});
                  }
                  state.syncPrimaryKeyFromSelection();
                } else if (!kSel) {
                  state.selectSingleKey(ti, ki);
                }
                if (state.isKeySelected(ti, ki)) {
                  startKeyDrag(ti, ki, kf.timeSec);
                }
              }
              if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                if (!kSel) {
                  state.selectSingleKey(ti, ki);
                }
                openKeyPopup = true;
              }
              ImGui::PopID();
            }
            dl->PopClipRect();
          } else {
            dl->PushClipRect(ImVec2(trackX0, sy0), ImVec2(trackX1, sy1), true);
            dl->AddLine(ImVec2(trackX0, midY), ImVec2(trackX1, midY), IM_COL32(34, 40, 50, 120));
            dl->PopClipRect();
          }
        }
        ImGui::PopID();
      }
    };

    // --- Comp Properties Expandable Row (when comp has keyframes) ---
    if (hasCompRow) {
      const float ry0 = cursorY;
      const float ry1 = ry0 + kRowH;
      cursorY = ry1;
      const uint64_t compOwnerKey = makeTimelineOwnerKey(state.activeCompIdx, -1);
      const bool cSel = (hierarchyState.primaryCompIdx == state.activeCompIdx && hierarchyState.primaryElemIdx == -1);
      dl->AddRectFilled(ImVec2(winPos.x, ry0), ImVec2(trackX0 - 1.0f, ry1),
                        cSel ? IM_COL32(42, 62, 90, 140) : IM_COL32(24, 29, 38, 255));
      dl->AddRectFilled(ImVec2(trackX0 + 1.0f, ry0), ImVec2(trackX1, ry1), IM_COL32(20, 25, 33, 255));
      dl->AddLine(ImVec2(winPos.x, ry1), ImVec2(trackX1, ry1), IM_COL32(38, 46, 58, 200));

      ImGui::PushID(-1);
      ImGui::SetCursorScreenPos(ImVec2(winPos.x + 6.0f, ry0 + 2.0f));
      if (ImGui::SmallButton(compRowExpanded ? "v##exp" : ">##exp")) {
        auto& rev = state.layerReveal[compOwnerKey];
        rev.expanded = !compRowExpanded;
        rev.onlyAnimated = true;
      }
      ImGui::SetCursorScreenPos(ImVec2(winPos.x + 30.0f, ry0 + 2.0f));
      char cLbl[64];
      std::snprintf(cLbl, sizeof(cLbl), "Comp %d Properties (%zu)", state.activeCompIdx, compPropTracks.size());
      if (ImGui::Selectable(cLbl, cSel, 0, ImVec2(headerW - 36.0f, kRowH - 4.0f))) {
        hierarchyState.selectComposition(state.activeCompIdx);
        actions.selectionChanged = true;
      }
      if (!state.graphEditorActive) {
        dl->PushClipRect(ImVec2(trackX0, ry0), ImVec2(trackX1, ry1), true);
        for (int ti : compPropTracks) {
          const auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
          for (int ki = 0; ki < static_cast<int>(tr.keyframes.size()); ++ki) {
            const auto& kf = tr.keyframes[static_cast<size_t>(ki)];
            const float kx = secToX(kf.timeSec);
            if (kx < trackX0 - 4.0f || kx > trackX1 + 4.0f) continue;
            const float ky = 0.5f * (ry0 + ry1);
            drawKeyframeIcon(dl, ImVec2(kx, ky), 4.0f, kf.easing, state.isKeySelected(ti, ki));
          }
        }
        dl->PopClipRect();
      }
      ImGui::PopID();

      if (compRowExpanded) {
        std::vector<SubRowSpec> compSpecs;
        for (int ti : compPropTracks) {
          compSpecs.push_back({project.desktopTracks[static_cast<size_t>(ti)].propertyPath, ti, false, false});
        }
        drawSubRows(-1, iota::model::ElementType::Composition, activeComp.props, compSpecs);
      }
    }

    // --- Layer Rows (AE stacking order: top = frontmost) ---
    int jumpToSubComp = -1;
    for (int visRow = 0; visRow < static_cast<int>(displayOrder.size()); ++visRow) {
      const int ei = displayOrder[static_cast<size_t>(visRow)];
      auto& el = activeComp.elements[static_cast<size_t>(ei)];
      const float rowY0 = cursorY;
      layerRowBoundariesY.push_back(rowY0);
      layerRowInsertIdx.push_back(ei + 1);
      const float rowY1 = rowY0 + kRowH;
      cursorY = rowY1;

      const bool selected = hierarchyState.isElementSelected(state.activeCompIdx, ei);
      const bool trimmable = iota::model::elementSupportsTimelineTrim(el.type);
      const bool isVisual = (el.type != iota::model::ElementType::AudioProvider &&
                             el.type != iota::model::ElementType::SoundKeys);
      bool vis = el.props.getBool("visible", true);
      const bool locked = el.props.getBool("locked", false);
      const bool shy = el.props.getBool("shy", false);
      const auto& trList = elemPropTracks[static_cast<size_t>(ei)];
      const uint64_t ownerKey = makeTimelineOwnerKey(state.activeCompIdx, ei);
      const auto revIt = state.layerReveal.find(ownerKey);
      const bool expanded = (revIt != state.layerReveal.end() && revIt->second.expanded);
      const bool canExpand = trimmable || !trList.empty();

      const ImU32 rowBg = selected
                              ? IM_COL32(42, 62, 90, 140)
                              : ((visRow % 2 == 0) ? IM_COL32(20, 24, 30, 255) : IM_COL32(23, 27, 34, 255));
      dl->AddRectFilled(ImVec2(winPos.x, rowY0), ImVec2(trackX0 - 1.0f, rowY1), rowBg);
      dl->AddRectFilled(ImVec2(trackX0 + 1.0f, rowY0), ImVec2(trackX1, rowY1),
                        selected ? IM_COL32(30, 44, 62, 160) : IM_COL32(18, 21, 27, 255));
      dl->AddLine(ImVec2(winPos.x, rowY1), ImVec2(trackX1, rowY1), IM_COL32(36, 42, 52, 200));

      ImGui::PushID(ei);
      if (canExpand) {
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + 4.0f, rowY0 + 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
        if (ImGui::SmallButton(expanded ? "v##exp" : ">##exp")) {
          auto& rev = state.layerReveal[ownerKey];
          rev.expanded = !expanded;
          if (rev.expanded) {
            if (!trList.empty()) {
              // If already has tracks but neither transform nor pins selected, reveal animated + transform
              if (!rev.showTransform && rev.pinnedProps.empty()) {
                rev.onlyAnimated = false;
                rev.showTransform = true;
              }
            } else {
              rev.onlyAnimated = false;
              rev.showTransform = true;
            }
          }
        }
        ImGui::PopStyleVar();
      }
      if (el.type != iota::model::ElementType::AudioProvider) {
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + 22.0f, rowY0 + 3.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 1.0f));
        if (ImGui::Checkbox("##vis", &vis)) {
          el.props.setBool("visible", vis, "0_general",
                           el.type == iota::model::ElementType::AppLogo ? "pb" : "b");
          actions.undoSnapshotNeeded = true;
          actions.editLabel = vis ? "Show Layer" : "Hide Layer";
        }
        ImGui::PopStyleVar();
      }
      if (isVisual) {
        const bool soloed = iota::model::isElementSoloedInComposition(project, state.activeCompIdx, ei);
        ImGui::SetCursorScreenPos(ImVec2(winPos.x + 42.0f, rowY0 + 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
        if (soloed) {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.62f, 0.14f, 1.0f));
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.08f, 0.08f, 1.0f));
        } else {
          ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.17f, 0.22f, 0.7f));
          ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.62f, 0.72f, 1.0f));
        }
        if (ImGui::SmallButton("S##solo")) {
          if (iota::model::soloElementsInComposition(project, state.activeCompIdx, {ei})) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = soloed ? "Unsolo Layer" : "Solo Layer";
          }
        }
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip("%s", soloed ? "Unsolo layer" : "Solo layer");
        }
      }
      dl->AddCircleFilled(ImVec2(winPos.x + 63.0f, rowY0 + kRowH * 0.5f), 3.8f, dotColorForElement(el.type));

      const float rightColW = totalRightColsW;
      const float nameX = winPos.x + 71.0f;

      if (state.renamingLayer && state.renameElemIdx == ei) {
        ImGui::SetCursorScreenPos(ImVec2(nameX, rowY0 + 1.0f));
        ImGui::SetNextItemWidth(std::max(60.0f, headerW - 76.0f - rightColW));
        if (state.renameFocusPending) {
          ImGui::SetKeyboardFocusHere();
          state.renameFocusPending = false;
        }
        const bool enter = ImGui::InputText("##tl_ren", state.renameBuf, sizeof(state.renameBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (enter || ImGui::IsItemDeactivatedAfterEdit()) {
          if (iota::model::renameElement(project, {state.activeCompIdx, ei}, state.renameBuf)) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Rename Layer";
          }
          state.renamingLayer = false;
          state.renameElemIdx = -1;
        } else if (ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
          state.renamingLayer = false;
          state.renameElemIdx = -1;
        }
      } else {
        ImGui::SetCursorScreenPos(ImVec2(nameX, rowY0 + 2.0f));
        const float lblSelW = std::max(40.0f, headerW - (trList.empty() ? 78.0f : 94.0f) - rightColW);
        const int aeLayerNum = nElems - ei;  // 1-based top-down AE layer number
        char rowLbl[320];
        std::snprintf(rowLbl, sizeof(rowLbl), "%d  %s%s%s", aeLayerNum, el.displayName.c_str(),
                      el.effects.empty() ? "" : " [fx]",
                      locked ? " [L]" : "");
        ImGui::Selectable(rowLbl, selected, ImGuiSelectableFlags_AllowOverlap, ImVec2(lblSelW, kRowH - 4.0f));
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          state.renamingLayer = true;
          state.renameElemIdx = ei;
          state.renameFocusPending = true;
          std::snprintf(state.renameBuf, sizeof(state.renameBuf), "%s", el.displayName.c_str());
          state.layerClickPendingSelect = false;
        } else if (ImGui::IsItemActivated()) {
          state.layerClickPendingSelect = true;
          state.layerClickElemIdx = ei;
          state.dragStartMouseY = mousePos.y;
        }
        if (ImGui::IsItemActive() &&
            state.dragKind == TimelinePanelState::DragKind::None &&
            ImGui::IsMouseDragging(ImGuiMouseButton_Left, 5.0f)) {
          if (!selected) {
            hierarchyState.selectSingleElement(state.activeCompIdx, ei);
            actions.selectionChanged = true;
          }
          state.dragKind = TimelinePanelState::DragKind::LayerReorder;
          state.dragReorderElemIdx = ei;
          state.dragReorderDropIdx = visRow;
          state.dragReorderInsertIdx = ei + 1;
          state.layerClickPendingSelect = false;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
          if (!selected) {
            hierarchyState.selectSingleElement(state.activeCompIdx, ei);
            actions.selectionChanged = true;
          }
          ctxLayerElem = ei;
        }
        if (!trList.empty()) {
          const float kfDotX = trackX0 - rightColW - 10.0f;
          dl->AddQuadFilled(ImVec2(kfDotX, rowY0 + kRowH * 0.5f - 3.5f),
                            ImVec2(kfDotX + 3.5f, rowY0 + kRowH * 0.5f),
                            ImVec2(kfDotX, rowY0 + kRowH * 0.5f + 3.5f),
                            ImVec2(kfDotX - 3.5f, rowY0 + kRowH * 0.5f),
                            IM_COL32(250, 208, 68, 220));
        }
      }

      // --- Right-aligned AE Columns: Mode/Switches, Track Matte, Parent ---
      if (totalRightColsW > 0.0f && (isVisual || el.type == iota::model::ElementType::Null)) {
        float colX = trackX0 - totalRightColsW + 3.0f;
        const int myRid = el.runtimeId();

        // 1. Mode / Switches
        if (showModeSwCol) {
          if (state.showModesColumn && isVisual && el.type != iota::model::ElementType::Null) {
            if (const auto* bmEntry = el.props.find("blendMode")) {
              static constexpr const char* kBlendModes[] = {
                  "Alpha", "Screen", "Add", "Opaque", "PreMulAlpha", "AddAlpha", "Inverse",
                  "Multiply", "Overlay", "SoftLight", "HardLight", "ColorDodge",
                  "Difference", "Exclusion", "Subtract", "Lighten", "Darken"};
              const std::string curBm = el.props.getString("blendMode", "Alpha");
              const std::string bmTypeTag = bmEntry->typeTag;
              const std::string bmGroupTag = bmEntry->groupTag;
              ImGui::SetCursorScreenPos(ImVec2(colX, rowY0 + 2.0f));
              ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
              ImGui::SetNextItemWidth(modeSwColW - 6.0f);
              if (ImGui::BeginCombo("##bm_col", curBm.c_str(), ImGuiComboFlags_NoArrowButton)) {
                for (const char* bmName : kBlendModes) {
                  const bool isCur = eqCI(curBm, bmName);
                  if (ImGui::Selectable(bmName, isCur)) {
                    el.props.setString("blendMode", bmName, bmTypeTag, bmGroupTag);
                    actions.undoSnapshotNeeded = true;
                    actions.editLabel = "Change Blend Mode";
                  }
                }
                ImGui::EndCombo();
              }
              ImGui::PopStyleVar();
            }
          } else if (!state.showModesColumn) {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 1.0f));
            ImGui::SetCursorScreenPos(ImVec2(colX + 4.0f, rowY0 + 2.0f));
            if (locked) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.30f, 0.30f, 1.0f));
            if (ImGui::SmallButton("L##lock")) {
              el.props.setBool("locked", !locked, "9_timeline");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = locked ? "Unlock Layer" : "Lock Layer";
            }
            if (locked) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
              ImGui::SetTooltip("%s", locked ? "Unlock layer" : "Lock layer (prevents accidental drags/trims)");
            }

            ImGui::SetCursorScreenPos(ImVec2(colX + 34.0f, rowY0 + 2.0f));
            if (shy) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.52f, 0.76f, 1.0f));
            if (ImGui::SmallButton("H##shy")) {
              el.props.setBool("shy", !shy, "9_timeline");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = shy ? "Unmark Shy Layer" : "Mark Shy Layer";
            }
            if (shy) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
              ImGui::SetTooltip("%s", shy ? "Unmark Shy" : "Mark as Shy (hidden when master Shy toggle is active)");
            }
            ImGui::PopStyleVar();
          }
          colX += modeSwColW;
        }

        // 2. Track Matte (TrkMat)
        if (showMatteCol && isVisual && el.type != iota::model::ElementType::Null) {
          const int curTmId = el.props.getInt("trackMatteLayerId", -1);
          const std::string curTmMode = el.props.getString("trackMatteMode", "None");
          std::string tmPreview = "None";
          if (curTmId >= 0 && !eqCI(curTmMode, "None")) {
            std::string mName = "#" + std::to_string(curTmId);
            for (int mi = 0; mi < nElems; ++mi) {
              if (activeComp.elements[static_cast<size_t>(mi)].runtimeId() == curTmId) {
                mName = std::to_string(nElems - mi) + "." + activeComp.elements[static_cast<size_t>(mi)].displayName;
                break;
              }
            }
            tmPreview = (eqCI(curTmMode, "Alpha") ? "A:" :
                         eqCI(curTmMode, "AlphaInverted") ? "!A:" :
                         eqCI(curTmMode, "Luma") ? "L:" : "!L:") + mName;
          }
          ImGui::SetCursorScreenPos(ImVec2(colX, rowY0 + 2.0f));
          ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
          ImGui::SetNextItemWidth(matteColW - 6.0f);
          if (ImGui::BeginCombo("##tm_col", tmPreview.c_str(), ImGuiComboFlags_NoArrowButton)) {
            if (ImGui::Selectable("None", curTmId < 0 || eqCI(curTmMode, "None"))) {
              el.props.setInt("trackMatteLayerId", -1, -1, 1000000, "0_general", "ih");
              el.props.setString("trackMatteMode", "None", "sel None Alpha AlphaInverted Luma LumaInverted", "0_general");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Clear Track Matte";
            }
            ImGui::Separator();
            static constexpr const char* kTmModes[] = {"Alpha", "AlphaInverted", "Luma", "LumaInverted"};
            for (int mi = nElems - 1; mi >= 0; --mi) {
              if (mi == ei) continue;
              const auto& cand = activeComp.elements[static_cast<size_t>(mi)];
              if (cand.type == iota::model::ElementType::AudioProvider ||
                  cand.type == iota::model::ElementType::SoundKeys ||
                  cand.type == iota::model::ElementType::Null) {
                continue;
              }
              const int candRid = cand.runtimeId();
              if (candRid < 0) continue;
              const std::string candLbl = std::to_string(nElems - mi) + ". " + cand.displayName;
              if (ImGui::BeginMenu(candLbl.c_str())) {
                for (const char* mMode : kTmModes) {
                  const bool isCur = (curTmId == candRid && eqCI(curTmMode, mMode));
                  if (ImGui::MenuItem(mMode, nullptr, isCur)) {
                    el.props.setInt("trackMatteLayerId", candRid, -1, 1000000, "0_general", "ih");
                    el.props.setString("trackMatteMode", mMode, "sel None Alpha AlphaInverted Luma LumaInverted", "0_general");
                    actions.undoSnapshotNeeded = true;
                    actions.editLabel = "Set Track Matte";
                  }
                }
                ImGui::EndMenu();
              }
            }
            ImGui::EndCombo();
          }
          ImGui::PopStyleVar();
          colX += matteColW;
        } else if (showMatteCol) {
          colX += matteColW;
        }

        // 3. Parent & Link
        if (showParentCol) {
          const int curPid = el.props.getInt("parentId", -1);
          std::string pPreview = "None";
          if (curPid >= 0) {
            for (int pi = 0; pi < nElems; ++pi) {
              if (activeComp.elements[static_cast<size_t>(pi)].runtimeId() == curPid) {
                pPreview = std::to_string(nElems - pi) + ". " + activeComp.elements[static_cast<size_t>(pi)].displayName;
                break;
              }
            }
          }
          ImGui::SetCursorScreenPos(ImVec2(colX, rowY0 + 2.0f));
          ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 1.0f));
          ImGui::SetNextItemWidth(parentColW - 6.0f);
          if (ImGui::BeginCombo("##par_col", pPreview.c_str(), ImGuiComboFlags_NoArrowButton)) {
            if (ImGui::Selectable("None", curPid < 0)) {
              el.props.setInt("parentId", -1, -1, 1000000, "0_general", "ih");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Unparent Layer";
            }
            ImGui::Separator();
            for (int pi = nElems - 1; pi >= 0; --pi) {
              if (pi == ei) continue;
              const auto& cand = activeComp.elements[static_cast<size_t>(pi)];
              if (cand.type == iota::model::ElementType::AudioProvider ||
                  cand.type == iota::model::ElementType::SoundKeys) {
                continue;
              }
              const int candRid = cand.runtimeId();
              if (candRid < 0 || candRid == myRid) continue;
              const std::string candLbl = std::to_string(nElems - pi) + ". " + cand.displayName;
              if (ImGui::Selectable(candLbl.c_str(), curPid == candRid)) {
                el.props.setInt("parentId", candRid, -1, 1000000, "0_general", "ih");
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Set Parent Layer";
              }
            }
            ImGui::EndCombo();
          }
          ImGui::PopStyleVar();
        }
      }

      if (!state.graphEditorActive) {
        dl->PushClipRect(ImVec2(trackX0, rowY0), ImVec2(trackX1, rowY1), true);
        if (!trimmable) {
          const float bx0 = std::max(trackX0, secToX(0.0));
          const float bx1 = std::min(trackX1, secToX(compDurSec));
          if (bx1 > bx0 + 2.0f) {
            dl->AddRectFilled(ImVec2(bx0, rowY0 + 4.0f), ImVec2(bx1, rowY1 - 4.0f), IM_COL32(65, 68, 76, 120), 3.0f);
            dl->AddText(ImVec2(bx0 + 6.0f, rowY0 + 5.0f), IM_COL32(180, 185, 195, 190), "Global Audio Analysis");
            ImGui::SetCursorScreenPos(ImVec2(bx0, rowY0 + 4.0f));
            ImGui::InvisibleButton("##nontrim_bar", ImVec2(std::max(4.0f, bx1 - bx0), kRowH - 8.0f));
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
              if (!selected) {
                hierarchyState.selectSingleElement(state.activeCompIdx, ei);
                actions.selectionChanged = true;
              }
              ctxLayerElem = ei;
            }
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

            if (visX1 - visX0 > 38.0f) {
              dl->AddText(ImVec2(visX0 + 8.0f, barY0 + 2.0f), IM_COL32(242, 247, 255, vis ? 235 : 140),
                          el.displayName.c_str());
            }
          }

          // Interactive Collapsed Summary Diamonds BEFORE clip body so clicks/drags on summary diamonds win
          if (!expanded && !trList.empty()) {
            struct SummaryCluster {
              double timeSec = 0.0;
              std::vector<TimelinePanelState::SelectedKeyRef> refs;
            };
            std::vector<TimelinePanelState::SelectedKeyRef> allRefs;
            for (int ti : trList) {
              const int kc = static_cast<int>(project.desktopTracks[static_cast<size_t>(ti)].keyframes.size());
              for (int ki = 0; ki < kc; ++ki) {
                allRefs.push_back({ti, ki});
              }
            }
            std::sort(allRefs.begin(), allRefs.end(), [&](const auto& a, const auto& b) {
              return project.desktopTracks[static_cast<size_t>(a.trackIdx)].keyframes[static_cast<size_t>(a.keyIdx)].timeSec <
                     project.desktopTracks[static_cast<size_t>(b.trackIdx)].keyframes[static_cast<size_t>(b.keyIdx)].timeSec;
            });
            std::vector<SummaryCluster> clusters;
            for (const auto& r : allRefs) {
              const double t = project.desktopTracks[static_cast<size_t>(r.trackIdx)].keyframes[static_cast<size_t>(r.keyIdx)].timeSec;
              if (clusters.empty() || std::abs(t - clusters.back().timeSec) > 0.005) {
                clusters.push_back({t, {r}});
              } else {
                clusters.back().refs.push_back(r);
              }
            }
            const float ky = 0.5f * (barY0 + barY1);
            for (int ci2 = 0; ci2 < static_cast<int>(clusters.size()); ++ci2) {
              const auto& cl = clusters[static_cast<size_t>(ci2)];
              const float kx = secToX(cl.timeSec);
              if (kx < trackX0 - 6.0f || kx > trackX1 + 6.0f) continue;
              bool allSel = true;
              for (const auto& r : cl.refs) {
                if (!state.isKeySelected(r.trackIdx, r.keyIdx)) {
                  allSel = false;
                  break;
                }
              }
              const float dr = allSel ? 5.0f : 4.2f;
              dl->AddQuadFilled(ImVec2(kx, ky - dr), ImVec2(kx + dr, ky),
                                ImVec2(kx, ky + dr), ImVec2(kx - dr, ky),
                                allSel ? IM_COL32(95, 220, 255, 255) : IM_COL32(250, 208, 68, 245));
              dl->AddQuad(ImVec2(kx, ky - dr), ImVec2(kx + dr, ky),
                          ImVec2(kx, ky + dr), ImVec2(kx - dr, ky),
                          allSel ? IM_COL32(255, 255, 255, 255) : IM_COL32(25, 20, 10, 220));

              ImGui::PushID(30000 + ci2);
              ImGui::SetCursorScreenPos(ImVec2(kx - 5.0f, barY0));
              ImGui::InvisibleButton("##sum_kf", ImVec2(10.0f, barY1 - barY0));
              if (ImGui::IsItemHovered() && !ImGui::GetIO().MouseDown[0]) {
                ImGui::SetTooltip("%zu keyframe(s) @ %.3fs (drag to move)", cl.refs.size(), cl.timeSec);
              }
              if (ImGui::IsItemActivated()) {
                const ImGuiIO& io = ImGui::GetIO();
                if (io.KeyShift || io.KeyCtrl) {
                  if (allSel) {
                    for (const auto& r : cl.refs) {
                      state.selectedKeys.erase(std::remove(state.selectedKeys.begin(), state.selectedKeys.end(), r),
                                               state.selectedKeys.end());
                    }
                  } else {
                    for (const auto& r : cl.refs) {
                      if (!state.isKeySelected(r.trackIdx, r.keyIdx)) state.selectedKeys.push_back(r);
                    }
                  }
                  state.syncPrimaryKeyFromSelection();
                } else if (!allSel) {
                  state.selectedKeys = cl.refs;
                  state.syncPrimaryKeyFromSelection();
                }
                if (!cl.refs.empty() && state.isKeySelected(cl.refs.front().trackIdx, cl.refs.front().keyIdx)) {
                  startKeyDrag(cl.refs.front().trackIdx, cl.refs.front().keyIdx, cl.timeSec);
                }
              }
              if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                if (!allSel) {
                  state.selectedKeys = cl.refs;
                  state.syncPrimaryKeyFromSelection();
                }
                openKeyPopup = true;
              }
              ImGui::PopID();
            }
          }

          constexpr float kHandleW = 7.0f;
          if (visX1 > visX0 + 2.0f) {
            const float ix0 = std::max(trackX0, rawX0 - 2.0f);
            const float ix1 = std::min(trackX1, rawX1 + 2.0f);
            const float iw = std::max(4.0f, ix1 - ix0);

            if (rawX0 >= trackX0 - 4.0f && rawX0 <= trackX1 + 4.0f) {
              ImGui::SetCursorScreenPos(ImVec2(ix0, barY0));
              ImGui::SetNextItemAllowOverlap();
              ImGui::InvisibleButton("##trim_l", ImVec2(std::min(kHandleW, iw), barY1 - barY0));
              if (ImGui::IsItemHovered() ||
                  (state.dragKind == TimelinePanelState::DragKind::TrimLeft && state.dragElemIdx == ei)) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
              }
              if (!locked && ImGui::IsItemActivated()) {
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
              ImGui::SetNextItemAllowOverlap();
              ImGui::InvisibleButton("##trim_r", ImVec2(std::max(4.0f, ix1 - rx0), barY1 - barY0));
              if (ImGui::IsItemHovered() ||
                  (state.dragKind == TimelinePanelState::DragKind::TrimRight && state.dragElemIdx == ei)) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
              }
              if (!locked && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                el.props.setFloat("outPointSec", -1.0f, -1.0f, 3600.0f, "9_timeline");
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Reset Out-Point (Full Track)";
                state.dragKind = TimelinePanelState::DragKind::None;
              } else if (!locked && ImGui::IsItemActivated()) {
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
              ImGui::SetNextItemAllowOverlap();
              ImGui::InvisibleButton("##clip_body", ImVec2(bxEnd - bxStart, barY1 - barY0));
              if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (auto refC = findReferencedSubComp(project, el)) {
                  jumpToSubComp = *refC;
                  state.dragKind = TimelinePanelState::DragKind::None;
                }
              } else if (!locked && ImGui::IsItemActivated()) {
                state.dragKind = TimelinePanelState::DragKind::ClipBody;
                state.dragCompIdx = state.activeCompIdx;
                state.dragElemIdx = ei;
                state.dragStartMouseX = mousePos.x;
                state.dragInitInSec = static_cast<double>(inPt);
                state.dragInitOutSec = static_cast<double>(outPtRaw);
                state.dragAltSlip = ImGui::GetIO().KeyAlt;
                state.dragMutated = false;
                state.dragKeySnapshots.clear();
                for (int ti : trList) {
                  const int kc = static_cast<int>(project.desktopTracks[static_cast<size_t>(ti)].keyframes.size());
                  for (int ki = 0; ki < kc; ++ki) {
                    state.dragKeySnapshots.push_back(
                        {ti, ki, project.desktopTracks[static_cast<size_t>(ti)].keyframes[static_cast<size_t>(ki)].timeSec});
                  }
                }
                if (!selected) {
                  hierarchyState.selectSingleElement(state.activeCompIdx, ei);
                  actions.selectionChanged = true;
                }
              }
              if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                if (!selected) {
                  hierarchyState.selectSingleElement(state.activeCompIdx, ei);
                  actions.selectionChanged = true;
                }
                ctxLayerElem = ei;
              }
            }
          }
        }

        if (!expanded && !trimmable && !trList.empty()) {
          dl->PushClipRect(ImVec2(trackX0, rowY0), ImVec2(trackX1, rowY1), true);
          for (int ti : trList) {
            const auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
            for (int ki = 0; ki < static_cast<int>(tr.keyframes.size()); ++ki) {
              const float kx = secToX(tr.keyframes[static_cast<size_t>(ki)].timeSec);
              if (kx < trackX0 - 4.0f || kx > trackX1 + 4.0f) continue;
              drawKeyframeIcon(dl, ImVec2(kx, 0.5f * (rowY0 + rowY1)), 4.0f,
                               tr.keyframes[static_cast<size_t>(ki)].easing, state.isKeySelected(ti, ki));
            }
          }
          dl->PopClipRect();
        }
        dl->PopClipRect();
      }
      ImGui::PopID();

      if (expanded) {
        drawSubRows(ei, el.type, el.props, elemSubRows[static_cast<size_t>(ei)]);
        const bool showAddRow =
            (revIt != state.layerReveal.end() && !revIt->second.onlyAnimated &&
             el.type != iota::model::ElementType::AudioProvider);
        if (showAddRow) {
          const float ay0 = cursorY;
          const float ay1 = ay0 + kSubRowH;
          cursorY = ay1;
          dl->AddRectFilled(ImVec2(winPos.x, ay0), ImVec2(trackX0 - 1.0f, ay1), IM_COL32(18, 21, 26, 255));
          dl->AddRectFilled(ImVec2(trackX0 + 1.0f, ay0), ImVec2(trackX1, ay1), IM_COL32(14, 17, 22, 255));
          dl->AddLine(ImVec2(winPos.x, ay1), ImVec2(trackX1, ay1), IM_COL32(30, 35, 44, 200));

          ImGui::PushID(20000 + ei);
          ImGui::SetCursorScreenPos(ImVec2(winPos.x + 34.0f, ay0 + 2.0f));
          ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f, 1.0f));
          if (ImGui::SmallButton("+ Property...")) {
            state.openAddPropPopup = true;
            state.addPropElemIdx = ei;
            state.addPropFilter[0] = '\0';
          }
          ImGui::PopStyleVar();
          ImGui::PopID();
        }
      }
    }
    layerRowBoundariesY.push_back(cursorY);
    layerRowInsertIdx.push_back(displayOrder.empty() ? 0 : displayOrder.back());

    if (jumpToSubComp >= 0 && jumpToSubComp < curNumComps && jumpToSubComp != state.activeCompIdx) {
      if (state.activeCompIdx >= 0 && state.activeCompIdx < curNumComps) {
        state.compNavHistory.push_back(project.compositions[static_cast<size_t>(state.activeCompIdx)].id);
      }
      state.activeCompIdx = jumpToSubComp;
      hierarchyState.selectComposition(jumpToSubComp);
      state.lastSyncedSelectedCompIdx = jumpToSubComp;
      actions.selectionChanged = true;
    }

    // Finalize deferred layer click selection (only if didn't transition into LayerReorder)
    if (state.layerClickPendingSelect && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
        state.dragKind != TimelinePanelState::DragKind::LayerReorder) {
      const int cei = state.layerClickElemIdx;
      state.layerClickPendingSelect = false;
      if (cei >= 0 && cei < nElems) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl) {
          auto refs = hierarchyState.selectedElements;
          const iota::model::ElementRef target{state.activeCompIdx, cei};
          auto it = std::find(refs.begin(), refs.end(), target);
          if (it != refs.end()) refs.erase(it);
          else refs.push_back(target);
          hierarchyState.setSelection(refs, state.activeCompIdx);
        } else if (io.KeyShift && hierarchyState.selectionAnchor.compIdx == state.activeCompIdx &&
                   hierarchyState.selectionAnchor.elemIdx >= 0) {
          const int a = std::clamp(hierarchyState.selectionAnchor.elemIdx, 0, nElems - 1);
          const int b = cei;
          const int lo = std::min(a, b);
          const int hi = std::max(a, b);
          std::vector<iota::model::ElementRef> refs;
          for (int idx = lo; idx <= hi; ++idx) refs.push_back({state.activeCompIdx, idx});
          hierarchyState.setSelection(refs, state.activeCompIdx);
        } else {
          hierarchyState.selectSingleElement(state.activeCompIdx, cei);
        }
        state.lastSyncedSelectedCompIdx = state.activeCompIdx;
        actions.selectionChanged = true;
      }
    }

    // --- Open Outer-Scope Popups ---
    if (ctxLayerElem >= 0) {
      ImGui::OpenPopup("##tl_layer_ctx");
    }
    if (ImGui::BeginPopup("##tl_layer_ctx")) {
      const int ce = hierarchyState.primaryElemIdx;
      if (hierarchyState.primaryCompIdx == state.activeCompIdx && ce >= 0 && ce < nElems) {
        auto& cel = activeComp.elements[static_cast<size_t>(ce)];
        const bool isTrimmable = iota::model::elementSupportsTimelineTrim(cel.type);
        const bool isVisual = (cel.type != iota::model::ElementType::AudioProvider &&
                               cel.type != iota::model::ElementType::SoundKeys);
        const float playLocalF = static_cast<float>(std::max(0.0, compLocalPosSec));
        const float curIn = std::max(0.0f, cel.props.getFloat("inPointSec", 0.0f));
        const float curOut = cel.props.getFloat("outPointSec", -1.0f);

        if (ImGui::MenuItem("Cut\tCtrl+X")) actions.requestCut = true;
        if (ImGui::MenuItem("Copy\tCtrl+C")) actions.requestCopy = true;
        if (ImGui::MenuItem("Paste\tCtrl+V", nullptr, false, hasLayerClipboard)) actions.requestPaste = true;
        if (ImGui::MenuItem("Duplicate\tCtrl+D")) actions.requestDuplicate = true;
        if (ImGui::MenuItem("Rename\tF2")) {
          state.renamingLayer = true;
          state.renameElemIdx = ce;
          state.renameFocusPending = true;
          std::snprintf(state.renameBuf, sizeof(state.renameBuf), "%s", cel.displayName.c_str());
        }
        if (ImGui::MenuItem("Delete\tDel")) actions.requestDelete = true;

        if (isVisual && cel.type != iota::model::ElementType::Null) {
          ImGui::Separator();
          if (ImGui::BeginMenu("Add Effect")) {
            for (iota::model::ElementType fxType : iota::model::addableEffectTypes()) {
              const std::string fxName(iota::model::elementTypeToString(fxType));
              if (ImGui::MenuItem(fxName.c_str())) {
                cel.effects.push_back(makeInlineEffect(fxType));
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Add Layer Effect: " + fxName;
                actions.statusMessage = "Added " + fxName + " to " + cel.displayName;
              }
            }
            ImGui::EndMenu();
          }
        }

        ImGui::Separator();
        if (isTrimmable) {
          const bool canSplit = (playLocalF > curIn + 0.02f) && (curOut < 0.0f || playLocalF < curOut - 0.02f);
          if (ImGui::MenuItem("Split Layer at Playhead\tCtrl+Shift+D", nullptr, false, canSplit)) {
            actions.requestSplitLayer = true;
          }
          if (ImGui::BeginMenu("Trim & Fade")) {
            if (ImGui::MenuItem("Trim In-Point to Playhead\tAlt+[")) {
              const float newIn = (curOut >= 0.0f) ? std::min(playLocalF, std::max(0.0f, curOut - 0.05f)) : playLocalF;
              cel.props.setFloat("inPointSec", newIn, 0.0f, 3600.0f, "9_timeline");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Trim Layer In-Point";
            }
            if (ImGui::MenuItem("Trim Out-Point to Playhead\tAlt+]")) {
              const float newOut = std::max(curIn + 0.05f, playLocalF);
              cel.props.setFloat("outPointSec", newOut, -1.0f, 3600.0f, "9_timeline");
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Trim Layer Out-Point";
            }
            if (ImGui::MenuItem("Align In-Point to Playhead\t[")) {
              const double shift = static_cast<double>(playLocalF) - static_cast<double>(curIn);
              cel.props.setFloat("inPointSec", playLocalF, 0.0f, 3600.0f, "9_timeline");
              if (curOut >= 0.0f) {
                cel.props.setFloat("outPointSec", std::max(playLocalF + 0.05f, curOut + static_cast<float>(shift)),
                                   -1.0f, 3600.0f, "9_timeline");
              }
              iota::model::shiftLayerKeyframes(project.desktopTracks, state.activeCompIdx, ce, shift);
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Align Layer In-Point";
            }
            if (ImGui::MenuItem("Align Out-Point to Playhead\t]") && curOut >= 0.0f) {
              const double shift = static_cast<double>(playLocalF) - static_cast<double>(curOut);
              const float nextIn = std::max(0.0f, curIn + static_cast<float>(shift));
              cel.props.setFloat("inPointSec", nextIn, 0.0f, 3600.0f, "9_timeline");
              cel.props.setFloat("outPointSec", std::max(nextIn + 0.05f, playLocalF), -1.0f, 3600.0f, "9_timeline");
              iota::model::shiftLayerKeyframes(project.desktopTracks, state.activeCompIdx, ce, shift);
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Align Layer Out-Point";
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
            ImGui::EndMenu();
          }
        }

        if (ImGui::BeginMenu("Keyframes")) {
          const uint64_t oKey = makeTimelineOwnerKey(state.activeCompIdx, ce);
          const bool hasAnyKfs = !elemPropTracks[static_cast<size_t>(ce)].empty();
          if (ImGui::MenuItem("Reveal Animated Properties\tU", nullptr, false, hasAnyKfs)) {
            auto& rev = state.layerReveal[oKey];
            rev.expanded = true;
            rev.onlyAnimated = true;
          }
          if (ImGui::MenuItem("Reveal Transform")) {
            auto& rev = state.layerReveal[oKey];
            rev.expanded = true;
            rev.onlyAnimated = false;
            rev.showTransform = true;
          }
          if (ImGui::MenuItem("Time-Reverse Layer Keyframes", nullptr, false, hasAnyKfs)) {
            bool anyRev = false;
            for (int ti : elemPropTracks[static_cast<size_t>(ce)]) {
              auto& tr = project.desktopTracks[static_cast<size_t>(ti)];
              std::vector<int> allIdx(tr.keyframes.size());
              for (size_t k = 0; k < tr.keyframes.size(); ++k) allIdx[k] = static_cast<int>(k);
              if (iota::model::reverseKeyframesInPlace(tr, allIdx)) anyRev = true;
            }
            if (anyRev) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Time-Reverse Layer Keyframes";
            }
          }
          if (ImGui::MenuItem("Clear All Layer Keyframes", nullptr, false, hasAnyKfs)) {
            const size_t before = project.desktopTracks.size();
            project.desktopTracks.erase(
                std::remove_if(project.desktopTracks.begin(), project.desktopTracks.end(),
                               [&](const iota::model::KeyframeTrack& tr) {
                                 return tr.compositionIndex == state.activeCompIdx && tr.elementIndex == ce;
                               }),
                project.desktopTracks.end());
            if (project.desktopTracks.size() != before) {
              pruneInvalidSelectedKeys(project, state);
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Clear Layer Keyframes";
            }
          }
          ImGui::EndMenu();
        }

        ImGui::Separator();
        if (ImGui::BeginMenu("Order")) {
          if (ImGui::MenuItem("Move Up (Bring Forward)\tCtrl+Up", nullptr, false, ce + 1 < nElems || hierarchyState.selectedElements.size() > 1)) {
            auto moved = iota::model::nudgeElements(project, hierarchyState.selectedElements, +1);
            if (!moved.empty()) {
              hierarchyState.setSelection(moved, state.activeCompIdx);
              actions.selectionChanged = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Move Layer Up";
            }
          }
          if (ImGui::MenuItem("Move Down (Send Backward)\tCtrl+Down", nullptr, false, ce > 0 || hierarchyState.selectedElements.size() > 1)) {
            auto moved = iota::model::nudgeElements(project, hierarchyState.selectedElements, -1);
            if (!moved.empty()) {
              hierarchyState.setSelection(moved, state.activeCompIdx);
              actions.selectionChanged = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Move Layer Down";
            }
          }
          if (ImGui::MenuItem("Move to Top (Bring to Front)\tCtrl+Shift+Up")) {
            auto moved = iota::model::moveElementsToBoundary(project, hierarchyState.selectedElements, false);
            if (!moved.empty()) {
              hierarchyState.setSelection(moved, state.activeCompIdx);
              actions.selectionChanged = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Move Layer to Top";
            }
          }
          if (ImGui::MenuItem("Move to Bottom (Send to Back)\tCtrl+Shift+Down")) {
            auto moved = iota::model::moveElementsToBoundary(project, hierarchyState.selectedElements, true);
            if (!moved.empty()) {
              hierarchyState.setSelection(moved, state.activeCompIdx);
              actions.selectionChanged = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Move Layer to Bottom";
            }
          }
          ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Move to Composition")) {
          int sameSelComp = -1;
          const bool oneCompSelected = hierarchyState.allSelectedInSameComp(&sameSelComp);
          for (int dstCi = 0; dstCi < numComps; ++dstCi) {
            const auto& dstComp = project.compositions[static_cast<size_t>(dstCi)];
            const std::string itemLabel = "[" + std::to_string(dstCi) + "] " + dstComp.displayName;
            const bool sameTarget = (oneCompSelected && sameSelComp == dstCi);
            if (ImGui::MenuItem(itemLabel.c_str(), nullptr, false, !sameTarget)) {
              auto moved = iota::model::moveElements(project, hierarchyState.selectedElements, dstCi, -1);
              if (!moved.empty()) {
                hierarchyState.setSelection(moved, dstCi);
                state.activeCompIdx = dstCi;
                state.lastSyncedSelectedCompIdx = dstCi;
                actions.selectionChanged = true;
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Move Layer to Composition";
              }
            }
          }
          ImGui::Separator();
          if (ImGui::MenuItem("New Composition...")) {
            const int newCompIdx = iota::model::addComposition(project);
            auto moved = iota::model::moveElements(project, hierarchyState.selectedElements, newCompIdx, 0);
            hierarchyState.setSelection(moved, newCompIdx);
            state.activeCompIdx = newCompIdx;
            state.lastSyncedSelectedCompIdx = newCompIdx;
            actions.selectionChanged = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Move Layer to New Composition";
          }
          ImGui::EndMenu();
        }

        int selComp = -1;
        const bool canPrecomp = hierarchyState.allSelectedInSameComp(&selComp) && !hierarchyState.selectedElements.empty();
        if (ImGui::MenuItem("Pre-Compose Selected...", nullptr, false, canPrecomp)) {
          actions.requestPrecompose = true;
        }
        if (isVisual) {
          const bool soloed = iota::model::isElementSoloedInComposition(project, state.activeCompIdx, ce);
          if (ImGui::MenuItem(soloed ? "Unsolo Visual Layer" : "Solo Visual Layer")) {
            std::vector<int> soloList;
            if (canPrecomp && selComp == state.activeCompIdx) {
              for (const auto& r : hierarchyState.selectedElements) soloList.push_back(r.elemIdx);
            } else {
              soloList = {ce};
            }
            if (iota::model::soloElementsInComposition(project, state.activeCompIdx, soloList)) {
              actions.undoSnapshotNeeded = true;
              actions.editLabel = soloed ? "Unsolo Layer" : "Solo Layer";
            }
          }
        }

        if (auto refComp = findReferencedSubComp(project, cel)) {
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

    if (openPropCtxPopup) {
      ImGui::OpenPopup("##tl_prop_ctx");
    }
    if (ImGui::BeginPopup("##tl_prop_ctx")) {
      if (propCtxCanSeparate) {
        if (ImGui::MenuItem(propCtxIsSeparated ? "Combine Dimensions" : "Separate Dimensions")) {
          const std::string sepKey = makeSepDimKey(state.activeCompIdx, propCtxElemIdx, propCtxPath);
          auto& bag = (propCtxElemIdx >= 0 && propCtxElemIdx < nElems)
                          ? activeComp.elements[static_cast<size_t>(propCtxElemIdx)].props
                          : activeComp.props;
          if (!propCtxIsSeparated) {
            separatedVec2Props.insert(sepKey);
            (void)iota::model::separateVec2TrackDimensions(
                project.desktopTracks, bag, state.activeCompIdx, propCtxElemIdx, propCtxPath);
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Separate Dimensions";
          } else {
            separatedVec2Props.erase(sepKey);
            (void)iota::model::combineVec2TrackDimensions(
                project.desktopTracks, bag, state.activeCompIdx, propCtxElemIdx, propCtxPath);
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Combine Dimensions";
          }
          pruneInvalidSelectedKeys(project, state);
        }
        ImGui::Separator();
      }
      if (const auto* tr = iota::model::findKeyframeTrack(
              project.desktopTracks, state.activeCompIdx, propCtxElemIdx, propCtxPath);
          tr != nullptr && !tr->keyframes.empty()) {
        const int ti = static_cast<int>(tr - project.desktopTracks.data());
        if (ImGui::MenuItem("Select All Keyframes on Property")) {
          state.selectedKeys.clear();
          for (int ki = 0; ki < static_cast<int>(tr->keyframes.size()); ++ki) {
            state.selectedKeys.push_back({ti, ki});
          }
          state.syncPrimaryKeyFromSelection();
        }
        if (ImGui::MenuItem("Clear Keyframes")) {
          auto& bag = (propCtxElemIdx >= 0 && propCtxElemIdx < nElems)
                          ? activeComp.elements[static_cast<size_t>(propCtxElemIdx)].props
                          : activeComp.props;
          const auto baked = iota::model::evaluateKeyframeTrack(*tr, std::max(0.0, compLocalPosSec));
          iota::model::applyKeyframeValueToPropertyBag(bag, propCtxPath, baked);
          iota::model::removeKeyframeTrack(project.desktopTracks, state.activeCompIdx, propCtxElemIdx, propCtxPath);
          pruneInvalidSelectedKeys(project, state);
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Clear Keyframes";
        }
      }
      const uint64_t oKey = makeTimelineOwnerKey(state.activeCompIdx, propCtxElemIdx);
      if (auto itRev = state.layerReveal.find(oKey); itRev != state.layerReveal.end()) {
        if (itRev->second.pinnedProps.count(propCtxPath) > 0 && ImGui::MenuItem("Hide Unanimated Row")) {
          itRev->second.pinnedProps.erase(propCtxPath);
        }
      }
      ImGui::EndPopup();
    }

    if (openKeyPopup) {
      ImGui::OpenPopup("##tl_key_ctx");
    }
    if (ImGui::BeginPopup("##tl_key_ctx")) {
      const size_t selCount = state.selectedKeys.size();
      if (selCount > 0) {
        auto applyEaseToAll = [&](iota::model::KeyframeEasing e) {
          for (const auto& s : state.selectedKeys) {
            if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project.desktopTracks.size())) {
              iota::model::applyKeyframeEasingPreset(
                  project.desktopTracks[static_cast<size_t>(s.trackIdx)], s.keyIdx, e);
            }
          }
          if (state.graphEditor.autoFitY) state.graphEditor.fitYRequested = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Set Keyframe Easing";
        };
        const auto primaryEase =
            (state.selTrackIdx >= 0 && state.selTrackIdx < static_cast<int>(project.desktopTracks.size()) &&
             state.selKeyIdx >= 0 &&
             state.selKeyIdx < static_cast<int>(project.desktopTracks[static_cast<size_t>(state.selTrackIdx)].keyframes.size()))
                ? project.desktopTracks[static_cast<size_t>(state.selTrackIdx)].keyframes[static_cast<size_t>(state.selKeyIdx)].easing
                : iota::model::KeyframeEasing::Linear;
        const auto primaryTanMode =
            (state.selTrackIdx >= 0 && state.selTrackIdx < static_cast<int>(project.desktopTracks.size()) &&
             state.selKeyIdx >= 0 &&
             state.selKeyIdx < static_cast<int>(project.desktopTracks[static_cast<size_t>(state.selTrackIdx)].keyframes.size()))
                ? project.desktopTracks[static_cast<size_t>(state.selTrackIdx)].keyframes[static_cast<size_t>(state.selKeyIdx)].tangentMode
                : iota::model::KeyframeTangentMode::Continuous;

        if (ImGui::BeginMenu("Interpolation")) {
          if (ImGui::MenuItem("Linear", nullptr, primaryEase == iota::model::KeyframeEasing::Linear)) {
            applyEaseToAll(iota::model::KeyframeEasing::Linear);
          }
          if (ImGui::MenuItem("Hold (Step)", nullptr, primaryEase == iota::model::KeyframeEasing::Hold)) {
            applyEaseToAll(iota::model::KeyframeEasing::Hold);
          }
          if (ImGui::MenuItem("Easy Ease\tF9", nullptr, primaryEase == iota::model::KeyframeEasing::EaseInOut)) {
            applyEaseToAll(iota::model::KeyframeEasing::EaseInOut);
          }
          if (ImGui::MenuItem("Easy Ease In\tShift+F9", nullptr, primaryEase == iota::model::KeyframeEasing::EaseIn)) {
            applyEaseToAll(iota::model::KeyframeEasing::EaseIn);
          }
          if (ImGui::MenuItem("Easy Ease Out\tCtrl+Shift+F9", nullptr, primaryEase == iota::model::KeyframeEasing::EaseOut)) {
            applyEaseToAll(iota::model::KeyframeEasing::EaseOut);
          }
          if (ImGui::MenuItem("Cubic Bezier", nullptr, primaryEase == iota::model::KeyframeEasing::CubicBezier)) {
            applyEaseToAll(iota::model::KeyframeEasing::CubicBezier);
          }
          ImGui::Separator();
          auto setTanMode = [&](iota::model::KeyframeTangentMode m, const char* lbl) {
            std::vector<int> touched;
            for (const auto& s : state.selectedKeys) {
              if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project.desktopTracks.size())) {
                auto& tr = project.desktopTracks[static_cast<size_t>(s.trackIdx)];
                if (s.keyIdx >= 0 && s.keyIdx < static_cast<int>(tr.keyframes.size())) {
                  auto& kf = tr.keyframes[static_cast<size_t>(s.keyIdx)];
                  kf.hasTangents = true;
                  kf.easing = iota::model::KeyframeEasing::CubicBezier;
                  kf.tangentMode = m;
                  if (m == iota::model::KeyframeTangentMode::Continuous) {
                    kf.outSpeed = kf.inSpeed;
                  }
                  touched.push_back(s.trackIdx);
                }
              }
            }
            if (m == iota::model::KeyframeTangentMode::Auto) {
              for (int ti : touched) iota::model::recomputeAutoTangents(project.desktopTracks[static_cast<size_t>(ti)]);
            }
            actions.undoSnapshotNeeded = true;
            actions.editLabel = lbl;
          };
          if (ImGui::MenuItem("Auto-Bezier Tangents", nullptr, primaryTanMode == iota::model::KeyframeTangentMode::Auto)) {
            setTanMode(iota::model::KeyframeTangentMode::Auto, "Set Auto-Bezier Tangents");
          }
          if (ImGui::MenuItem("Continuous (Linked) Handles", nullptr, primaryTanMode == iota::model::KeyframeTangentMode::Continuous)) {
            setTanMode(iota::model::KeyframeTangentMode::Continuous, "Link Keyframe Handles");
          }
          if (ImGui::MenuItem("Broken (Independent) Handles", nullptr, primaryTanMode == iota::model::KeyframeTangentMode::Broken)) {
            setTanMode(iota::model::KeyframeTangentMode::Broken, "Break Keyframe Handles");
          }
          ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Keyframe Velocity...\tCtrl+Shift+K")) {
          state.graphEditor.openVelocityModal = true;
        }
        if (ImGui::MenuItem("Keyframe Assistant: Time-Reverse", nullptr, false, selCount >= 2)) {
          std::map<int, std::vector<int>> byTrack;
          for (const auto& s : state.selectedKeys) byTrack[s.trackIdx].push_back(s.keyIdx);
          bool anyRev = false;
          for (const auto& [ti, kis] : byTrack) {
            if (ti >= 0 && ti < static_cast<int>(project.desktopTracks.size())) {
              if (iota::model::reverseKeyframesInPlace(project.desktopTracks[static_cast<size_t>(ti)], kis)) {
                anyRev = true;
              }
            }
          }
          if (anyRev) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Time-Reverse Keyframes";
          }
        }
        ImGui::Separator();
        if (selCount == 1 && ImGui::MenuItem("Edit Value / Time...")) {
          state.openKeyEditPopup = true;
          state.editKeyTrackIdx = state.selectedKeys.front().trackIdx;
          state.editKeyIdx = state.selectedKeys.front().keyIdx;
        }
        if (ImGui::MenuItem("Copy Keyframes\tCtrl+C")) {
          actions.requestCopyKeyframes = true;
        }
        if (ImGui::MenuItem("Paste Keyframes at Playhead\tCtrl+V", nullptr, false, !state.keyframeClipboard.items.empty())) {
          actions.requestPasteKeyframes = true;
        }
        if (ImGui::MenuItem("Open Graph Editor")) {
          state.graphEditorActive = true;
          state.graphEditor.fitYRequested = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Delete Selected Keyframes\tDel")) {
          actions.requestDeleteKeyframes = true;
        }
      }
      ImGui::EndPopup();
    }

    if (state.openKeyEditPopup) {
      ImGui::OpenPopup("##tl_key_edit");
      state.openKeyEditPopup = false;
    }
    if (ImGui::BeginPopup("##tl_key_edit")) {
      if (state.editKeyTrackIdx >= 0 && state.editKeyTrackIdx < static_cast<int>(project.desktopTracks.size())) {
        auto& tr = project.desktopTracks[static_cast<size_t>(state.editKeyTrackIdx)];
        if (state.editKeyIdx >= 0 && state.editKeyIdx < static_cast<int>(tr.keyframes.size())) {
          auto& kf = tr.keyframes[static_cast<size_t>(state.editKeyIdx)];
          ImGui::Text("Keyframe: %s", tr.propertyPath.c_str());
          ImGui::Separator();
          double tVal = kf.timeSec;
          if (ImGui::InputDouble("Time (s)", &tVal, 0.01, 0.1, "%.4f")) {
            kf.timeSec = std::max(0.0, tVal);
            moveAndResortTracksWithSelection(project, state, {state.editKeyTrackIdx});
            state.editKeyIdx = state.selKeyIdx;
          }
          if (ImGui::IsItemDeactivatedAfterEdit()) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Edit Keyframe Time";
          }
          switch (tr.valueType) {
            case iota::model::KeyframeValueType::Float: {
              float fv = std::get_if<float>(&kf.value) ? *std::get_if<float>(&kf.value) : 0.0f;
              if (ImGui::InputFloat("Value", &fv, 0.01f, 0.1f, "%.4f")) kf.value = fv;
              break;
            }
            case iota::model::KeyframeValueType::Int: {
              int iv = std::get_if<int64_t>(&kf.value) ? static_cast<int>(*std::get_if<int64_t>(&kf.value)) : 0;
              if (ImGui::InputInt("Value", &iv)) kf.value = static_cast<int64_t>(iv);
              break;
            }
            case iota::model::KeyframeValueType::Vec2: {
              iota::core::Vec2 v2{};
              if (const auto* p = std::get_if<iota::core::Vec2>(&kf.value)) v2 = *p;
              float arr[2] = {v2.x, v2.y};
              if (ImGui::InputFloat2("Value", arr, "%.4f")) kf.value = iota::core::Vec2{arr[0], arr[1]};
              break;
            }
            case iota::model::KeyframeValueType::Bool: {
              bool bv = std::get_if<bool>(&kf.value) ? *std::get_if<bool>(&kf.value) : false;
              if (ImGui::Checkbox("Value", &bv)) kf.value = bv;
              break;
            }
            default:
              ImGui::TextDisabled("(Edit color/value inline in property row)");
              break;
          }
          if (ImGui::IsItemDeactivatedAfterEdit()) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Edit Keyframe Value";
          }
          if (ImGui::Button("Done")) ImGui::CloseCurrentPopup();
        }
      }
      ImGui::EndPopup();
    }

    if (state.openClearTrackConfirm) {
      ImGui::OpenPopup("##tl_clear_confirm");
      state.openClearTrackConfirm = false;
    }
    if (ImGui::BeginPopupModal("##tl_clear_confirm", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::Text("Clear all %d keyframes on \"%s\"?", state.confirmClearKeyCount, state.confirmClearPropPath.c_str());
      ImGui::TextDisabled("The value at the playhead will remain as the static value.");
      ImGui::Spacing();
      if (ImGui::Button("Clear Keyframes", ImVec2(140.0f, 0.0f))) {
        if (state.confirmClearCompIdx >= 0 && state.confirmClearCompIdx < numComps) {
          auto& compRef = project.compositions[static_cast<size_t>(state.confirmClearCompIdx)];
          auto& bag = (state.confirmClearElemIdx >= 0 &&
                       state.confirmClearElemIdx < static_cast<int>(compRef.elements.size()))
                          ? compRef.elements[static_cast<size_t>(state.confirmClearElemIdx)].props
                          : compRef.props;
          iota::model::applyKeyframeValueToPropertyBag(bag, state.confirmClearPropPath, state.confirmClearBakedVal);
        }
        iota::model::removeKeyframeTrack(project.desktopTracks, state.confirmClearCompIdx,
                                         state.confirmClearElemIdx, state.confirmClearPropPath);
        pruneInvalidSelectedKeys(project, state);
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Clear Keyframes";
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }

    if (state.openAddPropPopup) {
      ImGui::OpenPopup("##tl_add_prop");
      state.openAddPropPopup = false;
    }
    if (ImGui::BeginPopup("##tl_add_prop")) {
      if (state.addPropElemIdx >= 0 && state.addPropElemIdx < nElems) {
        const auto& el = activeComp.elements[static_cast<size_t>(state.addPropElemIdx)];
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputTextWithHint("##prop_flt", "Filter property...", state.addPropFilter, sizeof(state.addPropFilter));
        ImGui::Separator();
        ImGui::BeginChild("##prop_pick_list", ImVec2(240.0f, 220.0f));
        for (const auto& item : el.props.items()) {
          if (!isPropertyKeyKeyframeable(item.entry)) continue;
          const std::string disp = iota::model::formatPropertyDisplayName(el.type, item.key);
          if (!containsCI(disp, state.addPropFilter) && !containsCI(item.key, state.addPropFilter)) continue;
          if (ImGui::Selectable((disp + " (" + item.key + ")").c_str())) {
            const uint64_t oKey = makeTimelineOwnerKey(state.activeCompIdx, state.addPropElemIdx);
            auto& rev = state.layerReveal[oKey];
            rev.expanded = true;
            rev.onlyAnimated = false;
            rev.pinnedProps.insert(item.key);
            ImGui::CloseCurrentPopup();
          }
        }
        ImGui::EndChild();
      }
      ImGui::EndPopup();
    }

    // --- Active Drag Processing ---
    if (state.dragKind != TimelinePanelState::DragKind::None) {
      if (state.dragKind == TimelinePanelState::DragKind::HeaderResize) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          state.headerWidth = std::clamp(
              state.dragInitHeaderWidth + (mousePos.x - state.dragStartMouseX),
              220.0f, std::min(640.0f, totalW - 140.0f));
        } else {
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::Playhead) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          const double localSec = snapCandidateTime(
              xToSec(mousePos.x), compLocalPosSec, compDurSec, activeComp, -1, state,
              &project.desktopTracks, false, safeFps);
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
      } else if (state.dragKind == TimelinePanelState::DragKind::MarqueeSelect) {
        state.marqueeCurX = mousePos.x;
        state.marqueeCurY = mousePos.y;
        const float rx0 = std::min(state.marqueeStartX, state.marqueeCurX);
        const float rx1 = std::max(state.marqueeStartX, state.marqueeCurX);
        const float ry0 = std::min(state.marqueeStartY, state.marqueeCurY);
        const float ry1 = std::max(state.marqueeStartY, state.marqueeCurY);
        dl->AddRectFilled(ImVec2(rx0, ry0), ImVec2(rx1, ry1), IM_COL32(75, 175, 240, 45));
        dl->AddRect(ImVec2(rx0, ry0), ImVec2(rx1, ry1), IM_COL32(95, 205, 255, 210), 0.0f, 0, 1.2f);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          if (!state.marqueeAdditive) state.selectedKeys.clear();
          for (const auto& h : marqueeHits) {
            if (h.x >= rx0 && h.x <= rx1 && h.y >= ry0 && h.y <= ry1) {
              if (!state.isKeySelected(h.trackIdx, h.keyIdx)) {
                state.selectedKeys.push_back({h.trackIdx, h.keyIdx});
              }
            }
          }
          state.syncPrimaryKeyFromSelection();
        } else {
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::LayerReorder) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          int dropIdx = 0;
          float bestDist = 1e9f;
          for (int bi = 0; bi < static_cast<int>(layerRowBoundariesY.size()); ++bi) {
            const float d = std::abs(mousePos.y - layerRowBoundariesY[static_cast<size_t>(bi)]);
            if (d < bestDist) {
              bestDist = d;
              dropIdx = bi;
            }
          }
          const int maxBi = std::max(0, static_cast<int>(layerRowBoundariesY.size()) - 1);
          state.dragReorderDropIdx = std::clamp(dropIdx, 0, maxBi);
          state.dragReorderInsertIdx =
              (state.dragReorderDropIdx < static_cast<int>(layerRowInsertIdx.size()))
                  ? layerRowInsertIdx[static_cast<size_t>(state.dragReorderDropIdx)]
                  : 0;
          if (!layerRowBoundariesY.empty()) {
            const float lineY = layerRowBoundariesY[static_cast<size_t>(state.dragReorderDropIdx)];
            dl->AddLine(ImVec2(winPos.x, lineY), ImVec2(trackX1, lineY), IM_COL32(85, 210, 255, 255), 2.2f);
          }
        } else {
          const auto refs = hierarchyState.selectedElements.empty()
                                ? std::vector<iota::model::ElementRef>{{state.activeCompIdx, state.dragReorderElemIdx}}
                                : hierarchyState.selectedElements;
          const int insertIdx = std::clamp(state.dragReorderInsertIdx, 0, nElems);
          auto moved = iota::model::moveElements(project, refs, state.activeCompIdx, insertIdx);
          if (!moved.empty()) {
            hierarchyState.setSelection(moved, state.activeCompIdx);
            actions.selectionChanged = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Reorder Timeline Layer";
          }
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::WorkAreaLeft ||
                 state.dragKind == TimelinePanelState::DragKind::WorkAreaRight) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
          const double localSec = snapCandidateTime(
              xToSec(mousePos.x), compLocalPosSec, compDurSec, activeComp, -1, state,
              &project.desktopTracks, false, safeFps, &project.metadata.markers, compStartSec);
          const double gSec = std::max(0.0, localSec + compStartSec);
          const double maxSpan = std::max(0.2, audioDurSec > 0.0 ? audioDurSec : timelineSpanSec);
          if (state.dragKind == TimelinePanelState::DragKind::WorkAreaLeft) {
            const double curEnd = (project.metadata.workAreaEndSec >= 0.0) ? project.metadata.workAreaEndSec : maxSpan;
            project.metadata.workAreaStartSec = std::clamp(gSec, 0.0, std::max(0.0, curEnd - 0.1));
          } else {
            const double curStart = (project.metadata.workAreaStartSec >= 0.0) ? project.metadata.workAreaStartSec : 0.0;
            project.metadata.workAreaEndSec = std::clamp(gSec, curStart + 0.1, maxSpan);
          }
          state.dragMutated = true;
        } else {
          if (state.dragMutated) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Adjust Work Area";
          }
          state.dragKind = TimelinePanelState::DragKind::None;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::Marker) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
            state.dragMarkerIdx >= 0 &&
            state.dragMarkerIdx < static_cast<int>(project.metadata.markers.size())) {
          const double localSec = snapCandidateTime(
              xToSec(mousePos.x), compLocalPosSec, compDurSec, activeComp, -1, state,
              &project.desktopTracks, false, safeFps);
          const double gSec = std::max(0.0, localSec + compStartSec);
          if (std::abs(gSec - project.metadata.markers[static_cast<size_t>(state.dragMarkerIdx)].timeSec) > 1e-4) {
            project.metadata.markers[static_cast<size_t>(state.dragMarkerIdx)].timeSec = gSec;
            state.dragMutated = true;
          }
        } else {
          if (state.dragMutated) {
            std::sort(project.metadata.markers.begin(), project.metadata.markers.end(),
                      [](const auto& a, const auto& b) { return a.timeSec < b.timeSec; });
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Move Timeline Marker";
          } else if (state.dragMarkerIdx >= 0 &&
                     state.dragMarkerIdx < static_cast<int>(project.metadata.markers.size())) {
            actions.requestSeek = true;
            actions.seekTargetSec = project.metadata.markers[static_cast<size_t>(state.dragMarkerIdx)].timeSec;
            actions.seekCommitResetSim = true;
          }
          state.dragKind = TimelinePanelState::DragKind::None;
          state.dragMarkerIdx = -1;
        }
      } else if (state.dragKind == TimelinePanelState::DragKind::Keyframe ||
                 state.dragKind == TimelinePanelState::DragKind::KeyframeStretch) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !state.dragKeySnapshots.empty()) {
          const double dxSec = static_cast<double>(mousePos.x - state.dragStartMouseX) / std::max(1.0, state.pixelsPerSec);
          if (std::abs(dxSec) > 1e-4) state.dragMutated = true;

          std::vector<int> dirtyTracks;
          if (state.dragKind == TimelinePanelState::DragKind::KeyframeStretch &&
              std::abs(state.dragStretchInitSpanSec) > 1e-4) {
            const double rawDraggedT = std::max(0.0, state.dragInitKeyTimeSec + dxSec);
            const double snappedDraggedT = snapCandidateTime(
                rawDraggedT, compLocalPosSec, compDurSec, activeComp, -1, state,
                &project.desktopTracks, true, safeFps);
            const double scale = std::max(0.05, (snappedDraggedT - state.dragStretchAnchorSec) / state.dragStretchInitSpanSec);
            for (const auto& snap : state.dragKeySnapshots) {
              if (snap.trackIdx < 0 || snap.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
              auto& kfs = project.desktopTracks[static_cast<size_t>(snap.trackIdx)].keyframes;
              if (snap.keyIdx < 0 || snap.keyIdx >= static_cast<int>(kfs.size())) continue;
              kfs[static_cast<size_t>(snap.keyIdx)].timeSec =
                  std::max(0.0, state.dragStretchAnchorSec + (snap.initTimeSec - state.dragStretchAnchorSec) * scale);
              if (std::find(dirtyTracks.begin(), dirtyTracks.end(), snap.trackIdx) == dirtyTracks.end()) {
                dirtyTracks.push_back(snap.trackIdx);
              }
            }
          } else {
            const double targetGrabbedT = snapCandidateTime(
                std::max(0.0, state.dragInitKeyTimeSec + dxSec),
                compLocalPosSec, compDurSec, activeComp, -1, state,
                &project.desktopTracks, true, safeFps);
            const double delta = std::max(targetGrabbedT - state.dragInitKeyTimeSec,
                                          -state.dragMinSelectedInitTimeSec);
            for (const auto& snap : state.dragKeySnapshots) {
              if (snap.trackIdx < 0 || snap.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
              auto& kfs = project.desktopTracks[static_cast<size_t>(snap.trackIdx)].keyframes;
              if (snap.keyIdx < 0 || snap.keyIdx >= static_cast<int>(kfs.size())) continue;
              kfs[static_cast<size_t>(snap.keyIdx)].timeSec = std::max(0.0, snap.initTimeSec + delta);
              if (std::find(dirtyTracks.begin(), dirtyTracks.end(), snap.trackIdx) == dirtyTracks.end()) {
                dirtyTracks.push_back(snap.trackIdx);
              }
            }
          }
          moveAndResortTracksWithSelection(project, state, dirtyTracks);
        } else {
          if (state.dragMutated) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = (state.dragKind == TimelinePanelState::DragKind::KeyframeStretch)
                                    ? "Time-Stretch Keyframes"
                                    : (state.dragKeySnapshots.size() > 1 ? "Move Keyframes" : "Move Keyframe");
          }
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
            if (std::abs(dxSec) > 1e-4) state.dragMutated = true;

            if (state.dragKind == TimelinePanelState::DragKind::TrimLeft) {
              const double rawIn = state.dragInitInSec + dxSec;
              const double snappedIn = snapCandidateTime(
                  rawIn, compLocalPosSec, compDurSec, activeComp, state.dragElemIdx, state,
                  &project.desktopTracks, false, safeFps);
              const double maxIn = (state.dragInitOutSec >= 0.0) ? std::max(0.0, state.dragInitOutSec - 0.05) : 3600.0;
              del.props.setFloat("inPointSec", static_cast<float>(std::clamp(snappedIn, 0.0, maxIn)),
                                 0.0f, 3600.0f, "9_timeline");
            } else if (state.dragKind == TimelinePanelState::DragKind::TrimRight) {
              const double rawOut = state.dragInitOutSec + dxSec;
              const double snappedOut = snapCandidateTime(
                  rawOut, compLocalPosSec, compDurSec, activeComp, state.dragElemIdx, state,
                  &project.desktopTracks, false, safeFps);
              const double minOut = state.dragInitInSec + 0.05;
              del.props.setFloat("outPointSec", static_cast<float>(std::clamp(snappedOut, minOut, 3600.0)),
                                 -1.0f, 3600.0f, "9_timeline");
            } else if (state.dragKind == TimelinePanelState::DragKind::ClipBody) {
              const double rawIn = std::max(0.0, state.dragInitInSec + dxSec);
              const double snappedIn = snapCandidateTime(
                  rawIn, compLocalPosSec, compDurSec, activeComp, state.dragElemIdx, state,
                  &project.desktopTracks, false, safeFps);
              const double shift = snappedIn - state.dragInitInSec;
              del.props.setFloat("inPointSec", static_cast<float>(std::clamp(snappedIn, 0.0, 3600.0)),
                                 0.0f, 3600.0f, "9_timeline");
              if (state.dragInitOutSec >= 0.0) {
                const double movedOut = std::max(snappedIn + 0.05, state.dragInitOutSec + shift);
                del.props.setFloat("outPointSec", static_cast<float>(std::clamp(movedOut, 0.05, 3600.0)),
                                   -1.0f, 3600.0f, "9_timeline");
              }
              if (!state.dragAltSlip && !state.dragKeySnapshots.empty()) {
                for (const auto& snap : state.dragKeySnapshots) {
                  if (snap.trackIdx < 0 || snap.trackIdx >= static_cast<int>(project.desktopTracks.size())) continue;
                  auto& kfs = project.desktopTracks[static_cast<size_t>(snap.trackIdx)].keyframes;
                  if (snap.keyIdx < 0 || snap.keyIdx >= static_cast<int>(kfs.size())) continue;
                  kfs[static_cast<size_t>(snap.keyIdx)].timeSec = std::max(0.0, snap.initTimeSec + shift);
                }
              }
            }
          } else {
            if (state.dragKind == TimelinePanelState::DragKind::ClipBody &&
                !state.dragAltSlip && !state.dragKeySnapshots.empty()) {
              std::vector<int> dirty;
              for (const auto& snap : state.dragKeySnapshots) {
                if (std::find(dirty.begin(), dirty.end(), snap.trackIdx) == dirty.end()) dirty.push_back(snap.trackIdx);
              }
              moveAndResortTracksWithSelection(project, state, dirty);
            }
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

    if (state.graphEditorActive) {
      const float scrollY = ImGui::GetScrollY();
      const float childVisH = ImGui::GetWindowHeight();
      const float graphY0 = (scrollY > 0.5f) ? std::max(waveY1, winPos.y + scrollY) : waveY1;
      const float graphY1 = std::max(graphY0 + 120.0f, winPos.y + scrollY + childVisH - 8.0f);
      renderTimelineGraphEditorCanvas(
          project, activeComp, graphVisibleTracks, compStartSec, compLocalPosSec,
          compDurSec, safeFps, trackX0, graphY0, trackX1, graphY1, state, actions);
    }

    // Playhead vertical cursor across full canvas height
    const float phBottomY = winPos.y + std::max(contentH, ImGui::GetScrollY() + ImGui::GetWindowHeight());
    dl->PushClipRect(ImVec2(trackX0, winPos.y), ImVec2(trackX1, phBottomY), true);
    const float phX = secToX(compLocalPosSec);
    if (phX >= trackX0 - 8.0f && phX <= trackX1 + 8.0f) {
      dl->AddTriangleFilled(ImVec2(phX - 5.0f, winPos.y + 1.0f),
                            ImVec2(phX + 5.0f, winPos.y + 1.0f),
                            ImVec2(phX, winPos.y + 9.0f),
                            IM_COL32(250, 95, 95, 255));
      dl->AddLine(ImVec2(phX, winPos.y + 9.0f), ImVec2(phX, phBottomY), IM_COL32(250, 95, 95, 230), 1.5f);
    }
    dl->PopClipRect();

    if (openRulerCtxPopup) {
      ImGui::OpenPopup("##tl_ruler_ctx");
    }
    if (ImGui::BeginPopup("##tl_ruler_ctx")) {
      if (ImGui::MenuItem("Add Marker Here\tM")) {
        iota::model::TimelineMarker mk;
        mk.timeSec = std::max(0.0, rulerCtxClickSec);
        mk.label = "Marker " + std::to_string(project.metadata.markers.size() + 1);
        project.metadata.markers.push_back(std::move(mk));
        std::sort(project.metadata.markers.begin(), project.metadata.markers.end(),
                  [](const auto& a, const auto& b) { return a.timeSec < b.timeSec; });
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Add Timeline Marker";
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Set Work Area Start Here\tB")) {
        const double maxSpan = std::max(0.2, audioDurSec > 0.0 ? audioDurSec : timelineSpanSec);
        const double curEnd = (project.metadata.workAreaEndSec >= 0.0) ? project.metadata.workAreaEndSec : maxSpan;
        project.metadata.workAreaStartSec = std::clamp(rulerCtxClickSec, 0.0, std::max(0.0, curEnd - 0.1));
        if (project.metadata.workAreaEndSec < 0.0) project.metadata.workAreaEndSec = maxSpan;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Set Work Area Start";
      }
      if (ImGui::MenuItem("Set Work Area End Here\tN")) {
        const double curStart = (project.metadata.workAreaStartSec >= 0.0) ? project.metadata.workAreaStartSec : 0.0;
        if (project.metadata.workAreaStartSec < 0.0) project.metadata.workAreaStartSec = 0.0;
        project.metadata.workAreaEndSec = std::max(curStart + 0.1, rulerCtxClickSec);
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Set Work Area End";
      }
      if (ImGui::MenuItem("Reset Work Area")) {
        project.metadata.workAreaStartSec = -1.0;
        project.metadata.workAreaEndSec = -1.0;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Reset Work Area";
      }
      ImGui::EndPopup();
    }

    if (state.openMarkerEditPopup) {
      ImGui::OpenPopup("##tl_marker_edit");
      state.openMarkerEditPopup = false;
    }
    if (ImGui::BeginPopup("##tl_marker_edit")) {
      if (state.editMarkerIdx >= 0 && state.editMarkerIdx < static_cast<int>(project.metadata.markers.size())) {
        auto& mk = project.metadata.markers[static_cast<size_t>(state.editMarkerIdx)];
        ImGui::Text("Edit Marker @ %.3fs", mk.timeSec);
        ImGui::SetNextItemWidth(190.0f);
        const bool enter = ImGui::InputText("##mk_lbl", state.markerLabelBuf, sizeof(state.markerLabelBuf),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        static constexpr const char* kMkColors[] = {"Cyan", "Amber", "Green", "Rose", "Violet"};
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("Color", &state.markerColorIdx, kMkColors, 5);
        if (ImGui::Button("Apply") || enter) {
          mk.label = state.markerLabelBuf;
          mk.colorIndex = std::clamp(state.markerColorIdx, 0, 4);
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Edit Timeline Marker";
          ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Delete")) {
          project.metadata.markers.erase(project.metadata.markers.begin() + state.editMarkerIdx);
          state.editMarkerIdx = -1;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Delete Timeline Marker";
          ImGui::CloseCurrentPopup();
        }
      } else {
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }

    ImGui::SetCursorScreenPos(ImVec2(winPos.x, winPos.y));
    ImGui::Dummy(ImVec2(totalW, contentH));
    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kAssetDragDropPayload)) {
        if (pl->Data != nullptr && pl->DataSize > 1) {
          const std::string uri(static_cast<const char*>(pl->Data));
          const int inserted = instantiateAssetIntoComp(project, state.activeCompIdx, uri);
          if (inserted >= 0) {
            hierarchyState.selectSingleElement(state.activeCompIdx, inserted);
            state.lastSyncedSelectedCompIdx = state.activeCompIdx;
            actions.selectionChanged = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Drop Asset into Timeline";
            actions.statusMessage = "Added layer from Project";
          }
        }
      }
      ImGui::EndDragDropTarget();
    }
  }
  ImGui::EndChild();

  renderGraphEditorToolbarAndModals(project, graphVisibleTracks, state, actions);

  ImGui::End();
}

}  // namespace iota::studio
