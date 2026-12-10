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

#include "iota/engine/scene_renderer.hpp"

#include "iota/core/procedural_assets.hpp"
#include "iota/core/thread_pool.hpp"
#include "iota/core/types.hpp"
#include "iota/core/utf8_path.hpp"
#include "iota/dsp/filters.hpp"
#include "iota/engine/builtin_shaders.hpp"
#include "iota/engine/layout.hpp"
#include "iota/engine/particle_form.hpp"
#include "iota/engine/particle_system.hpp"
#include "iota/engine/shader_params.hpp"
#include "iota/engine/shake_eval.hpp"
#include "iota/engine/twitch_eval.hpp"
#include "iota/engine/video_decoder.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace iota::engine {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline uint8_t asciiLowerFast(char c) noexcept {
  const auto uc = static_cast<uint8_t>(c);
  return (uc >= static_cast<uint8_t>('A') && uc <= static_cast<uint8_t>('Z')) ? (uc | 0x20u) : uc;
}

bool asciiEqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (asciiLowerFast(a[i]) != asciiLowerFast(b[i])) {
      return false;
    }
  }
  return true;
}

const iota::model::PropertyEntry* findPropCI(const iota::model::PropertyBag& bag,
                                             std::string_view name) noexcept {
  if (const auto* exact = bag.find(name)) {
    return exact;
  }
  for (const auto& [k, v] : bag.items()) {
    if (asciiEqualsIgnoreCase(k, name)) {
      return &v;
    }
  }
  return nullptr;
}

std::string_view getStringViewCI(const iota::model::PropertyBag& bag,
                                 std::string_view name,
                                 std::string_view fallback = {}) noexcept {
  if (const auto* e = findPropCI(bag, name)) {
    if (const auto* s = std::get_if<std::string>(&e->value)) {
      return *s;
    }
  }
  return fallback;
}

std::string getStringCI(const iota::model::PropertyBag& bag,
                        std::string_view name,
                        std::string_view fallback = {}) {
  return std::string(getStringViewCI(bag, name, fallback));
}

inline uint64_t fnvMixBytes(uint64_t h, const void* ptr, size_t len) noexcept {
  const auto* pBytes = static_cast<const uint8_t*>(ptr);
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<uint64_t>(pBytes[i]);
    h *= 1099511628211ULL;
  }
  return h;
}

uint64_t hashPropertyEntry(uint64_t h, const iota::model::PropertyEntry& entry) noexcept {
  const uint8_t vIdx = static_cast<uint8_t>(entry.value.index());
  h = fnvMixBytes(h, &vIdx, 1u);
  if (const auto* b = std::get_if<bool>(&entry.value)) {
    const uint8_t bv = *b ? 1u : 0u;
    h = fnvMixBytes(h, &bv, 1u);
  } else if (const auto* iv = std::get_if<int64_t>(&entry.value)) {
    h = fnvMixBytes(h, iv, sizeof(*iv));
  } else if (const auto* dv = std::get_if<double>(&entry.value)) {
    h = fnvMixBytes(h, dv, sizeof(*dv));
  } else if (const auto* sv = std::get_if<std::string>(&entry.value)) {
    const uint32_t sz = static_cast<uint32_t>(sv->size());
    h = fnvMixBytes(h, &sz, sizeof(sz));
    h = fnvMixBytes(h, sv->data(), sv->size());
  }
  const uint32_t cCount = static_cast<uint32_t>(entry.children.size());
  h = fnvMixBytes(h, &cCount, sizeof(cCount));
  for (const auto& ch : entry.children) {
    const uint32_t kSz = static_cast<uint32_t>(ch.key.size());
    h = fnvMixBytes(h, &kSz, sizeof(kSz));
    h = fnvMixBytes(h, ch.key.data(), ch.key.size());
    h = hashPropertyEntry(h, ch.entry);
  }
  return h;
}

uint64_t hashPropertyBag(const iota::model::PropertyBag& bag) noexcept {
  uint64_t h = 14695981039346656037ULL;
  const uint32_t count = static_cast<uint32_t>(bag.items().size());
  h = fnvMixBytes(h, &count, sizeof(count));
  for (const auto& item : bag.items()) {
    const uint32_t kSz = static_cast<uint32_t>(item.key.size());
    h = fnvMixBytes(h, &kSz, sizeof(kSz));
    h = fnvMixBytes(h, item.key.data(), item.key.size());
    h = hashPropertyEntry(h, item.entry);
  }
  return h;
}

enum class CachedSegmentKind : uint8_t {
  None = 0,
  Line = 1,
  Bars = 2,
  RoundBars = 3,
  SharpBars = 4,
};

struct SegmentStaticConfig {
  bool present = false;
  CachedSegmentKind segKind = CachedSegmentKind::None;
  iota::core::ColorRgba cFrom{255, 255, 255, 255};
  iota::core::ColorRgba cTo{255, 255, 255, 255};
  float fixedH = 0.0f;
  float heightMul = 1.0f;
  float barWidthScale = 0.6f;
  bool mirror = false;
  bool flipEveryOther = false;
};

struct BarsStaticConfig {
  uint64_t propHash = 0;
  int providerIdxRaw = 0;
  int delay = 0;
  int accDelay = 0;
  int softness = 0;
  bool flipInput = false;
  float heightScaleBase = 2.0f;
  float minHFrac = 0.01f;
  float maxHFrac = 1.0f;
  std::string shapeKind = "Circle";
  float shapeRadius = 0.7f;
  float shapeGap = 0.0f;
  int shapeSides = 6;
  bool closedShape = true;
  bool closedCurve = true;
  iota::dsp::CurveInterpolationMode curveMode = iota::dsp::CurveInterpolationMode::None;
  int curveSubs = 4;
  iota::core::BlendMode blend = iota::core::BlendMode::Alpha;
  iota::model::MVariableFloat colorBlendOffsetMVar;
  SegmentStaticConfig seg1{};
  SegmentStaticConfig seg2{};
};

struct ParticleStaticConfig {
  uint64_t propHash = 0;
  ParticleSimConfig baseCfg{};
  bool hasEmitRateMVar = false;
  iota::model::MVariableFloat emitRateMVar;
  iota::model::MVariableFloat overallSpeedMVar;
  bool hasPhysTimeMVar = false;
  iota::model::MVariableFloat physTimeMVar;
  std::string customImage = "internalres:particle_blur01";
  std::string emitterLayer;
  iota::core::BlendMode blend = iota::core::BlendMode::Add;
};

struct LayoutStaticConfig {
  uint64_t propHash = 0;
  iota::core::Vec2 position{0.5f, 0.5f};
  iota::core::Vec2 alignmentPosition{0.5f, 0.5f};
  iota::core::Vec2 scale{1.0f, 1.0f};
  AnchorMode anchorX = AnchorMode::Unset;
  AnchorMode anchorY = AnchorMode::Unset;
  bool scaleIsUniform = false;
  float baseRot = 0.0f;
  iota::model::MVariableFloat measurePos;
  iota::model::MVariableFloat measureScale;
  iota::model::MVariableFloat measureRot;
};

struct AudioProviderCachedCfg {
  uint64_t propHash = 0;
  iota::dsp::SpectrumConfig cfg{};
};

uint64_t makeElementCacheKey(int compIdx, int elemIdx, int rid) noexcept {
  if (rid >= 0) {
    return (1ULL << 63) | static_cast<uint64_t>(static_cast<uint32_t>(rid));
  }
  return (static_cast<uint64_t>(static_cast<uint32_t>(compIdx)) << 32) |
         static_cast<uint32_t>(elemIdx);
}

SegmentStaticConfig parseSegmentStatic(const iota::model::PropertyEntry* segEntry) {
  SegmentStaticConfig out;
  if (!segEntry) return out;
  const auto* sk = std::get_if<std::string>(&segEntry->value);
  if (!sk || *sk == "None") {
    return out;
  }
  out.present = true;
  if (*sk == "Line") out.segKind = CachedSegmentKind::Line;
  else if (*sk == "SharpBars") out.segKind = CachedSegmentKind::SharpBars;
  else if (*sk == "RoundBars") out.segKind = CachedSegmentKind::RoundBars;
  else out.segKind = CachedSegmentKind::Bars;

  auto childColor = [&](std::string_view k, iota::core::ColorRgba def) -> iota::core::ColorRgba {
    if (const auto* c = segEntry->findChild(k)) {
      if (const auto* iv = std::get_if<int64_t>(&c->value)) {
        return iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*iv));
      }
    }
    return def;
  };
  auto childFloat = [&](std::string_view k, float def) -> float {
    if (const auto* c = segEntry->findChild(k)) {
      if (const auto* dv = std::get_if<double>(&c->value)) return static_cast<float>(*dv);
      if (const auto* iv = std::get_if<int64_t>(&c->value)) return static_cast<float>(*iv);
    }
    return def;
  };
  auto childBool = [&](std::string_view k, bool def) -> bool {
    if (const auto* c = segEntry->findChild(k)) {
      if (const auto* b = std::get_if<bool>(&c->value)) return *b;
      if (const auto* iv = std::get_if<int64_t>(&c->value)) return *iv != 0;
    }
    return def;
  };

  out.cFrom = childColor("colorFrom", {255, 255, 255, 255});
  out.cTo = childColor("colorTo", out.cFrom);
  out.fixedH = childFloat("fixedHeight", 0.0f);
  out.heightMul = childFloat("barHeightMultiplier", 1.0f);
  out.barWidthScale = std::clamp(childFloat("barWidth", 0.6f), 0.05f, 3.0f);
  out.mirror = childBool("mirror", false);
  out.flipEveryOther = childBool("flipEveryOther", false);
  return out;
}

bool getBoolCI(const iota::model::PropertyBag& bag, std::string_view name, bool fallback = false) {
  if (const auto* e = findPropCI(bag, name)) {
    if (const auto* b = std::get_if<bool>(&e->value)) return *b;
    if (const auto* iv = std::get_if<int64_t>(&e->value)) return *iv != 0;
    if (const auto* dv = std::get_if<double>(&e->value)) return *dv != 0.0;
    if (const auto* sv = std::get_if<std::string>(&e->value)) return *sv == "1" || *sv == "true";
  }
  return fallback;
}

int getIntCI(const iota::model::PropertyBag& bag, std::string_view name, int fallback = 0) {
  if (const auto* e = findPropCI(bag, name)) {
    if (const auto* iv = std::get_if<int64_t>(&e->value)) return static_cast<int>(*iv);
    if (const auto* dv = std::get_if<double>(&e->value)) return static_cast<int>(std::llround(*dv));
    if (const auto* b = std::get_if<bool>(&e->value)) return *b ? 1 : 0;
  }
  return fallback;
}

float getFloatCI(const iota::model::PropertyBag& bag, std::string_view name, float fallback = 0.0f) {
  if (const auto* e = findPropCI(bag, name)) {
    if (const auto* dv = std::get_if<double>(&e->value)) return static_cast<float>(*dv);
    if (const auto* iv = std::get_if<int64_t>(&e->value)) return static_cast<float>(*iv);
    if (const auto* b = std::get_if<bool>(&e->value)) return *b ? 1.0f : 0.0f;
  }
  return fallback;
}

iota::core::ColorRgba getColorArgbCI(const iota::model::PropertyBag& bag,
                                     std::string_view name,
                                     iota::core::ColorRgba fallback) {
  if (const auto* e = findPropCI(bag, name)) {
    if (const auto* iv = std::get_if<int64_t>(&e->value)) {
      return iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*iv));
    }
    if (const auto* dv = std::get_if<double>(&e->value)) {
      return iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*dv));
    }
  }
  return fallback;
}

iota::core::ColorHslaNorm getColorHslaCI(const iota::model::PropertyBag& bag,
                                         std::string_view name,
                                         iota::core::ColorHslaNorm fallback) {
  if (const auto* e = findPropCI(bag, name)) {
    if (const auto* sv = std::get_if<std::string>(&e->value)) {
      if (auto parsed = iota::core::parseHsla4f(*sv)) {
        return *parsed;
      }
    }
  }
  return fallback;
}

constexpr uint64_t makeOwnerTrackKey(int compIdx, int elemIdx) noexcept {
  return (static_cast<uint64_t>(static_cast<uint32_t>(compIdx)) << 32) |
         static_cast<uint64_t>(static_cast<uint32_t>(elemIdx));
}

std::optional<int> parseCompositionRef(std::string_view uri) noexcept {
  constexpr std::string_view prefix = "composition:";
  if (uri.size() <= prefix.size() || uri.substr(0, prefix.size()) != prefix) {
    return std::nullopt;
  }
  int idx = 0;
  for (char c : uri.substr(prefix.size())) {
    if (c < '0' || c > '9') return std::nullopt;
    idx = idx * 10 + (c - '0');
  }
  return idx;
}

bool isMaskUriActive(std::string_view uri) noexcept {
  return !uri.empty() && !asciiEqualsIgnoreCase(uri, "internalres:transparent");
}

bool hasActiveMaskProp(const iota::model::PropertyBag& p) noexcept {
  return isMaskUriActive(getStringCI(p, "MaskImage", ""));
}

void computeMaskUniforms(std::string_view mode,
                         float& addA,
                         float& mulA,
                         float& addL,
                         float& mulL,
                         float& invertFinal) noexcept {
  invertFinal = 0.0f;
  if (asciiEqualsIgnoreCase(mode, "TransparencyAndBlacks")) {
    addA = 0.0f; mulA = 1.0f; addL = 0.0f; mulL = 1.0f;
  } else if (asciiEqualsIgnoreCase(mode, "TransparencyAndWhites")) {
    addA = 0.0f; mulA = 1.0f; addL = 1.0f; mulL = -1.0f;
  } else if (asciiEqualsIgnoreCase(mode, "InvertedTransparency")) {
    addA = 1.0f; mulA = -1.0f; addL = 1.0f; mulL = 0.0f;
  } else if (asciiEqualsIgnoreCase(mode, "Luma")) {
    addA = 1.0f; mulA = 0.0f; addL = 0.0f; mulL = 1.0f;
  } else if (asciiEqualsIgnoreCase(mode, "InvertedLuma")) {
    addA = 1.0f; mulA = 0.0f; addL = 1.0f; mulL = -1.0f;
  } else if (asciiEqualsIgnoreCase(mode, "InvertedLumaAlpha")) {
    addA = 0.0f; mulA = 1.0f; addL = 0.0f; mulL = 1.0f;
    invertFinal = 1.0f;
  } else {
    // Transparency (default)
    addA = 0.0f; mulA = 1.0f; addL = 1.0f; mulL = 0.0f;
  }
}

bool evalElementTimelineState(const iota::model::Element& el,
                              double compLocalTimeSec,
                              double compDurationSec,
                              float& outFade) noexcept {
  if (!iota::model::elementSupportsTimelineTrim(el.type)) {
    outFade = 1.0f;
    return true;
  }
  const double inPt = std::max(0.0, static_cast<double>(getFloatCI(el.props, "inPointSec", 0.0f)));
  const double outPt = static_cast<double>(getFloatCI(el.props, "outPointSec", -1.0f));
  if (compLocalTimeSec < inPt) {
    outFade = 0.0f;
    return false;
  }
  if (outPt >= 0.0 && compLocalTimeSec >= outPt) {
    outFade = 0.0f;
    return false;
  }

  const double fadeIn = std::max(0.0, static_cast<double>(getFloatCI(el.props, "fadeInSec", 0.0f)));
  const double fadeOut = std::max(0.0, static_cast<double>(getFloatCI(el.props, "fadeOutSec", 0.0f)));
  const double effectiveEnd = (outPt >= 0.0) ? outPt : compDurationSec;

  float fade = 1.0f;
  if (fadeIn > 1e-4) {
    fade = std::min(fade, static_cast<float>(std::clamp((compLocalTimeSec - inPt) / fadeIn, 0.0, 1.0)));
  }
  if (fadeOut > 1e-4 && effectiveEnd > inPt) {
    fade = std::min(fade, static_cast<float>(std::clamp((effectiveEnd - compLocalTimeSec) / fadeOut, 0.0, 1.0)));
  }
  const float layerOpacity = std::clamp(getFloatCI(el.props, "opacity", 1.0f), 0.0f, 1.0f);
  outFade = std::clamp(fade * layerOpacity, 0.0f, 1.0f);
  return true;
}

void applyLayerFadeToColorAndBlend(iota::core::ColorRgba& col,
                                   iota::core::BlendMode& blend,
                                   float fade) noexcept {
  const float f = std::clamp(fade, 0.0f, 1.0f);
  if (f >= 0.999f) {
    return;
  }
  if (blend == iota::core::BlendMode::Opaque) {
    blend = iota::core::BlendMode::Alpha;
  }
  auto scaleU8 = [f](uint8_t v) noexcept -> uint8_t {
    return static_cast<uint8_t>(std::clamp(std::lround(static_cast<float>(v) * f), 0l, 255l));
  };
  if (blend == iota::core::BlendMode::PreMulAlpha ||
      blend == iota::core::BlendMode::Add ||
      blend == iota::core::BlendMode::Screen) {
    col.r = scaleU8(col.r);
    col.g = scaleU8(col.g);
    col.b = scaleU8(col.b);
    col.a = scaleU8(col.a);
  } else {
    col.a = scaleU8(col.a);
  }
}

void applyBarsSegFade(iota::core::ColorRgba& col,
                      iota::core::BlendMode blend,
                      float fade) noexcept {
  const float f = std::clamp(fade, 0.0f, 1.0f);
  if (f >= 0.999f) {
    return;
  }
  auto scaleU8 = [f](uint8_t v) noexcept -> uint8_t {
    return static_cast<uint8_t>(std::clamp(std::lround(static_cast<float>(v) * f), 0l, 255l));
  };
  // Note: GPU/CPU Bars shaders multiply RGB by .a themselves when blend == PreMulAlpha
  if (blend == iota::core::BlendMode::Add || blend == iota::core::BlendMode::Screen) {
    col.r = scaleU8(col.r);
    col.g = scaleU8(col.g);
    col.b = scaleU8(col.b);
    col.a = scaleU8(col.a);
  } else {
    col.a = scaleU8(col.a);
  }
}

void appendQuadVertices(iota::core::RectF r,
                        uint32_t abgr,
                        bool flipY,
                        std::vector<iota::rhi::VertexPosColUv>& verts,
                        std::vector<uint32_t>& indices,
                        float u0 = 0.0f,
                        float u1 = 1.0f) {
  const float vTop = flipY ? 1.0f : 0.0f;
  const float vBot = flipY ? 0.0f : 1.0f;
  const uint32_t base = static_cast<uint32_t>(verts.size());
  verts.push_back({r.left, r.top, 0.0f, abgr, u0, vTop});
  verts.push_back({r.right, r.top, 0.0f, abgr, u1, vTop});
  verts.push_back({r.right, r.bottom, 0.0f, abgr, u1, vBot});
  verts.push_back({r.left, r.bottom, 0.0f, abgr, u0, vBot});
  indices.push_back(base + 0);
  indices.push_back(base + 1);
  indices.push_back(base + 2);
  indices.push_back(base + 0);
  indices.push_back(base + 2);
  indices.push_back(base + 3);
}

void appendPolygonFanVertices(iota::core::RectF r,
                              int sides,
                              float radiusScale,
                              float gapNorm,
                              uint32_t abgr,
                              bool flipY,
                              std::vector<iota::rhi::VertexPosColUv>& verts,
                              std::vector<uint32_t>& indices) {
  const int n = std::clamp(sides, 3, 128);
  const float cx = r.centerX();
  const float cy = r.centerY();
  const float rx = r.width() * 0.5f * std::max(0.05f, radiusScale);
  const float ry = r.height() * 0.5f * std::max(0.05f, radiusScale);
  const float startAngle = -kPi * 0.5f + gapNorm * kPi;
  const float sweep = (1.0f - std::clamp(gapNorm, 0.0f, 0.95f)) * kTwoPi;

  auto toUv = [&](float x, float y) -> iota::core::Vec2 {
    const float u = (r.width() > 1e-4f) ? ((x - r.left) / r.width()) : 0.5f;
    float v = (r.height() > 1e-4f) ? ((y - r.top) / r.height()) : 0.5f;
    if (flipY) v = 1.0f - v;
    return {u, v};
  };

  const uint32_t centerIdx = static_cast<uint32_t>(verts.size());
  const auto centerUv = toUv(cx, cy);
  verts.push_back({cx, cy, 0.0f, abgr, centerUv.x, centerUv.y});

  const int ringCount = (gapNorm > 1e-4f) ? (n + 1) : n;
  for (int i = 0; i < ringCount; ++i) {
    const float frac = (gapNorm > 1e-4f)
                           ? (static_cast<float>(i) / static_cast<float>(n))
                           : (static_cast<float>(i) / static_cast<float>(n));
    const float ang = startAngle + frac * sweep;
    const float vx = cx + std::cos(ang) * rx;
    const float vy = cy + std::sin(ang) * ry;
    const auto uv = toUv(vx, vy);
    verts.push_back({vx, vy, 0.0f, abgr, uv.x, uv.y});
  }

  const int triCount = (gapNorm > 1e-4f) ? n : n;
  for (int i = 0; i < triCount; ++i) {
    const uint32_t i0 = centerIdx + 1 + static_cast<uint32_t>(i);
    const uint32_t i1 = (gapNorm > 1e-4f)
                            ? (centerIdx + 1 + static_cast<uint32_t>(i + 1))
                            : (centerIdx + 1 + static_cast<uint32_t>((i + 1) % n));
    indices.push_back(centerIdx);
    indices.push_back(i0);
    indices.push_back(i1);
  }
}

struct ShapePoint {
  float x = 0.0f;
  float y = 0.0f;
  float nx = 0.0f;
  float ny = -1.0f;
  float tangentAngle = 0.0f;
};

struct CachedCircleUnit {
  int count = 0;
  float gap = -1.0f;
  std::vector<float> nx;
  std::vector<float> ny;
  std::vector<float> tangentAngle;
};

const CachedCircleUnit& getOrBuildCircleUnit(std::vector<CachedCircleUnit>& cache, int count, float gap) {
  for (const auto& entry : cache) {
    if (entry.count == count && std::abs(entry.gap - gap) <= 1e-6f) {
      return entry;
    }
  }
  if (cache.size() >= 16u) {
    cache.erase(cache.begin());
  }
  CachedCircleUnit entry;
  entry.count = count;
  entry.gap = gap;
  entry.nx.resize(static_cast<size_t>(count));
  entry.ny.resize(static_cast<size_t>(count));
  entry.tangentAngle.resize(static_cast<size_t>(count));

  const float startAngle = -kPi * 0.5f + gap * kPi;
  const float sweep = (1.0f - gap) * kTwoPi;
  const float invDenom = (count > 1 && gap > 1e-4f)
                             ? (1.0f / static_cast<float>(count - 1))
                             : (1.0f / static_cast<float>(count));
  float* nxPtr = entry.nx.data();
  float* nyPtr = entry.ny.data();
  float* tanPtr = entry.tangentAngle.data();
  for (int i = 0; i < count; ++i) {
    const float ang = startAngle + (static_cast<float>(i) * invDenom) * sweep;
    nxPtr[i] = std::cos(ang);
    nyPtr[i] = std::sin(ang);
    tanPtr[i] = ang + kPi * 0.5f;
  }
  cache.push_back(std::move(entry));
  return cache.back();
}

void buildShapePathPoints(const iota::model::PropertyEntry* shapeProp,
                          iota::core::RectF rect,
                          int count,
                          std::vector<CachedCircleUnit>& circleCache,
                          std::vector<ShapePoint>& outPoints) {
  outPoints.clear();
  if (count <= 0) return;

  const std::string_view kind =
      (shapeProp && std::get_if<std::string>(&shapeProp->value))
          ? std::string_view(*std::get_if<std::string>(&shapeProp->value))
          : std::string_view("Circle");

  const float cx = rect.centerX();
  const float cy = rect.centerY();
  const float minDim = std::min(rect.width(), rect.height());

  auto childFloat = [&](std::string_view k, float def) -> float {
    if (shapeProp) {
      if (const auto* c = shapeProp->findChild(k)) {
        if (const auto* dv = std::get_if<double>(&c->value)) return static_cast<float>(*dv);
        if (const auto* iv = std::get_if<int64_t>(&c->value)) return static_cast<float>(*iv);
      }
    }
    return def;
  };
  auto childInt = [&](std::string_view k, int def) -> int {
    if (shapeProp) {
      if (const auto* c = shapeProp->findChild(k)) {
        if (const auto* iv = std::get_if<int64_t>(&c->value)) return static_cast<int>(*iv);
        if (const auto* dv = std::get_if<double>(&c->value)) return static_cast<int>(std::llround(*dv));
      }
    }
    return def;
  };

  outPoints.resize(static_cast<size_t>(count));
  ShapePoint* dst = outPoints.data();

  if (kind == "HorizontalLine") {
    const float invDenom = (count > 1) ? (1.0f / static_cast<float>(count - 1)) : 0.0f;
    for (int i = 0; i < count; ++i) {
      const float t = (count > 1) ? (static_cast<float>(i) * invDenom) : 0.5f;
      dst[i] = {rect.left + t * rect.width(), cy, 0.0f, -1.0f, 0.0f};
    }
    return;
  }

  if (kind == "SidedPolygon") {
    const int sides = std::clamp(childInt("sides", 6), 3, 18);
    const float rad = minDim * 0.5f * std::max(0.05f, childFloat("radius", 0.7f));
    std::array<iota::core::Vec2, 18> verts{};
    for (int s = 0; s < sides; ++s) {
      const float a = -kPi * 0.5f + kTwoPi * (static_cast<float>(s) / static_cast<float>(sides));
      verts[static_cast<size_t>(s)] = {cx + std::cos(a) * rad, cy + std::sin(a) * rad};
    }
    const float invCount = 1.0f / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
      const float pos = (static_cast<float>(i) * invCount) * static_cast<float>(sides);
      const int e = static_cast<int>(std::floor(pos)) % sides;
      const int eNext = (e + 1 < sides) ? (e + 1) : 0;
      const float localT = pos - std::floor(pos);
      const auto p0 = verts[static_cast<size_t>(e)];
      const auto p1 = verts[static_cast<size_t>(eNext)];
      const float ex = p1.x - p0.x;
      const float ey = p1.y - p0.y;
      const float invLen = 1.0f / std::max(1e-4f, std::hypot(ex, ey));
      dst[i] = {p0.x + ex * localT, p0.y + ey * localT, ey * invLen, -ex * invLen, std::atan2(ey, ex)};
    }
    return;
  }

  if (kind == "Letter" || kind == "Year") {
    // Stylized geometric triangle/A outline centered in rect
    const float rad = minDim * 0.45f * std::max(0.05f, childFloat("radius", 0.8f));
    const std::array<iota::core::Vec2, 6> poly = {{
        {cx - 0.65f * rad, cy + 0.85f * rad},
        {cx, cy - 0.90f * rad},
        {cx + 0.65f * rad, cy + 0.85f * rad},
        {cx + 0.35f * rad, cy + 0.25f * rad},
        {cx - 0.35f * rad, cy + 0.25f * rad},
        {cx - 0.65f * rad, cy + 0.85f * rad},
    }};
    const int segs = static_cast<int>(poly.size() - 1);
    const float invCount = 1.0f / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
      const float pos = (static_cast<float>(i) * invCount) * static_cast<float>(segs);
      const int s = std::clamp(static_cast<int>(std::floor(pos)), 0, segs - 1);
      const float t = pos - static_cast<float>(s);
      const float x = poly[static_cast<size_t>(s)].x + (poly[static_cast<size_t>(s + 1)].x - poly[static_cast<size_t>(s)].x) * t;
      const float y = poly[static_cast<size_t>(s)].y + (poly[static_cast<size_t>(s + 1)].y - poly[static_cast<size_t>(s)].y) * t;
      const float dx = x - cx;
      const float dy = y - cy;
      const float invDLen = 1.0f / std::max(1e-4f, std::hypot(dx, dy));
      dst[i] = {x, y, dx * invDLen, dy * invDLen, std::atan2(dy, dx) + kPi * 0.5f};
    }
    return;
  }

  // Circle (default): reuse cached unit directions to avoid per-frame sin/cos trig
  const float rad = minDim * 0.5f * std::max(0.05f, childFloat("radius", 0.7f));
  const float gap = std::clamp(childFloat("gap", 0.0f), 0.0f, 0.9f);
  const auto& unit = getOrBuildCircleUnit(circleCache, count, gap);
  const float* nxPtr = unit.nx.data();
  const float* nyPtr = unit.ny.data();
  const float* tanPtr = unit.tangentAngle.data();
  for (int i = 0; i < count; ++i) {
    const float nx = nxPtr[i];
    const float ny = nyPtr[i];
    dst[i] = {cx + nx * rad, cy + ny * rad, nx, ny, tanPtr[i]};
  }
}

bool hasGlslDecl(std::string_view code, bool isInput, std::string_view ident) {
  std::vector<std::string_view> toks;
  size_t i = 0;
  const size_t n = code.size();
  while (i < n) {
    const char c = code[i];
    if (c == '/' && i + 1 < n && code[i + 1] == '/') {
      i += 2;
      while (i < n && code[i] != '\n') ++i;
      continue;
    }
    if (c == '/' && i + 1 < n && code[i + 1] == '*') {
      i += 2;
      while (i + 1 < n && !(code[i] == '*' && code[i + 1] == '/')) ++i;
      i = std::min(i + 2, n);
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(c))) {
      ++i;
      continue;
    }
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
      const size_t start = i;
      while (i < n && (std::isalnum(static_cast<unsigned char>(code[i])) || code[i] == '_')) {
        ++i;
      }
      toks.push_back(code.substr(start, i - start));
      continue;
    }
    if (c == '{' || c == '}' || c == '(' || c == ')' || c == ';') {
      toks.push_back(code.substr(i, 1));
    }
    ++i;
  }

  int braceDepth = 0;
  int parenDepth = 0;
  for (size_t k = 0; k < toks.size(); ++k) {
    const std::string_view tok = toks[k];
    if (tok == "{") {
      ++braceDepth;
      continue;
    }
    if (tok == "}") {
      braceDepth = std::max(0, braceDepth - 1);
      continue;
    }
    if (tok == "(") {
      ++parenDepth;
      continue;
    }
    if (tok == ")") {
      parenDepth = std::max(0, parenDepth - 1);
      continue;
    }
    if (braceDepth == 0 && parenDepth == 0 &&
        (isInput ? (tok == "in" || tok == "varying") : (tok == "out"))) {
      for (size_t j = k + 1; j < toks.size(); ++j) {
        const std::string_view tj = toks[j];
        if (tj == ";" || tj == "{" || tj == "}" || tj == "(" || tj == ")") break;
        if (tj == ident) return true;
      }
    }
  }
  return false;
}

std::string_view stripUtf8BomSv(std::string_view s) noexcept {
  if (s.size() >= 3 &&
      static_cast<uint8_t>(s[0]) == 0xEF &&
      static_cast<uint8_t>(s[1]) == 0xBB &&
      static_cast<uint8_t>(s[2]) == 0xBF) {
    return s.substr(3);
  }
  return s;
}

bool isGlslIdentChar(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_';
}

struct GlslVersionDirective {
  bool found = false;
  int version = 0;
  bool isEs = false;
  size_t lineStart = 0;
  size_t lineEndWithNewline = 0;
};

GlslVersionDirective findGlslVersionDirective(std::string_view src) noexcept {
  GlslVersionDirective info;
  bool inBlockComment = false;
  size_t pos = 0;
  while (pos < src.size()) {
    const size_t lineStart = pos;
    const size_t nlPos = src.find('\n', pos);
    const size_t lineEnd = (nlPos == std::string_view::npos) ? src.size() : nlPos;
    const size_t lineEndWithNl = (nlPos == std::string_view::npos) ? src.size() : (nlPos + 1);

    size_t i = lineStart;
    bool hitCodeBeforeHash = false;
    while (i < lineEnd) {
      if (inBlockComment) {
        const size_t closePos = src.find("*/", i);
        if (closePos == std::string_view::npos || closePos >= lineEnd) {
          i = lineEnd;
          break;
        }
        inBlockComment = false;
        i = closePos + 2;
        continue;
      }
      const char ch = src[i];
      if (ch == ' ' || ch == '\t' || ch == '\r') {
        ++i;
        continue;
      }
      if (ch == '/' && i + 1 < lineEnd && src[i + 1] == '/') {
        i = lineEnd;
        break;
      }
      if (ch == '/' && i + 1 < lineEnd && src[i + 1] == '*') {
        inBlockComment = true;
        i += 2;
        continue;
      }
      if (ch == '#') {
        break;
      }
      hitCodeBeforeHash = true;
      break;
    }

    if (!hitCodeBeforeHash && !inBlockComment && i < lineEnd && src[i] == '#') {
      size_t p = i + 1;
      while (p < lineEnd && (src[p] == ' ' || src[p] == '\t')) {
        ++p;
      }
      constexpr std::string_view kVersionKw = "version";
      if (lineEnd - p >= kVersionKw.size() &&
          src.substr(p, kVersionKw.size()) == kVersionKw &&
          (p + kVersionKw.size() == lineEnd ||
           !isGlslIdentChar(static_cast<unsigned char>(src[p + kVersionKw.size()])))) {
        info.found = true;
        info.lineStart = lineStart;
        info.lineEndWithNewline = lineEndWithNl;
        size_t q = p + kVersionKw.size();
        while (q < lineEnd && (src[q] == ' ' || src[q] == '\t')) {
          ++q;
        }
        int ver = 0;
        bool hasDigits = false;
        while (q < lineEnd && std::isdigit(static_cast<unsigned char>(src[q]))) {
          hasDigits = true;
          ver = ver * 10 + (src[q] - '0');
          ++q;
        }
        info.version = hasDigits ? ver : 0;
        while (q < lineEnd) {
          if (src[q] == '/' && q + 1 < lineEnd && (src[q + 1] == '/' || src[q + 1] == '*')) {
            break;
          }
          if (std::isalpha(static_cast<unsigned char>(src[q]))) {
            size_t tokEnd = q;
            while (tokEnd < lineEnd && isGlslIdentChar(static_cast<unsigned char>(src[tokEnd]))) {
              ++tokEnd;
            }
            if (src.substr(q, tokEnd - q) == "es") {
              info.isEs = true;
              break;
            }
            q = tokEnd;
            continue;
          }
          ++q;
        }
        return info;
      }
    }

    while (i < lineEnd) {
      if (inBlockComment) {
        const size_t closePos = src.find("*/", i);
        if (closePos == std::string_view::npos || closePos >= lineEnd) {
          i = lineEnd;
          break;
        }
        inBlockComment = false;
        i = closePos + 2;
      } else if (src[i] == '/' && i + 1 < lineEnd && src[i + 1] == '/') {
        break;
      } else if (src[i] == '/' && i + 1 < lineEnd && src[i + 1] == '*') {
        inBlockComment = true;
        i += 2;
      } else {
        ++i;
      }
    }

    pos = lineEndWithNl;
  }
  return info;
}

std::string adaptCustomGlslTo450(std::string_view src, bool isFragment) {
  src = stripUtf8BomSv(src);
  const GlslVersionDirective verInfo = findGlslVersionDirective(src);
  if (verInfo.found && !verInfo.isEs && verInfo.version >= 330) {
    return std::string(src);
  }
  std::string out = "#version 450 core\n";
  if (!isFragment) {
    out += "layout(location = 0) in vec3 a_pos;\n";
    out += "layout(location = 1) in vec4 a_color;\n";
    out += "layout(location = 2) in vec2 a_uv;\n";
    out += "uniform mat4 u_projView;\n";
    out += "out vec4 v_color;\n";
    out += "out vec2 v_uv;\n";
    out += "void main() {\n";
    out += "  v_color = a_color;\n";
    out += "  v_uv = a_uv;\n";
    out += "  gl_Position = u_projView * vec4(a_pos, 1.0);\n";
    out += "}\n";
    return out;
  }

  std::string body(src);
  if (verInfo.found) {
    body.erase(verInfo.lineStart, verInfo.lineEndWithNewline - verInfo.lineStart);
  }
  auto replaceAll = [&](std::string_view from, std::string_view to) {
    size_t pos = 0;
    while ((pos = body.find(from, pos)) != std::string::npos) {
      body.replace(pos, from.size(), to);
      pos += to.size();
    }
  };
  replaceAll("precision mediump float;", "");
  replaceAll("precision highp float;", "");
  replaceAll("precision lowp float;", "");
  replaceAll("varying ", "in ");
  replaceAll("texture2D(", "texture(");
  replaceAll("gl_FragColor", "iota_FragColor");

  if (body.find("iota_FragColor") != std::string::npos && !hasGlslDecl(body, false, "iota_FragColor")) {
    out += "out vec4 iota_FragColor;\n";
  }
  if (!hasGlslDecl(body, true, "v_uv") && !hasGlslDecl(body, true, "vTexCoord")) {
    out += "in vec2 v_uv;\n";
  }
  if (!hasGlslDecl(body, true, "v_color") && !hasGlslDecl(body, true, "vColor")) {
    out += "in vec4 v_color;\n";
  }
  out += body;
  return out;
}

}  // namespace

struct SceneRenderer::Impl {
  iota::rhi::IRenderDevice* device = nullptr;
  bool initialized = false;

  // Built-in shader programs
  iota::rhi::ShaderHandle shBuffer{};
  iota::rhi::ShaderHandle shFxLight{};
  iota::rhi::ShaderHandle shKawaseDown{};
  iota::rhi::ShaderHandle shKawaseUp{};
  iota::rhi::ShaderHandle shGaussianSep{};
  iota::rhi::ShaderHandle shRadialBlur{};
  iota::rhi::ShaderHandle shRgbSplit{};
  iota::rhi::ShaderHandle shMotionBlur{};
  iota::rhi::ShaderHandle shTemporalBlur{};
  iota::rhi::ShaderHandle shParticle{};
  iota::rhi::ShaderHandle shParticleInstanced{};
  iota::rhi::ShaderHandle shParticleForm{};
  iota::rhi::ShaderHandle shBarsGpu{};
  iota::rhi::ShaderHandle shShake{};
  iota::rhi::ShaderHandle shTwitch{};
  iota::rhi::ShaderHandle shBloomPrefilter{};
  iota::rhi::ShaderHandle shBloomDown{};
  iota::rhi::ShaderHandle shBloomUp{};
  iota::rhi::ShaderHandle shTonemap{};
  iota::rhi::ShaderHandle shFxaa{};
  iota::rhi::ShaderHandle shVideoYuv{};
  iota::rhi::ShaderHandle shShapeSdf{};
  iota::rhi::ShaderHandle shProgBlend{};
  iota::rhi::ShaderHandle shCubemapEquirect{};
  struct CachedCustomShader {
    iota::rhi::ShaderHandle handle{};
    std::string error;
    std::vector<ShaderParamSpec> params;
    bool usesFeedback = false;
  };
  struct ShaderFeedbackState {
    iota::rhi::RenderTargetHandle rt[2]{};
    int readIdx = 0;
    bool initialized = false;
  };
  std::unordered_map<std::string, CachedCustomShader> customShaders;
  std::unordered_map<int, ShaderFeedbackState> shaderFeedbackStates;
  std::unordered_map<uint64_t, std::vector<const iota::model::KeyframeTrack*>> scratchTracksByOwner;
  iota::model::PropertyBag scratchAnimCompProps;
  iota::model::PropertyBag scratchAnimComp0Props;
  iota::model::Element scratchAnimElem;
  iota::model::Element scratchAnimSoundKeysEl;

  // Cached asset textures
  iota::rhi::TextureHandle texWhite{};
  iota::rhi::TextureHandle texBlack{};
  static constexpr int kBarTexWidth = 2048;
  static constexpr int kBarTexRows = 64;
  std::array<iota::rhi::TextureHandle, 3> barHeightsTex{};
  int barTexRingIdx = 0;
  int barTexRowCursor = 0;
  static constexpr int kSpectrumTexWidth = 256;
  iota::rhi::TextureHandle spectrumTex{};
  std::array<float, 256> scratchSpectrumRow0{};
  std::array<float, 256> scratchSpectrumRow1{};
  std::unordered_map<std::string, iota::rhi::TextureHandle> internalTexCache;
  std::unordered_map<std::string, iota::rhi::TextureHandle> localTexCache;
  std::unordered_set<std::string> missingDiskPaths;

  FontAtlasCache fontCache;
  iota::dsp::MVarEvaluator mvarEval;
  iota::dsp::SoundKeysProcessor soundKeysProc;
  struct AnalyzerEvalCache {
    bool valid = false;
    bool pausedSettled = false;
    uint16_t stableFrames = 0;
    uint64_t trackRevision = 0;
    int sampleRate = 0;
    double queryTime = -1.0;
    float visOffsetMs = 0.0f;
    iota::dsp::SpectrumConfig cfg{};
    std::vector<float> prevSmoothedBars;
    float prevBeat = 0.0f;
  };
  struct PendingAnalyzerJob {
    size_t slot = 0;
    int reqSamples = 0;
    bool needsEval = true;
    iota::dsp::SpectrumConfig cfg{};
  };
  iota::core::ThreadPool workerPool;
  std::vector<iota::dsp::AudioAnalyzer> analyzers{1};
  std::vector<AnalyzerEvalCache> analyzerCaches{1};
  std::vector<PendingAnalyzerJob> scratchProviderJobs;
  std::vector<size_t> scratchActiveJobIndices;
  std::unordered_map<uint64_t, AudioProviderCachedCfg> audioProviderCfgCache;
  std::unordered_map<uint64_t, LayoutStaticConfig> layoutStaticCache;
  std::unordered_map<uint64_t, BarsStaticConfig> barsStaticCache;
  std::unordered_map<uint64_t, ParticleStaticConfig> particleStaticCache;
  std::unordered_map<int, ParticleSystem> particleSystems;
  std::unordered_map<int, ParticleFormCache> particleFormCaches;
  std::unordered_map<std::string, std::vector<uint8_t>> meshFileCache;
  std::unordered_map<int, std::vector<EmitterSamplePoint>> cachedEmitterSamples;

  struct MotionBlurPrevTransform {
    float centerX = 0.0f;
    float centerY = 0.0f;
    float width = 1.0f;
    float height = 1.0f;
    float angleRad = 0.0f;
  };
  struct TemporalBlurHistory {
    iota::rhi::RenderTargetHandle rt[2]{};
    int readIdx = 0;
    bool initialized = false;
  };
  std::unordered_map<int, MotionBlurPrevTransform> motionBlurPrevTransforms;
  std::unordered_map<int, TwitchPose> twitchPrevPoses;
  std::unordered_map<int, TemporalBlurHistory> temporalBlurHistories;
  std::unordered_set<int> prevActiveElementIds;

  struct VideoLayerState {
    std::unique_ptr<IVideoDecoder> decoder;
    std::string sourceSpec;
    std::filesystem::path basePathSnapshot;
    const void* localAssetId = nullptr;
    bool openAttempted = false;
    bool offline = false;

    iota::rhi::TextureHandle texY{};
    iota::rhi::TextureHandle texU{};
    iota::rhi::TextureHandle texV{};
    iota::rhi::TextureHandle texA{};
    iota::rhi::TextureHandle texRgba{};
    uint64_t uploadedFrameSerial = 0;

    int frameWidth = 0;
    int frameHeight = 0;
    VideoColorSpace frameColorSpace = VideoColorSpace::Bt709;
    bool frameFullRange = false;
    bool frameHasAlpha = false;
    bool frameIsRgba = false;
    VideoLayerStatus status{};

    void releaseTextures(iota::rhi::IRenderDevice* dev) noexcept {
      if (!dev) return;
      for (auto* t : {&texY, &texU, &texV, &texA, &texRgba}) {
        if (*t) {
          dev->destroyTexture(*t);
          *t = {};
        }
      }
      uploadedFrameSerial = 0;
    }

    void resetSource(iota::rhi::IRenderDevice* dev) noexcept {
      if (decoder) decoder->close();
      releaseTextures(dev);
      localAssetId = nullptr;
      openAttempted = false;
      offline = false;
      frameWidth = 0;
      frameHeight = 0;
      status = {};
    }
  };
  std::filesystem::path projectBasePath;
  std::unordered_map<int, VideoLayerState> videoStates;

  // Render targets
  std::vector<iota::rhi::RenderTargetHandle> compTargets;
  std::vector<iota::rhi::CubemapTargetHandle> compCubemaps;
  std::vector<uint64_t> compCubemapLastRenderFrame;
  uint64_t renderFrameCounter = 0;
  iota::rhi::CubemapTargetHandle dummyCubemap{};
  int activeCubemapFace = -1;  // Index matches Composition index [0..N-1]
  iota::rhi::RenderTargetHandle finalRt{};
  iota::rhi::RenderTargetHandle tonemapRt{};
  std::array<iota::rhi::RenderTargetHandle, 6> blurDownRts{};
  std::array<iota::rhi::RenderTargetHandle, 5> blurUpRts{};
  std::array<iota::rhi::RenderTargetHandle, 6> bloomDownRts{};
  std::array<iota::rhi::RenderTargetHandle, 5> bloomUpRts{};
  iota::rhi::RenderTargetHandle blurFullA{};
  iota::rhi::RenderTargetHandle blurFullB{};
  iota::rhi::RenderTargetHandle canvasSnapshotRt{};
  iota::rhi::RenderTargetHandle maskScratchRt{};
  iota::rhi::RenderTargetHandle layerFxRt{};
  iota::rhi::RenderTargetHandle trackMatteRt{};
  double currentCompLocalTime = 0.0;
  iota::model::Element scratchMatteElem;
  iota::model::Element scratchParentElem;
  iota::rhi::RenderTargetHandle emitterSampleRt{};
  iota::rhi::RenderTargetHandle activeFinalRt{};
  iota::rhi::PixelFormat workingFormat = iota::rhi::PixelFormat::Rgba8;

  // Reusable CPU geometry / PCM scratch buffers
  std::vector<iota::rhi::VertexPosColUv> scratchVerts;
  std::vector<uint32_t> scratchIndices;
  std::vector<iota::rhi::QuadInstance> scratchInstances;
  std::vector<float> scratchPcm;
  std::vector<float> scratchLayerBars;
  std::vector<float> scratchHeightsPx;
  std::vector<float> scratchInterpHeights;
  std::vector<ShapePoint> scratchShape;
  std::vector<CachedCircleUnit> circleUnitCache;
  std::vector<uint8_t> emitterSampleRgba;
  std::vector<EmitterSamplePoint> scratchEmitterSamples;
  int width = 0;
  int height = 0;

  bool createBuiltinShaders(std::string* outError) {
    shBuffer = device->createShader(shaders::kBufferVert, shaders::kBufferFrag, outError);
    if (!shBuffer) return false;
    shFxLight = device->createShader(shaders::kBufferVert, shaders::kBufferFxLightFrag, outError);
    if (!shFxLight) return false;
    shKawaseDown = device->createShader(shaders::kBlurFullscreenVert, shaders::kKawaseDownFrag, outError);
    if (!shKawaseDown) return false;
    shKawaseUp = device->createShader(shaders::kBlurFullscreenVert, shaders::kKawaseUpFrag, outError);
    if (!shKawaseUp) return false;
    shGaussianSep = device->createShader(shaders::kBlurFullscreenVert, shaders::kGaussianSepFrag, outError);
    if (!shGaussianSep) return false;
    shRadialBlur = device->createShader(shaders::kBlurFullscreenVert, shaders::kRadialBlurFrag, outError);
    if (!shRadialBlur) return false;
    shRgbSplit = device->createShader(shaders::kBufferVert, shaders::kRgbSplitFrag, outError);
    if (!shRgbSplit) return false;
    shMotionBlur = device->createShader(shaders::kBufferVert, shaders::kMotionBlurFrag, outError);
    if (!shMotionBlur) return false;
    shTemporalBlur = device->createShader(shaders::kBlurFullscreenVert, shaders::kTemporalBlurFrag, outError);
    if (!shTemporalBlur) return false;
    shParticle = device->createShader(shaders::kParticleVert, shaders::kParticleFrag, outError);
    if (!shParticle) return false;
    shParticleInstanced = device->createShader(shaders::kParticleInstancedVert, shaders::kParticleFrag, outError);
    if (!shParticleInstanced) return false;
    shParticleForm = device->createShader(shaders::kParticleFormVert, shaders::kParticleFrag, outError);
    if (!shParticleForm) return false;
    shBarsGpu = device->createShader(shaders::kBarsGpuVert, shaders::kBufferFrag, outError);
    if (!shBarsGpu) return false;
    shShake = device->createShader(shaders::kBufferVert, shaders::kShakeFrag, outError);
    if (!shShake) return false;
    shTwitch = device->createShader(shaders::kBufferVert, shaders::kTwitchFrag, outError);
    if (!shTwitch) return false;
    shBloomPrefilter = device->createShader(shaders::kBlurFullscreenVert, shaders::kBloomPrefilterFrag, outError);
    if (!shBloomPrefilter) return false;
    shBloomDown = device->createShader(shaders::kBlurFullscreenVert, shaders::kBloomDownFrag, outError);
    if (!shBloomDown) return false;
    shBloomUp = device->createShader(shaders::kBlurFullscreenVert, shaders::kBloomUpFrag, outError);
    if (!shBloomUp) return false;
    shTonemap = device->createShader(shaders::kBlurFullscreenVert, shaders::kTonemapFrag, outError);
    if (!shTonemap) return false;
    shFxaa = device->createShader(shaders::kBlurFullscreenVert, shaders::kFxaaFrag, outError);
    if (!shFxaa) return false;
    shVideoYuv = device->createShader(shaders::kBufferVert, shaders::kVideoYuvFrag, outError);
    if (!shVideoYuv) return false;
    shShapeSdf = device->createShader(shaders::kBufferVert, shaders::kShapeSdfFrag, outError);
    if (!shShapeSdf) return false;
    shProgBlend = device->createShader(shaders::kBlurFullscreenVert, shaders::kProgBlendFrag, outError);
    if (!shProgBlend) return false;
    shCubemapEquirect = device->createShader(shaders::kBlurFullscreenVert, shaders::kCubemapEquirectPreviewFrag, outError);
    if (!shCubemapEquirect) return false;

    for (auto sh : {shBuffer, shFxLight, shRgbSplit, shMotionBlur, shParticle, shParticleInstanced, shParticleForm, shBarsGpu, shShake, shTwitch, shVideoYuv, shShapeSdf}) {
      device->setUniformFloat(sh, "u_hdrGain", 1.0f);
    }
    return true;
  }

  iota::rhi::TextureHandle getInternalTexture(std::string_view uri) {
    if (uri.empty()) {
      uri = "internalres:placeholderart5";
    }
    std::string key(uri);
    auto it = internalTexCache.find(key);
    if (it != internalTexCache.end()) {
      return it->second;
    }

    auto img = iota::core::generateInternalResource(uri);
    if (!img) {
      img = iota::core::generateInternalResource("internalres:placeholderart5");
    }
    iota::rhi::TextureHandle h{};
    if (img && !img->pixels.empty()) {
      iota::rhi::TextureDesc td;
      td.width = img->width;
      td.height = img->height;
      td.rgbaPixels = img->pixels.data();
      td.filter = iota::rhi::TextureFilter::Linear;
      td.wrap = iota::rhi::TextureWrap::ClampToEdge;
      h = device->createTexture2D(td);
    }
    if (!h) h = texWhite;
    internalTexCache.emplace(std::move(key), h);
    return h;
  }

  struct ResolvedTexture {
    iota::rhi::TextureHandle tex{};
    int texW = 1;
    int texH = 1;
    bool isFbo = false;
  };

  ResolvedTexture resolveTextureUri(const iota::model::Project& project, std::string_view uri) {
    ResolvedTexture out;
    if (uri.empty()) {
      out.tex = getInternalTexture("internalres:placeholderart5");
      device->textureSize(out.tex, out.texW, out.texH);
      return out;
    }

    if (iota::model::parseCompIdUri(uri).has_value() || parseCompositionRef(uri).has_value()) {
      const int idx = iota::model::resolveCompositionRefIndex(project, uri);
      if (idx >= 0 && idx < static_cast<int>(compTargets.size()) && compTargets[static_cast<size_t>(idx)]) {
        out.tex = device->renderTargetColorTexture(compTargets[static_cast<size_t>(idx)]);
        device->textureSize(out.tex, out.texW, out.texH);
        out.isFbo = true;
        return out;
      }
      out.tex = texBlack;
      device->textureSize(out.tex, out.texW, out.texH);
      return out;
    }

    if (uri.rfind("local:", 0) == 0) {
      const std::string assetName(uri.substr(6));
      auto cached = localTexCache.find(assetName);
      if (cached != localTexCache.end()) {
        out.tex = cached->second;
        device->textureSize(out.tex, out.texW, out.texH);
        return out;
      }
      auto mapIt = project.localAssets.find(assetName);
      if (mapIt != project.localAssets.end() && !mapIt->second.empty()) {
        int iw = 0, ih = 0, ch = 0;
        uint8_t* decoded = stbi_load_from_memory(mapIt->second.data(),
                                                 static_cast<int>(mapIt->second.size()),
                                                 &iw, &ih, &ch, 4);
        if (decoded != nullptr && iw > 0 && ih > 0) {
          iota::rhi::TextureDesc td;
          td.width = iw;
          td.height = ih;
          td.rgbaPixels = decoded;
          td.filter = iota::rhi::TextureFilter::Linear;
          td.wrap = iota::rhi::TextureWrap::ClampToEdge;
          iota::rhi::TextureHandle th = device->createTexture2D(td);
          stbi_image_free(decoded);
          if (th) {
            localTexCache.emplace(assetName, th);
            out.tex = th;
            out.texW = iw;
            out.texH = ih;
            return out;
          }
        } else if (decoded) {
          stbi_image_free(decoded);
        }
      }
    }

    if (uri.rfind("internalres:", 0) == 0) {
      out.tex = getInternalTexture(uri);
      device->textureSize(out.tex, out.texW, out.texH);
      return out;
    }

    // Desktop fallback: allow direct filesystem image path (wide Unicode-safe via pathFromUtf8)
    std::string key(uri);
    if (auto cached = localTexCache.find(key); cached != localTexCache.end()) {
      out.tex = cached->second;
      device->textureSize(out.tex, out.texW, out.texH);
      return out;
    }
    if (missingDiskPaths.find(key) == missingDiskPaths.end()) {
      const std::filesystem::path diskPath = iota::core::pathFromUtf8(uri);
      if (iota::core::pathExistsNoThrow(diskPath)) {
        std::vector<uint8_t> imgBytes;
        {
          std::ifstream f(diskPath, std::ios::binary | std::ios::ate);
          if (f.is_open()) {
            const auto sz = f.tellg();
            if (sz > 0 &&
                static_cast<uint64_t>(sz) <= static_cast<uint64_t>(std::numeric_limits<int>::max())) {
              imgBytes.resize(static_cast<size_t>(sz));
              f.seekg(0, std::ios::beg);
              if (!f.read(reinterpret_cast<char*>(imgBytes.data()), sz)) {
                imgBytes.clear();
              }
            }
          }
        }
        if (!imgBytes.empty()) {
          int iw = 0, ih = 0, ch = 0;
          uint8_t* decoded = stbi_load_from_memory(imgBytes.data(),
                                                   static_cast<int>(imgBytes.size()),
                                                   &iw,
                                                   &ih,
                                                   &ch,
                                                   4);
          if (decoded && iw > 0 && ih > 0) {
            iota::rhi::TextureDesc td;
            td.width = iw;
            td.height = ih;
            td.rgbaPixels = decoded;
            iota::rhi::TextureHandle th = device->createTexture2D(td);
            stbi_image_free(decoded);
            if (th) {
              localTexCache.emplace(std::move(key), th);
              out.tex = th;
              out.texW = iw;
              out.texH = ih;
              return out;
            }
          } else if (decoded) {
            stbi_image_free(decoded);
          }
        }
      } else {
        missingDiskPaths.insert(std::move(key));
      }
    }

    out.tex = getInternalTexture("internalres:placeholderart5");
    device->textureSize(out.tex, out.texW, out.texH);
    return out;
  }

  void ensureRenderTargets(int compCount, int w, int h, iota::rhi::PixelFormat desiredFormat) {
    const int newW = std::max(16, w);
    const int newH = std::max(16, h);
    const bool formatChanged = (desiredFormat != workingFormat);
    if (formatChanged) {
      for (auto rt : compTargets) device->destroyRenderTarget(rt);
      compTargets.clear();
      for (auto cm : compCubemaps) {
        if (cm) device->destroyCubemapRenderTarget(cm);
      }
      compCubemaps.clear();
      compCubemapLastRenderFrame.clear();
      for (auto* rt : {&blurFullA, &blurFullB, &canvasSnapshotRt, &maskScratchRt, &layerFxRt, &trackMatteRt}) {
        if (*rt) {
          device->destroyRenderTarget(*rt);
          *rt = {};
        }
      }
      for (auto& rt : blurDownRts) {
        if (rt) {
          device->destroyRenderTarget(rt);
          rt = {};
        }
      }
      for (auto& rt : blurUpRts) {
        if (rt) {
          device->destroyRenderTarget(rt);
          rt = {};
        }
      }
      for (auto& [id, hist] : temporalBlurHistories) {
        for (int k = 0; k < 2; ++k) {
          if (hist.rt[k]) {
            device->destroyRenderTarget(hist.rt[k]);
            hist.rt[k] = {};
          }
        }
        hist.initialized = false;
      }
      workingFormat = desiredFormat;
    }

    const bool sizeChanged = (newW != width || newH != height);
    width = newW;
    height = newH;

    while (static_cast<int>(compTargets.size()) < compCount) {
      compTargets.push_back(device->createRenderTarget(width, height, iota::rhi::TextureFilter::Linear, workingFormat));
    }
    while (static_cast<int>(compTargets.size()) > compCount) {
      device->destroyRenderTarget(compTargets.back());
      compTargets.pop_back();
    }
    for (auto rt : compTargets) {
      device->resizeRenderTarget(rt, width, height);
    }

    auto ensureRt = [&](iota::rhi::RenderTargetHandle& rt, int rw, int rh, iota::rhi::PixelFormat fmt) {
      if (!rt) {
        rt = device->createRenderTarget(rw, rh, iota::rhi::TextureFilter::Linear, fmt);
      } else {
        device->resizeRenderTarget(rt, rw, rh);
      }
    };

    ensureRt(finalRt, width, height, iota::rhi::PixelFormat::Rgba8);
    ensureRt(tonemapRt, width, height, iota::rhi::PixelFormat::Rgba8);
    ensureRt(blurFullA, width, height, workingFormat);
    ensureRt(blurFullB, width, height, workingFormat);
    ensureRt(canvasSnapshotRt, width, height, workingFormat);
    if (maskScratchRt) {
      ensureRt(maskScratchRt, width, height, workingFormat);
    }
    if (layerFxRt) {
      ensureRt(layerFxRt, width, height, workingFormat);
    }
    if (trackMatteRt) {
      ensureRt(trackMatteRt, width, height, workingFormat);
    }
    if (!emitterSampleRt) {
      emitterSampleRt = device->createRenderTarget(64, 64, iota::rhi::TextureFilter::Linear, iota::rhi::PixelFormat::Rgba8);
    }

    if (sizeChanged && !formatChanged) {
      for (auto& [id, hist] : temporalBlurHistories) {
        for (int k = 0; k < 2; ++k) {
          if (hist.rt[k]) {
            device->resizeRenderTarget(hist.rt[k], width, height);
          }
        }
        hist.initialized = false;
      }
    }
  }

  void ensurePyramidTargets(std::array<iota::rhi::RenderTargetHandle, 6>& downRts,
                            std::array<iota::rhi::RenderTargetHandle, 5>& upRts,
                            iota::rhi::PixelFormat fmt) {
    int pw = width;
    int ph = height;
    for (size_t i = 0; i < downRts.size(); ++i) {
      pw = std::max(2, pw / 2);
      ph = std::max(2, ph / 2);
      if (!downRts[i]) {
        downRts[i] = device->createRenderTarget(pw, ph, iota::rhi::TextureFilter::Linear, fmt);
      } else {
        device->resizeRenderTarget(downRts[i], pw, ph);
      }
      if (i < upRts.size()) {
        if (!upRts[i]) {
          upRts[i] = device->createRenderTarget(pw, ph, iota::rhi::TextureFilter::Linear, fmt);
        } else {
          device->resizeRenderTarget(upRts[i], pw, ph);
        }
      }
    }
  }

  void rebuildTrackIndex(const iota::model::Project& project) {
    for (auto& [k, vec] : scratchTracksByOwner) {
      vec.clear();
    }
    if (project.desktopTracks.empty()) {
      return;
    }
    for (const auto& tr : project.desktopTracks) {
      if (tr.keyframes.empty()) continue;
      scratchTracksByOwner[makeOwnerTrackKey(tr.compositionIndex, tr.elementIndex)].push_back(&tr);
    }
  }

  const iota::model::PropertyBag& resolveAnimatedProps(
      int compIdx,
      int elemIdx,
      const iota::model::PropertyBag& baseProps,
      double timeSec,
      iota::model::PropertyBag& scratch) const {
    if (scratchTracksByOwner.empty()) {
      return baseProps;
    }
    const auto it = scratchTracksByOwner.find(makeOwnerTrackKey(compIdx, elemIdx));
    if (it == scratchTracksByOwner.end() || it->second.empty()) {
      return baseProps;
    }
    scratch = baseProps;
    for (const auto* tr : it->second) {
      const auto val = iota::model::evaluateKeyframeTrack(*tr, timeSec);
      iota::model::applyKeyframeValueToPropertyBag(scratch, tr->propertyPath, val);
    }
    return scratch;
  }

  const iota::model::Element& resolveAnimatedElement(
      int compIdx,
      int elemIdx,
      const iota::model::Element& baseEl,
      double timeSec,
      iota::model::Element& scratch) const {
    if (scratchTracksByOwner.empty()) {
      return baseEl;
    }
    const auto it = scratchTracksByOwner.find(makeOwnerTrackKey(compIdx, elemIdx));
    if (it == scratchTracksByOwner.end() || it->second.empty()) {
      return baseEl;
    }
    scratch = baseEl;
    for (const auto* tr : it->second) {
      const auto val = iota::model::evaluateKeyframeTrack(*tr, timeSec);
      if (!iota::model::applyKeyframeValueToPropertyBag(scratch.props, tr->propertyPath, val) &&
          baseEl.type == iota::model::ElementType::CustomShader &&
          tr->propertyPath.find('.') == std::string::npos) {
        auto& seeded = scratch.props.getOrAdd(tr->propertyPath);
        switch (tr->valueType) {
          case iota::model::KeyframeValueType::Int: seeded.typeTag = "i"; break;
          case iota::model::KeyframeValueType::Vec2: seeded.typeTag = "f2"; break;
          case iota::model::KeyframeValueType::ColorRgba: seeded.typeTag = "crgba"; break;
          case iota::model::KeyframeValueType::ColorHsla: seeded.typeTag = "chsla4f"; break;
          case iota::model::KeyframeValueType::Bool: seeded.typeTag = "b"; break;
          case iota::model::KeyframeValueType::String: seeded.typeTag = "txt"; break;
          case iota::model::KeyframeValueType::Float:
          default:
            seeded.typeTag = "f";
            break;
        }
        iota::model::applyKeyframeValueToPropertyBag(scratch.props, tr->propertyPath, val);
      }
    }
    return scratch;
  }

  std::vector<int> computeCompositionOrder(const iota::model::Project& project,
                                           int rootCompIdx,
                                           double queryTimeSec = 0.0,
                                           double trackDurationSec = 0.0,
                                           bool* outCycleDetected = nullptr) const {
    const int n = static_cast<int>(project.compositions.size());
    if (outCycleDetected) *outCycleDetected = false;
    if (n <= 0) {
      return {};
    }
    const int safeRoot = std::clamp(rootCompIdx, 0, n - 1);
    std::vector<std::vector<int>> deps(static_cast<size_t>(n));
    iota::model::PropertyBag tmpCompProps;
    iota::model::Element tmpEl;
    for (int ci = 0; ci < n; ++ci) {
      const auto& comp = project.compositions[static_cast<size_t>(ci)];
      const auto& compProps = resolveAnimatedProps(ci, -1, comp.props, queryTimeSec, tmpCompProps);
      const double compStart = std::max(0.0, static_cast<double>(getFloatCI(compProps, "startOffsetSec", 0.0f)));
      const double compDurProp = static_cast<double>(getFloatCI(compProps, "durationSec", 0.0f));
      const double compDur = (compDurProp > 0.001)
                                 ? compDurProp
                                 : std::max(0.0, trackDurationSec - compStart);
      const double compLocalTime = queryTimeSec - compStart;

      for (int ei = 0; ei < static_cast<int>(comp.elements.size()); ++ei) {
        const auto& baseEl = comp.elements[static_cast<size_t>(ei)];
        const auto& el = resolveAnimatedElement(ci, ei, baseEl, compLocalTime, tmpEl);
        if (!getBoolCI(el.props, "visible", true)) {
          continue;
        }
        float tmpFade = 1.0f;
        if (!evalElementTimelineState(el, compLocalTime, compDur, tmpFade) || tmpFade <= 0.001f) {
          continue;
        }
        if (el.type == iota::model::ElementType::BlurEffect) {
          const int srcIdx = getIntCI(el.props, "sourceCompositionIndex", 1);
          if (srcIdx > 0 && srcIdx < n) {
            if (srcIdx == ci) {
              if (outCycleDetected) *outCycleDetected = true;
            } else {
              deps[static_cast<size_t>(ci)].push_back(srcIdx);
            }
          }
        }
        for (const char* propName : {"customImage", "MaskImage", "targetImage", "TargetImage1", "TargetImage2", "TargetImage3", "emitterLayer", "sourceMapImage"}) {
          const auto val = getStringCI(el.props, propName);
          if (val.empty() || asciiEqualsIgnoreCase(val, "composition:0")) {
            continue;
          }
          const int refIdx = iota::model::resolveCompositionRefIndex(project, val);
          if (refIdx >= 0 && refIdx < n) {
            if (refIdx == ci) {
              if (outCycleDetected) *outCycleDetected = true;
            } else {
              deps[static_cast<size_t>(ci)].push_back(refIdx);
            }
          }
        }
      }
    }

    std::vector<int> state(static_cast<size_t>(n), 0);  // 0=unvisited, 1=visiting, 2=done
    std::vector<int> order;
    auto dfs = [&](auto& self, int node) -> void {
      state[static_cast<size_t>(node)] = 1;
      for (int dep : deps[static_cast<size_t>(node)]) {
        if (state[static_cast<size_t>(dep)] == 0) {
          self(self, dep);
        } else if (state[static_cast<size_t>(dep)] == 1) {
          if (outCycleDetected) *outCycleDetected = true;
        }
      }
      state[static_cast<size_t>(node)] = 2;
      order.push_back(node);
    };

    dfs(dfs, safeRoot);
    return order;
  }

  float evalElementHdrGain(const iota::model::Element& el,
                           const iota::dsp::MVarEvalContext& mctx) {
    const float baseGain = std::max(0.0f, getFloatCI(el.props, "hdrIntensity", 1.0f));
    float reactiveGain = 0.0f;
    if (el.props.contains("measureHdrIntensity")) {
      reactiveGain = std::max(0.0f, mvarEval.evaluateScalar(
          iota::dsp::MVarEvaluator::makeKey(el.runtimeId(), "measureHdrIntensity"),
          el.props.getMVar("measureHdrIntensity"),
          mctx));
    }
    return std::clamp(baseGain + reactiveGain, 0.0f, 32.0f);
  }

  void drawQuadWithBufferShader(iota::rhi::TextureHandle tex,
                                const glm::mat4& projView,
                                iota::core::RectF rect,
                                uint32_t abgr,
                                iota::core::BlendMode blend,
                                bool flipY,
                                RenderFrameStats* stats,
                                float hdrGain = 1.0f) {
    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, abgr, flipY, scratchVerts, scratchIndices);

    device->setBlendMode(blend);
    device->useShader(shBuffer);
    device->setUniformMat4(shBuffer, "u_projView", projView);
    device->bindTexture(0, tex);
    device->setUniformInt(shBuffer, "u_texture", 0);
    device->setUniformFloat(shBuffer, "u_hdrGain", hdrGain);
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  iota::rhi::TextureHandle runBloomPipeline(iota::rhi::TextureHandle comp0Tex,
                                            float exposure,
                                            float threshold,
                                            float softKnee,
                                            float scatter,
                                            float anamorphic,
                                            RenderFrameStats* stats) {
    ensurePyramidTargets(bloomDownRts, bloomUpRts, iota::rhi::PixelFormat::R11G11B10F);

    // Pass 0: Prefilter from full-res comp0Tex -> bloomDownRts[0] (1/2 res)
    {
      int dstW = 2, dstH = 2;
      device->renderTargetSize(bloomDownRts[0], dstW, dstH);
      device->bindRenderTarget(bloomDownRts[0], dstW, dstH);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shBloomPrefilter);
      device->bindTexture(0, comp0Tex);
      device->setUniformInt(shBloomPrefilter, "u_texture", 0);
      device->setUniformVec2(shBloomPrefilter,
                             "u_texelSize",
                             1.0f / static_cast<float>(std::max(1, width)),
                             1.0f / static_cast<float>(std::max(1, height)));
      device->setUniformFloat(shBloomPrefilter, "u_exposure", exposure);
      device->setUniformFloat(shBloomPrefilter, "u_threshold", threshold);
      device->setUniformFloat(shBloomPrefilter, "u_softKnee", softKnee);
      device->setUniformFloat(shBloomPrefilter, "u_anamorphic", anamorphic);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
    }

    // Passes 1..5: Progressive Jimenez 13-tap downsample bloomDownRts[i-1] -> bloomDownRts[i]
    for (size_t i = 1; i < bloomDownRts.size(); ++i) {
      int srcW = 2, srcH = 2;
      int dstW = 2, dstH = 2;
      device->renderTargetSize(bloomDownRts[i - 1], srcW, srcH);
      device->renderTargetSize(bloomDownRts[i], dstW, dstH);
      device->bindRenderTarget(bloomDownRts[i], dstW, dstH);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shBloomDown);
      device->bindTexture(0, device->renderTargetColorTexture(bloomDownRts[i - 1]));
      device->setUniformInt(shBloomDown, "u_texture", 0);
      device->setUniformVec2(shBloomDown,
                             "u_texelSize",
                             1.0f / static_cast<float>(std::max(1, srcW)),
                             1.0f / static_cast<float>(std::max(1, srcH)));
      device->setUniformFloat(shBloomDown, "u_anamorphic", anamorphic);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
    }

    // Upsample pyramid: i = 4 down to 0
    for (int i = static_cast<int>(bloomUpRts.size()) - 1; i >= 0; --i) {
      const auto coarseRt =
          (i == static_cast<int>(bloomUpRts.size()) - 1) ? bloomDownRts[5] : bloomUpRts[static_cast<size_t>(i + 1)];
      int coarseW = 2, coarseH = 2;
      int dstW = 2, dstH = 2;
      device->renderTargetSize(coarseRt, coarseW, coarseH);
      device->renderTargetSize(bloomUpRts[static_cast<size_t>(i)], dstW, dstH);
      device->bindRenderTarget(bloomUpRts[static_cast<size_t>(i)], dstW, dstH);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shBloomUp);
      device->bindTexture(0, device->renderTargetColorTexture(coarseRt));
      device->setUniformInt(shBloomUp, "u_coarseTex", 0);
      device->bindTexture(1, device->renderTargetColorTexture(bloomDownRts[static_cast<size_t>(i)]));
      device->setUniformInt(shBloomUp, "u_fineTex", 1);
      device->setUniformVec2(shBloomUp,
                             "u_texelSize",
                             1.0f / static_cast<float>(std::max(1, coarseW)),
                             1.0f / static_cast<float>(std::max(1, coarseH)));
      device->setUniformFloat(shBloomUp, "u_scatter", scatter);
      device->setUniformFloat(shBloomUp, "u_anamorphic", anamorphic);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
    }

    return device->renderTargetColorTexture(bloomUpRts[0]);
  }

  static float wrapAngleDiffPi(float d) noexcept {
    while (d > kPi) d -= kTwoPi;
    while (d < -kPi) d += kTwoPi;
    return d;
  }

  iota::rhi::TextureHandle captureCanvasSnapshot(iota::rhi::RenderTargetHandle currentTargetRt,
                                                 RenderFrameStats* stats) {
    const iota::rhi::TextureHandle curTex = device->renderTargetColorTexture(currentTargetRt);
    int rw = 0, rh = 0;
    if (!canvasSnapshotRt || !device->renderTargetSize(canvasSnapshotRt, rw, rh) || rw != width || rh != height) {
      if (!canvasSnapshotRt) {
        canvasSnapshotRt = device->createRenderTarget(
            std::max(16, width), std::max(16, height), iota::rhi::TextureFilter::Linear, workingFormat);
      } else {
        device->resizeRenderTarget(canvasSnapshotRt, std::max(16, width), std::max(16, height));
      }
    }
    device->bindRenderTarget(canvasSnapshotRt, width, height);
    drawQuadWithBufferShader(curTex,
                             makeOrthoProjView(width, height),
                             {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                             0xFFFFFFFFu,
                             iota::core::BlendMode::Opaque,
                             true,
                             stats);
    return device->renderTargetColorTexture(canvasSnapshotRt);
  }

  std::pair<iota::rhi::TextureHandle, bool> runBlurPipeline(iota::rhi::TextureHandle srcTex,
                                                            bool srcIsFbo,
                                                            std::string_view blurType,
                                                            float radiusPx,
                                                            float angleDeg,
                                                            iota::core::Vec2 centerUv,
                                                            RenderFrameStats* stats) {
    if (!srcTex || radiusPx < 0.05f) {
      return {srcTex, srcIsFbo};
    }

    iota::rhi::TextureHandle workSrc = srcTex;
    bool workIsInFullB = false;
    if (!srcIsFbo) {
      device->bindRenderTarget(blurFullB, width, height);
      drawQuadWithBufferShader(srcTex,
                               makeOrthoProjView(width, height),
                               {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                               0xFFFFFFFFu,
                               iota::core::BlendMode::Opaque,
                               false,
                               stats);
      workSrc = device->renderTargetColorTexture(blurFullB);
      workIsInFullB = true;
    }

    auto runSepPass = [&](iota::rhi::RenderTargetHandle dstRt,
                          iota::rhi::TextureHandle inTex,
                          float stepX,
                          float stepY,
                          float rPx,
                          int halfTaps) {
      int dstW = 2, dstH = 2;
      device->renderTargetSize(dstRt, dstW, dstH);
      device->bindRenderTarget(dstRt, dstW, dstH);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shGaussianSep);
      device->bindTexture(0, inTex);
      device->setUniformInt(shGaussianSep, "u_texture", 0);
      device->setUniformVec2(shGaussianSep, "u_stepUv", stepX, stepY);
      device->setUniformFloat(shGaussianSep, "u_radiusPx", rPx);
      device->setUniformInt(shGaussianSep, "u_halfTaps", halfTaps);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
    };

    auto runKawaseDown = [&](iota::rhi::RenderTargetHandle dstRt,
                             iota::rhi::TextureHandle inTex,
                             float offset) {
      int dstW = 2, dstH = 2;
      device->renderTargetSize(dstRt, dstW, dstH);
      device->bindRenderTarget(dstRt, dstW, dstH);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shKawaseDown);
      device->bindTexture(0, inTex);
      device->setUniformInt(shKawaseDown, "u_texture", 0);
      device->setUniformVec2(shKawaseDown, "u_halfPixel",
                             0.5f / static_cast<float>(std::max(1, dstW)),
                             0.5f / static_cast<float>(std::max(1, dstH)));
      device->setUniformFloat(shKawaseDown, "u_offset", offset);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
    };

    auto runKawaseUp = [&](iota::rhi::RenderTargetHandle dstRt,
                           iota::rhi::TextureHandle coarseTex,
                           iota::rhi::TextureHandle fineTex,
                           float offset,
                           float blend) {
      int dstW = 2, dstH = 2;
      device->renderTargetSize(dstRt, dstW, dstH);
      device->bindRenderTarget(dstRt, dstW, dstH);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shKawaseUp);
      device->bindTexture(0, coarseTex);
      device->setUniformInt(shKawaseUp, "u_texture", 0);
      device->bindTexture(1, fineTex);
      device->setUniformInt(shKawaseUp, "u_fineTexture", 1);
      device->setUniformVec2(shKawaseUp, "u_halfPixel",
                             0.5f / static_cast<float>(std::max(1, dstW)),
                             0.5f / static_cast<float>(std::max(1, dstH)));
      device->setUniformFloat(shKawaseUp, "u_offset", offset);
      device->setUniformFloat(shKawaseUp, "u_blend", blend);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
    };

    if (asciiEqualsIgnoreCase(blurType, "Gaussian")) {
      if (radiusPx <= 18.0f) {
        const int taps = std::clamp(static_cast<int>(std::ceil(radiusPx)), 2, 18);
        const auto rtH = workIsInFullB ? blurFullA : blurFullB;
        const auto rtV = workIsInFullB ? blurFullB : blurFullA;
        runSepPass(rtH, workSrc, 1.0f / static_cast<float>(width), 0.0f, radiusPx, taps);
        runSepPass(rtV, device->renderTargetColorTexture(rtH), 0.0f, 1.0f / static_cast<float>(height), radiusPx, taps);
        return {device->renderTargetColorTexture(rtV), true};
      }

      ensurePyramidTargets(blurDownRts, blurUpRts, workingFormat);
      const int dsLevels = (radiusPx > 48.0f) ? 2 : 1;
      iota::rhi::TextureHandle cur = workSrc;
      for (int i = 0; i < dsLevels; ++i) {
        runKawaseDown(blurDownRts[static_cast<size_t>(i)], cur, 1.0f);
        cur = device->renderTargetColorTexture(blurDownRts[static_cast<size_t>(i)]);
      }
      const size_t k = static_cast<size_t>(dsLevels - 1);
      int subW = 2, subH = 2;
      device->renderTargetSize(blurDownRts[k], subW, subH);
      const float scaledR = radiusPx / static_cast<float>(1 << dsLevels);
      const int taps = std::clamp(static_cast<int>(std::ceil(scaledR)), 3, 18);
      runSepPass(blurUpRts[k], device->renderTargetColorTexture(blurDownRts[k]),
                 1.0f / static_cast<float>(std::max(1, subW)), 0.0f, scaledR, taps);
      runSepPass(blurDownRts[k], device->renderTargetColorTexture(blurUpRts[k]),
                 0.0f, 1.0f / static_cast<float>(std::max(1, subH)), scaledR, taps);
      if (dsLevels == 2) {
        runKawaseUp(blurUpRts[0], device->renderTargetColorTexture(blurDownRts[1]),
                    device->renderTargetColorTexture(blurDownRts[1]), 1.0f, 1.0f);
        runKawaseUp(blurFullA, device->renderTargetColorTexture(blurUpRts[0]),
                    device->renderTargetColorTexture(blurUpRts[0]), 1.0f, 1.0f);
      } else {
        runKawaseUp(blurFullA, device->renderTargetColorTexture(blurDownRts[0]),
                    device->renderTargetColorTexture(blurDownRts[0]), 1.0f, 1.0f);
      }
      return {device->renderTargetColorTexture(blurFullA), true};
    }

    if (asciiEqualsIgnoreCase(blurType, "Directional")) {
      const float rad = angleDeg * kPi / 180.0f;
      const float stepX = std::cos(rad) / static_cast<float>(width);
      const float stepY = std::sin(rad) / static_cast<float>(height);
      const int taps = std::clamp(static_cast<int>(std::ceil(radiusPx)), 4, 28);
      runSepPass(blurFullA, workSrc, stepX, stepY, radiusPx, taps);
      return {device->renderTargetColorTexture(blurFullA), true};
    }

    if (asciiEqualsIgnoreCase(blurType, "Radial")) {
      const float minDim = static_cast<float>(std::max(1, std::min(width, height)));
      const float strength = std::clamp((radiusPx / minDim) * 8.0f, 0.0f, 0.85f);
      device->bindRenderTarget(blurFullA, width, height);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shRadialBlur);
      device->bindTexture(0, workSrc);
      device->setUniformInt(shRadialBlur, "u_texture", 0);
      device->setUniformVec2(shRadialBlur, "u_center",
                             std::clamp(centerUv.x, 0.0f, 1.0f),
                             std::clamp(1.0f - centerUv.y, 0.0f, 1.0f));
      device->setUniformFloat(shRadialBlur, "u_strength", strength);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;
      return {device->renderTargetColorTexture(blurFullA), true};
    }

    // DualKawase (default): continuous multi-octave downsample + tent upsample pyramid
    ensurePyramidTargets(blurDownRts, blurUpRts, workingFormat);
    const float contLevel = std::clamp(std::log2(1.0f + radiusPx * 0.75f), 0.0f, 6.0f);
    const int deepest = std::clamp(static_cast<int>(std::ceil(contLevel)), 1, 6);
    const float frac = std::clamp(contLevel - static_cast<float>(deepest - 1), 0.0f, 1.0f);

    iota::rhi::TextureHandle curDown = workSrc;
    for (int i = 0; i < deepest; ++i) {
      runKawaseDown(blurDownRts[static_cast<size_t>(i)], curDown, 1.0f);
      curDown = device->renderTargetColorTexture(blurDownRts[static_cast<size_t>(i)]);
    }

    for (int lvl = deepest - 1; lvl >= 0; --lvl) {
      const auto dstRt = (lvl == 0) ? blurFullA : blurUpRts[static_cast<size_t>(lvl - 1)];
      const bool isDeepestPass = (lvl == deepest - 1);
      const iota::rhi::TextureHandle fineTex = isDeepestPass
          ? (lvl == 0 ? workSrc : device->renderTargetColorTexture(blurDownRts[static_cast<size_t>(lvl - 1)]))
          : curDown;
      const float blend = isDeepestPass ? frac : 1.0f;
      runKawaseUp(dstRt, curDown, fineTex, 1.0f, blend);
      curDown = device->renderTargetColorTexture(dstRt);
    }

    return {device->renderTargetColorTexture(blurFullA), true};
  }

  void bindMaskUniforms(iota::rhi::ShaderHandle sh,
                        int texSlot,
                        const ResolvedTexture& maskTex,
                        bool maskActive,
                        bool srcIsFbo,
                        std::string_view maskMode,
                        std::string_view maskSpace,
                        iota::core::BlendMode blend,
                        bool forceInvertFinal = false) {
    device->setUniformInt(sh, "u_texture2", texSlot);
    const bool premulRgb =
        (blend != iota::core::BlendMode::Alpha && blend != iota::core::BlendMode::AddAlpha);
    device->setUniformFloat(sh, "u_maskPremulRgb", premulRgb ? 1.0f : 0.0f);
    if (!maskActive) {
      device->bindTexture(texSlot, texWhite);
      device->setUniformFloat(sh, "maskadd", 1.0f);
      device->setUniformFloat(sh, "maskmul", 0.0f);
      device->setUniformFloat(sh, "mask_l_add", 1.0f);
      device->setUniformFloat(sh, "mask_l_mul", 0.0f);
      device->setUniformFloat(sh, "u_maskInvertFinal", forceInvertFinal ? 1.0f : 0.0f);
      device->setUniformFloat(sh, "u_maskSpaceCanvas", 0.0f);
      device->setUniformVec2(sh, "u_canvasSize", static_cast<float>(width), static_cast<float>(height));
      device->setUniformFloat(sh, "u_maskIsFbo", 0.0f);
      device->setUniformFloat(sh, "tex2_y_add", 0.0f);
      device->setUniformFloat(sh, "tex2_y_mul", 1.0f);
      return;
    }

    float maskAdd = 0.0f, maskMul = 1.0f, maskLAdd = 1.0f, maskLMul = 0.0f, invertFinal = 0.0f;
    computeMaskUniforms(maskMode, maskAdd, maskMul, maskLAdd, maskLMul, invertFinal);
    if (forceInvertFinal) {
      invertFinal = (invertFinal > 0.5f) ? 0.0f : 1.0f;
    }
    const bool canvasSpace = asciiEqualsIgnoreCase(maskSpace, "CanvasSpace");
    const bool flipMaskY = (srcIsFbo != maskTex.isFbo);

    device->bindTexture(texSlot, maskTex.tex);
    device->setUniformFloat(sh, "maskadd", maskAdd);
    device->setUniformFloat(sh, "maskmul", maskMul);
    device->setUniformFloat(sh, "mask_l_add", maskLAdd);
    device->setUniformFloat(sh, "mask_l_mul", maskLMul);
    device->setUniformFloat(sh, "u_maskInvertFinal", invertFinal);
    device->setUniformFloat(sh, "u_maskSpaceCanvas", canvasSpace ? 1.0f : 0.0f);
    device->setUniformVec2(sh, "u_canvasSize", static_cast<float>(width), static_cast<float>(height));
    device->setUniformFloat(sh, "u_maskIsFbo", maskTex.isFbo ? 1.0f : 0.0f);
    device->setUniformFloat(sh, "tex2_y_add", flipMaskY ? 1.0f : 0.0f);
    device->setUniformFloat(sh, "tex2_y_mul", flipMaskY ? -1.0f : 1.0f);
  }

  iota::rhi::RenderTargetHandle beginMaskScratchPass() {
    if (!maskScratchRt) {
      maskScratchRt = device->createRenderTarget(
          std::max(1, width), std::max(1, height), iota::rhi::TextureFilter::Linear, workingFormat);
    } else {
      int rw = 0, rh = 0;
      if (!device->renderTargetSize(maskScratchRt, rw, rh) || rw != width || rh != height) {
        device->resizeRenderTarget(maskScratchRt, std::max(1, width), std::max(1, height));
      }
    }
    device->bindRenderTarget(maskScratchRt, width, height);
    device->clear(0.0f, 0.0f, 0.0f, 0.0f);
    return maskScratchRt;
  }

  iota::rhi::RenderTargetHandle beginLayerFxPass() {
    if (!layerFxRt) {
      layerFxRt = device->createRenderTarget(
          std::max(1, width), std::max(1, height), iota::rhi::TextureFilter::Linear, workingFormat);
    } else {
      int rw = 0, rh = 0;
      if (!device->renderTargetSize(layerFxRt, rw, rh) || rw != width || rh != height) {
        device->resizeRenderTarget(layerFxRt, std::max(1, width), std::max(1, height));
      }
    }
    device->bindRenderTarget(layerFxRt, width, height);
    device->clear(0.0f, 0.0f, 0.0f, 0.0f);
    return layerFxRt;
  }

  void finishMaskScratchPass(iota::rhi::RenderTargetHandle dstRt,
                             const iota::model::Project& project,
                             const iota::model::Element& el,
                             RenderFrameStats* stats) {
    const auto& p = el.props;
    const auto reqBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Alpha"));
    iota::core::BlendMode compBlend = iota::core::BlendMode::PreMulAlpha;
    if (reqBlend == iota::core::BlendMode::Add || reqBlend == iota::core::BlendMode::AddAlpha) {
      compBlend = iota::core::BlendMode::Add;
    } else if (reqBlend == iota::core::BlendMode::Screen) {
      compBlend = iota::core::BlendMode::Screen;
    }

    const std::string maskUri = getStringCI(p, "MaskImage", "");
    const bool maskActive = isMaskUriActive(maskUri);
    const ResolvedTexture maskTex =
        maskActive ? resolveTextureUri(project, maskUri) : ResolvedTexture{texWhite, 2, 2, true};

    device->bindRenderTarget(dstRt, width, height);
    scratchVerts.clear();
    scratchIndices.clear();
    const iota::core::RectF fullRect{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    appendQuadVertices(fullRect, 0xFFFFFFFFu, true, scratchVerts, scratchIndices);

    device->setBlendMode(compBlend);
    device->useShader(shFxLight);
    device->setUniformMat4(shFxLight, "u_projView", makeOrthoProjView(width, height));
    device->bindTexture(0, device->renderTargetColorTexture(maskScratchRt));
    device->setUniformInt(shFxLight, "u_texture", 0);
    bindMaskUniforms(shFxLight,
                     1,
                     maskTex,
                     maskActive,
                     true,
                     getStringCI(p, "maskMode", "Transparency"),
                     getStringCI(p, "maskSpace", "LocalUV"),
                     compBlend);
    device->setUniformVec4(shFxLight, "Color2", 0.0f, 0.0f, 0.0f, 0.0f);
    device->setUniformFloat(shFxLight, "saturation", 1.0f);
    device->setUniformFloat(shFxLight, "u_hdrGain", 1.0f);
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  iota::rhi::RenderTargetHandle beginTrackMattePass() {
    if (!trackMatteRt) {
      trackMatteRt = device->createRenderTarget(
          std::max(1, width), std::max(1, height), iota::rhi::TextureFilter::Linear, workingFormat);
    } else {
      int rw = 0, rh = 0;
      if (!device->renderTargetSize(trackMatteRt, rw, rh) || rw != width || rh != height) {
        device->resizeRenderTarget(trackMatteRt, std::max(1, width), std::max(1, height));
      }
    }
    device->bindRenderTarget(trackMatteRt, width, height);
    device->clear(0.0f, 0.0f, 0.0f, 0.0f);
    return trackMatteRt;
  }

  void finishTrackMattePass(iota::rhi::RenderTargetHandle dstRt,
                            const iota::model::Element& el,
                            std::string_view trackMatteMode,
                            RenderFrameStats* stats) {
    const auto& p = el.props;
    const auto reqBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Alpha"));
    iota::core::BlendMode compBlend = iota::core::BlendMode::PreMulAlpha;
    if (reqBlend == iota::core::BlendMode::Add || reqBlend == iota::core::BlendMode::AddAlpha) {
      compBlend = iota::core::BlendMode::Add;
    } else if (reqBlend == iota::core::BlendMode::Screen) {
      compBlend = iota::core::BlendMode::Screen;
    }

    std::string maskModeStr = "Transparency";
    if (asciiEqualsIgnoreCase(trackMatteMode, "AlphaInverted")) {
      maskModeStr = "InvertedTransparency";
    } else if (asciiEqualsIgnoreCase(trackMatteMode, "Luma")) {
      maskModeStr = "Luma";
    } else if (asciiEqualsIgnoreCase(trackMatteMode, "LumaInverted")) {
      maskModeStr = "InvertedLuma";
    }

    const ResolvedTexture matteTex{device->renderTargetColorTexture(trackMatteRt), width, height, true};

    device->bindRenderTarget(dstRt, width, height);
    scratchVerts.clear();
    scratchIndices.clear();
    const iota::core::RectF fullRect{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    appendQuadVertices(fullRect, 0xFFFFFFFFu, true, scratchVerts, scratchIndices);

    device->setBlendMode(compBlend);
    device->useShader(shFxLight);
    device->setUniformMat4(shFxLight, "u_projView", makeOrthoProjView(width, height));
    device->bindTexture(0, device->renderTargetColorTexture(maskScratchRt));
    device->setUniformInt(shFxLight, "u_texture", 0);
    bindMaskUniforms(shFxLight, 1, matteTex, true, true, maskModeStr, "CanvasSpace", compBlend);
    device->setUniformVec4(shFxLight, "Color2", 0.0f, 0.0f, 0.0f, 0.0f);
    device->setUniformFloat(shFxLight, "saturation", 1.0f);
    device->setUniformFloat(shFxLight, "u_hdrGain", 1.0f);
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  void compositeProgrammableBlend(iota::rhi::RenderTargetHandle dstRt,
                                  iota::rhi::TextureHandle srcTex,
                                  iota::rhi::TextureHandle dstSnapTex,
                                  iota::core::BlendMode blendMode,
                                  RenderFrameStats* stats) {
    const int opIdx = std::clamp(
        static_cast<int>(blendMode) - static_cast<int>(iota::core::BlendMode::Multiply), 0, 9);
    device->bindRenderTarget(dstRt, width, height);
    device->setBlendMode(iota::core::BlendMode::Opaque);
    device->useShader(shProgBlend);
    device->bindTexture(0, srcTex);
    device->setUniformInt(shProgBlend, "u_src", 0);
    device->bindTexture(1, dstSnapTex);
    device->setUniformInt(shProgBlend, "u_dst", 1);
    device->setUniformInt(shProgBlend, "u_blendOp", opIdx);
    device->drawFullscreenQuad();
    if (stats) stats->drawCalls += 1;
  }

  void renderImageElement(const iota::model::Project& project,
                          int compIdx,
                          int elemIdx,
                          const iota::model::Element& el,
                          iota::rhi::RenderTargetHandle currentTargetRt,
                          const iota::dsp::MVarEvalContext& mctx,
                          float layerFade,
                          RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const std::string uri = getStringCI(p, "customImage", "internalres:placeholderart5");
    ResolvedTexture mainTex = resolveTextureUri(project, uri);

    if (getBoolCI(p, "blurEnabled", false)) {
      const int blurDivider = std::clamp(getIntCI(p, "blurDivider", 5), 0, 10);
      const int imgBlurRadius = std::clamp(getIntCI(p, "blurRadius", 7), 1, 25);
      const float resScale = static_cast<float>(std::min(width, height)) / 720.0f;
      const float radiusPx = static_cast<float>(imgBlurRadius) *
                             (0.6f + 0.35f * static_cast<float>(blurDivider)) * resScale;
      auto [bTex, bIsFbo] = runBlurPipeline(mainTex.tex,
                                            mainTex.isFbo,
                                            "DualKawase",
                                            radiusPx,
                                            0.0f,
                                            {0.5f, 0.5f},
                                            stats);
      device->bindRenderTarget(currentTargetRt, width, height);
      mainTex.tex = bTex;
      mainTex.isFbo = bIsFbo;
    }

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    iota::core::RectF rect = computeElementRect(layout, width, height);
    rect = adjustAspectRect(rect,
                            mainTex.texW,
                            mainTex.texH,
                            getBoolCI(p, "keepAspectRatio", true),
                            getBoolCI(p, "keepAspectRatioAndCropToFit", false));
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(width, height, rect.centerX(), rect.centerY(), angleRad);

    // Color & saturation evaluation
    const auto cFrom = getColorHslaCI(p, "Color", {0.0f, 0.0f, 1.0f, 1.0f});
    const auto cTo = getColorHslaCI(p, "ColorTo", cFrom);
    const float colorBlend = std::clamp(mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "MeasureColorBlend"),
        p.getMVar("MeasureColorBlend"),
        mctx), 0.0f, 1.0f);
    const auto tintedHsla = iota::core::ColorHslaNorm::lerp(cFrom, cTo, colorBlend);
    auto tintedRgba = tintedHsla.toRgba();
    auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Alpha"));
    applyLayerFadeToColorAndBlend(tintedRgba, blend, layerFade);

    const float sat = std::clamp(mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "saturation"),
        p.getMVar("saturation", iota::model::MVariableFloat::constant(1.0f)),
        mctx), 0.0f, 2.0f);

    const std::string maskUri = getStringCI(p, "MaskImage", "");
    const bool maskActive = isMaskUriActive(maskUri);
    const ResolvedTexture maskTex = maskActive
                                        ? resolveTextureUri(project, maskUri)
                                        : ResolvedTexture{texWhite, 2, 2, mainTex.isFbo};
    const std::string maskMode = getStringCI(p, "maskMode", "Transparency");
    const std::string maskSpace = getStringCI(p, "maskSpace", "LocalUV");

    scratchVerts.clear();
    scratchIndices.clear();

    const auto* shapeProp = findPropCI(p, "Shape");
    const std::string shapeKind = shapeProp ? std::get<std::string>(
                                                  std::get_if<std::string>(&shapeProp->value)
                                                      ? shapeProp->value
                                                      : iota::model::PropertyValue{std::string("None")})
                                            : std::string("None");

    const uint32_t abgr = tintedRgba.toPackedAbgrU32();
    if (shapeKind == "Circle" || shapeKind == "SidedPolygon") {
      int sides = (shapeKind == "Circle") ? 48 : 6;
      float radScale = 1.0f;
      float gap = 0.0f;
      if (shapeProp) {
        if (const auto* sc = shapeProp->findChild("sides")) {
          if (const auto* iv = std::get_if<int64_t>(&sc->value)) sides = static_cast<int>(*iv);
        }
        if (const auto* rc = shapeProp->findChild("radius")) {
          if (const auto* dv = std::get_if<double>(&rc->value)) radScale = static_cast<float>(*dv);
        }
        if (const auto* gc = shapeProp->findChild("gap")) {
          if (const auto* dv = std::get_if<double>(&gc->value)) gap = static_cast<float>(*dv);
        }
      }
      appendPolygonFanVertices(rect, sides, radScale, gap, abgr, mainTex.isFbo, scratchVerts, scratchIndices);
    } else {
      appendQuadVertices(rect, abgr, mainTex.isFbo, scratchVerts, scratchIndices);
    }

    device->setBlendMode(blend);
    device->useShader(shFxLight);
    device->setUniformMat4(shFxLight, "u_projView", projView);
    device->bindTexture(0, mainTex.tex);
    device->setUniformInt(shFxLight, "u_texture", 0);
    bindMaskUniforms(shFxLight, 1, maskTex, maskActive, mainTex.isFbo, maskMode, maskSpace, blend);
    device->setUniformVec4(shFxLight, "Color2", 0.0f, 0.0f, 0.0f, 0.0f);
    device->setUniformFloat(shFxLight, "saturation", sat);
    device->setUniformFloat(shFxLight, "u_hdrGain", evalElementHdrGain(el, mctx));

    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  LayoutSpec extractLocalLayoutSpec(int compIdx,
                                    int elemIdx,
                                    const iota::model::Element& el,
                                    iota::dsp::MVarEvaluator& evaluator,
                                    const iota::dsp::MVarEvalContext& mctx) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const uint64_t key = makeElementCacheKey(compIdx, elemIdx, rid);
    const uint64_t h = hashPropertyBag(p);

    if (layoutStaticCache.size() >= 1024u) {
      layoutStaticCache.clear();
    }
    auto& lc = layoutStaticCache[key];
    if (lc.propHash != h) {
      lc.propHash = h;
      lc.position = p.getVec2("position", {0.5f, 0.5f});
      lc.anchorX = anchorFromString(getStringViewCI(p, "anchorX", "unset"));
      lc.anchorY = anchorFromString(getStringViewCI(p, "anchorY", "unset"));
      lc.alignmentPosition = p.getVec2("alignmentPosition", {0.5f, 0.5f});
      lc.scaleIsUniform = getBoolCI(p, "scaleIsUniform", false);
      lc.scale = p.getVec2("scale", {1.0f, 1.0f});
      lc.baseRot = getFloatCI(p, "rotation", 0.0f);
      lc.measurePos = p.getMVar("MeasurePos");
      lc.measureScale = p.getMVar("measureScale");
      lc.measureRot = p.getMVar("measureRot");
    }

    LayoutSpec spec;
    spec.position = lc.position;
    spec.measurePosDelta = evaluator.evaluateVec2(
        iota::dsp::MVarEvaluator::makeKey(rid, "MeasurePos"), lc.measurePos, mctx);
    spec.anchorX = lc.anchorX;
    spec.anchorY = lc.anchorY;
    spec.alignmentPosition = lc.alignmentPosition;
    spec.scaleIsUniform = lc.scaleIsUniform;
    spec.scale = lc.scale;
    spec.measureScaleDelta = evaluator.evaluateVec2(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureScale"), lc.measureScale, mctx);
    spec.rotationDeg = lc.baseRot;
    spec.measureRotTurns = evaluator.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureRot"), lc.measureRot, mctx);
    return spec;
  }

  LayoutSpec extractLayoutSpec(const iota::model::Project& project,
                               int compIdx,
                               int elemIdx,
                               const iota::model::Element& el,
                               iota::dsp::MVarEvaluator& evaluator,
                               const iota::dsp::MVarEvalContext& mctx) {
    LayoutSpec spec = extractLocalLayoutSpec(compIdx, elemIdx, el, evaluator, mctx);
    const int initialParentId = getIntCI(el.props, "parentId", -1);
    if (initialParentId < 0 || compIdx < 0 ||
        compIdx >= static_cast<int>(project.compositions.size())) {
      return spec;
    }

    const auto& elems = project.compositions[static_cast<size_t>(compIdx)].elements;
    std::vector<int> chainIndices;
    chainIndices.reserve(8);
    std::unordered_set<int> visitedIds;
    if (el.runtimeId() >= 0) visitedIds.insert(el.runtimeId());

    int curParentId = initialParentId;
    for (int depth = 0; depth < 16 && curParentId >= 0; ++depth) {
      if (visitedIds.count(curParentId) > 0) break;
      int foundIdx = -1;
      for (int i = 0; i < static_cast<int>(elems.size()); ++i) {
        if (elems[static_cast<size_t>(i)].runtimeId() == curParentId) {
          foundIdx = i;
          break;
        }
      }
      if (foundIdx < 0) break;
      visitedIds.insert(curParentId);
      chainIndices.push_back(foundIdx);
      curParentId = getIntCI(elems[static_cast<size_t>(foundIdx)].props, "parentId", -1);
    }

    if (chainIndices.empty()) {
      return spec;
    }

    const float aspect = static_cast<float>(std::max(1, width)) / static_cast<float>(std::max(1, height));
    iota::core::Vec2 curPos = spec.position + spec.measurePosDelta;
    iota::core::Vec2 curScale = spec.scale + spec.measureScaleDelta;
    float curRotDeg = spec.rotationDeg + spec.measureRotTurns * 360.0f;

    for (const int pIdx : chainIndices) {
      const auto& pEl = resolveAnimatedElement(
          compIdx, pIdx, elems[static_cast<size_t>(pIdx)], currentCompLocalTime, scratchParentElem);
      const LayoutSpec pSpec = extractLocalLayoutSpec(compIdx, pIdx, pEl, evaluator, mctx);
      const iota::core::Vec2 pPos = pSpec.position + pSpec.measurePosDelta;
      const iota::core::Vec2 pScale{
          std::max(0.001f, pSpec.scale.x + pSpec.measureScaleDelta.x),
          std::max(0.001f, pSpec.scale.y + pSpec.measureScaleDelta.y),
      };
      const float pRotRad = computeTotalRotationRadians(pSpec);
      const float pRotDeg = pSpec.rotationDeg + pSpec.measureRotTurns * 360.0f;

      const float dx = (curPos.x - 0.5f) * pScale.x;
      const float dy = (curPos.y - 0.5f) * pScale.y;
      const float c = std::cos(pRotRad);
      const float s = std::sin(pRotRad);
      const float rx = ((dx * aspect) * c - dy * s) / aspect;
      const float ry = (dx * aspect) * s + dy * c;

      curPos = {pPos.x + rx, pPos.y + ry};
      curScale = {curScale.x * pScale.x, curScale.y * pScale.y};
      curRotDeg += pRotDeg;
    }

    spec.position = curPos;
    spec.measurePosDelta = {0.0f, 0.0f};
    spec.scale = curScale;
    spec.measureScaleDelta = {0.0f, 0.0f};
    spec.rotationDeg = curRotDeg;
    spec.measureRotTurns = 0.0f;
    return spec;
  }

  const BarsStaticConfig& getOrBuildBarsConfig(int compIdx, int elemIdx, const iota::model::Element& el) {
    const auto& p = el.props;
    const uint64_t key = makeElementCacheKey(compIdx, elemIdx, el.runtimeId());
    const uint64_t h = hashPropertyBag(p);
    if (barsStaticCache.size() >= 1024u) {
      barsStaticCache.clear();
    }
    auto& bc = barsStaticCache[key];
    if (bc.propHash == h) {
      return bc;
    }

    bc.propHash = h;
    bc.providerIdxRaw = getIntCI(p, "audioProviderIndex", 1) - 1;
    bc.delay = getIntCI(p, "reactionDelay", 0);
    bc.accDelay = getIntCI(p, "reactionAccumulatedDelay", 0);
    bc.softness = getIntCI(p, "softness", 0);
    bc.flipInput = getBoolCI(p, "flipInput", false);
    bc.heightScaleBase = getFloatCI(p, "heightScale", 2.0f);
    bc.minHFrac = getFloatCI(p, "minHeightScale", 0.01f);
    bc.maxHFrac = getFloatCI(p, "maxHeightScale", 1.0f);

    const auto* shapeProp = findPropCI(p, "ShapePath");
    if (shapeProp && std::get_if<std::string>(&shapeProp->value)) {
      bc.shapeKind = std::get<std::string>(shapeProp->value);
    } else {
      bc.shapeKind = "Circle";
    }
    bc.shapeRadius = 0.7f;
    bc.shapeGap = 0.0f;
    bc.shapeSides = 6;
    if (shapeProp) {
      if (const auto* rChild = shapeProp->findChild("radius")) {
        if (const auto* dv = std::get_if<double>(&rChild->value)) bc.shapeRadius = static_cast<float>(*dv);
        else if (const auto* iv = std::get_if<int64_t>(&rChild->value)) bc.shapeRadius = static_cast<float>(*iv);
      }
      if (const auto* gChild = shapeProp->findChild("gap")) {
        if (const auto* dv = std::get_if<double>(&gChild->value)) bc.shapeGap = static_cast<float>(*dv);
        else if (const auto* iv = std::get_if<int64_t>(&gChild->value)) bc.shapeGap = static_cast<float>(*iv);
      }
      if (const auto* sChild = shapeProp->findChild("sides")) {
        if (const auto* iv = std::get_if<int64_t>(&sChild->value)) bc.shapeSides = static_cast<int>(*iv);
        else if (const auto* dv = std::get_if<double>(&sChild->value)) bc.shapeSides = static_cast<int>(std::llround(*dv));
      }
    }

    bc.closedShape = (bc.shapeKind != "HorizontalLine");
    bc.closedCurve = bc.closedShape;
    if (bc.closedCurve && shapeProp && bc.shapeKind != "SidedPolygon" && bc.shapeKind != "Letter" && bc.shapeKind != "Year") {
      if (bc.shapeGap > 1e-4f) {
        bc.closedCurve = false;
      }
    }
    bc.curveMode = iota::dsp::curveInterpolationModeFromString(getStringViewCI(p, "curveInterpolation", "None"));
    bc.curveSubs = std::clamp(getIntCI(p, "curveSubdivisions", 4), 1, 8);
    bc.blend = iota::core::blendModeFromString(getStringViewCI(p, "blendMode", "Alpha"));
    bc.colorBlendOffsetMVar = p.getMVar("colorBlendOffset");
    bc.seg1 = parseSegmentStatic(findPropCI(p, "Segment1"));
    bc.seg2 = parseSegmentStatic(findPropCI(p, "Segment2"));
    return bc;
  }

  const ParticleStaticConfig& getOrBuildParticleConfig(int compIdx, int elemIdx, const iota::model::Element& el) {
    const auto& p = el.props;
    const uint64_t key = makeElementCacheKey(compIdx, elemIdx, el.runtimeId());
    const uint64_t h = hashPropertyBag(p);
    if (particleStaticCache.size() >= 1024u) {
      particleStaticCache.clear();
    }
    auto& pc = particleStaticCache[key];
    if (pc.propHash == h) {
      return pc;
    }

    pc.propHash = h;
    ParticleSimConfig cfg;
    cfg.maxParticles = std::clamp(getIntCI(p, "CountLimit", 400), 1, 50000);
    cfg.spawnTime = std::clamp(getFloatCI(p, "spawnTime", 0.015f), 0.0005f, 0.5f);
    cfg.particlesPerSec = getFloatCI(p, "particlesPerSec", 0.0f);
    pc.hasEmitRateMVar = (findPropCI(p, "measureEmitRate") != nullptr);
    if (pc.hasEmitRateMVar) {
      pc.emitRateMVar = p.getMVar("measureEmitRate", iota::model::MVariableFloat::constant(1.0f));
    } else {
      pc.emitRateMVar = {};
    }
    cfg.velocityFromMotion = getFloatCI(p, "velocityFromMotion", 0.0f);
    cfg.lifetime = std::clamp(getFloatCI(p, "lifetime", 2.2f), 0.05f, 30.0f);
    cfg.lifetimeRandom = std::clamp(getFloatCI(p, "lifetimeRandom", 0.25f), 0.0f, 0.95f);
    cfg.speedBase = getFloatCI(p, "Speed", 90.0f);
    cfg.speedRandom = getFloatCI(p, "speedRandom", 40.0f);
    cfg.directionSpreadDeg = std::clamp(getFloatCI(p, "directionSpread", 35.0f), 0.0f, 180.0f);
    pc.overallSpeedMVar = p.getMVar("MeasureOverallSpeed");
    pc.hasPhysTimeMVar = (findPropCI(p, "measurePhysicsTime") != nullptr);
    if (pc.hasPhysTimeMVar) {
      pc.physTimeMVar = p.getMVar("measurePhysicsTime", iota::model::MVariableFloat::constant(1.0f));
    } else {
      pc.physTimeMVar = {};
    }

    cfg.emitterSizeZ = getFloatCI(p, "emitterSizeZ", 0.0f);
    cfg.preRunSec = std::clamp(getFloatCI(p, "preRunSec", 0.0f), 0.0f, 10.0f);
    cfg.mirrorX = getBoolCI(p, "mirrorX", false);
    cfg.mirrorY = getBoolCI(p, "mirrorY", false);
    cfg.perspectiveDepth = std::max(0.0f, getFloatCI(p, "perspectiveDepth", 0.0f));
    cfg.perspectiveFov = std::clamp(getFloatCI(p, "perspectiveFov", 110.0f), 15.0f, 170.0f);

    const auto* spawnArea = findPropCI(p, "SpawnArea");
    const std::string_view spawnKind =
        (spawnArea && std::get_if<std::string>(&spawnArea->value))
            ? std::string_view(*std::get_if<std::string>(&spawnArea->value))
            : std::string_view("Rectangle");
    cfg.emitterType = particleEmitterTypeFromString(spawnKind);
    auto spawnChildBool = [&](std::string_view k, bool def) -> bool {
      if (spawnArea) {
        if (const auto* c = spawnArea->findChild(k)) {
          if (const auto* b = std::get_if<bool>(&c->value)) return *b;
          if (const auto* iv = std::get_if<int64_t>(&c->value)) return *iv != 0;
        }
      }
      return def;
    };
    auto spawnChildFloat = [&](std::string_view k, float def) -> float {
      if (spawnArea) {
        if (const auto* c = spawnArea->findChild(k)) {
          if (const auto* dv = std::get_if<double>(&c->value)) return static_cast<float>(*dv);
          if (const auto* iv = std::get_if<int64_t>(&c->value)) return static_cast<float>(*iv);
        }
      }
      return def;
    };
    cfg.vectorRelativeToCenter = spawnChildBool("vectorRelativeToCenter", true);
    cfg.useRandomVector = spawnChildBool("useRandomVectorInstead", false);
    cfg.vectorAngleRad = spawnChildFloat("vectorAngle", 270.0f) * (kPi / 180.0f);
    cfg.vectorAngleZ = spawnChildFloat("vectorAngleZ", 0.0f);

    cfg.shapeType = particleShapeTypeFromString(getStringViewCI(p, "particleShape", "Sprite"));
    cfg.feather = std::clamp(getFloatCI(p, "feather", 0.5f), 0.0f, 1.0f);
    cfg.glowSize = std::clamp(getFloatCI(p, "glowSize", 3.0f), 1.0f, 6.0f);
    cfg.glowOpacity = std::clamp(getFloatCI(p, "glowOpacity", 0.25f), 0.0f, 1.0f);
    cfg.glowFeather = std::clamp(getFloatCI(p, "glowFeather", 1.0f), 0.0f, 1.0f);
    cfg.particleScale = getFloatCI(p, "particleScale", 2.5f);
    cfg.startSize = getFloatCI(p, "startSize", 1.0f);
    cfg.fadeInSize = getFloatCI(p, "fadeInSize", 1.0f);
    cfg.endSize = getFloatCI(p, "endSize", 0.2f);
    cfg.sizeRandom = std::clamp(getFloatCI(p, "sizeRandom", 0.2f), 0.0f, 1.0f);
    cfg.endSizeRandom = getFloatCI(p, "endSizeRandom", 0.0f);
    cfg.endSizeZFactor = getFloatCI(p, "endSizeZFactor", 0.0f);
    cfg.sizeAspectRatio = std::max(0.1f, getFloatCI(p, "sizeAspectRatio", 1.0f));
    cfg.opacityRandom = std::clamp(getFloatCI(p, "opacityRandom", 0.0f), 0.0f, 1.0f);
    cfg.fadeInAndOutTime = std::clamp(getFloatCI(p, "fadeInAndOutTime", 0.25f), 0.01f, 0.49f);
    cfg.sizeOverLife = particleCurvePresetFromString(getStringViewCI(p, "sizeOverLife", "Linear"));
    cfg.opacityOverLife = particleCurvePresetFromString(getStringViewCI(p, "opacityOverLife", "FadeInOut"));
    cfg.baseTint = getColorArgbCI(p, "color", {255, 255, 255, 255});
    cfg.colorFrom = getColorHslaCI(p, "ColorFrom", {0.55f, 0.8f, 0.65f, 0.85f});
    cfg.colorMid = getColorHslaCI(p, "ColorMid", {0.70f, 0.9f, 0.65f, 0.90f});
    cfg.colorTo = getColorHslaCI(p, "ColorTo", {0.85f, 0.9f, 0.55f, 0.0f});
    cfg.useMidColor = getBoolCI(p, "useMidColor", false);
    cfg.colorRandomHue = std::clamp(getFloatCI(p, "colorRandomHue", 0.0f), 0.0f, 1.0f);
    cfg.trailLength = std::max(0.0f, getFloatCI(p, "trailLength", 0.0f));
    cfg.velocityAngle = getBoolCI(p, "velocityAngle", true);
    cfg.initialRotationRandom = getBoolCI(p, "initialRotationRandom", false);
    cfg.spinSpeedDeg = getFloatCI(p, "spinSpeed", 0.0f);
    cfg.spinRandomDeg = getFloatCI(p, "spinRandom", 0.0f);
    cfg.orbitalSpinAmp = std::clamp(getFloatCI(p, "orbitalSpinAmp", 0.0f), 0.0f, 500.0f);
    cfg.orbitalSpinFreq = std::clamp(getFloatCI(p, "orbitalSpinFreq", 0.5f), 0.0f, 20.0f);
    cfg.orbitalSpinFadeIn = std::clamp(getFloatCI(p, "orbitalSpinFadeIn", 1.0f), 0.0f, 10.0f);

    cfg.gravity = p.getVec2("gravity", {0.0f, 0.0f});
    cfg.gravityZ = getFloatCI(p, "gravityZ", 0.0f);
    cfg.wind = {getFloatCI(p, "windX", 0.0f), getFloatCI(p, "windY", 0.0f), getFloatCI(p, "windZ", 0.0f)};
    cfg.airResistance = std::max(0.0f, getFloatCI(p, "airResistance", 0.0f));
    cfg.sideSineWaveFreq = getFloatCI(p, "sideSineWaveFreq", 0.0f);
    cfg.sideSineWaveFreqRandom = getFloatCI(p, "sideSineWaveFreqRandom", 0.0f);
    cfg.sideSineWaveMag = getFloatCI(p, "sideSineWaveMag", 0.0f);
    cfg.sideSineWaveMagRandom = getFloatCI(p, "sideSineWaveMagRandom", 0.0f);
    cfg.forceField = particleForceFieldFromString(getStringViewCI(p, "ForceField", "None"));
    cfg.forceFieldStrength = getFloatCI(p, "forceFieldStrength", 60.0f);
    cfg.forceFieldRadius = std::max(20.0f, getFloatCI(p, "forceFieldRadius", 400.0f));
    cfg.bounceEnabled = getBoolCI(p, "bounceEnabled", false);
    cfg.bounceFloorY = getFloatCI(p, "bounceFloorY", 0.9f);
    cfg.bounceRestitution = std::clamp(getFloatCI(p, "bounceRestitution", 0.6f), 0.0f, 1.0f);
    cfg.bounceFriction = std::clamp(getFloatCI(p, "bounceFriction", 0.2f), 0.0f, 1.0f);

    cfg.turbulenceAffectPos = getFloatCI(p, "turbulenceAffectPos", 0.0f);
    cfg.turbulenceAffectSize = getFloatCI(p, "turbulenceAffectSize", 0.0f);
    cfg.turbulenceAffectOpacity = getFloatCI(p, "turbulenceAffectOpacity", 0.0f);
    cfg.turbulenceScale = getFloatCI(p, "turbulenceScale", 1.5f);
    cfg.turbulenceEvolution = getFloatCI(p, "turbulenceEvolution", 0.6f);
    cfg.turbulenceOctaves = std::clamp(getIntCI(p, "turbulenceOctaves", 2), 1, 3);
    cfg.turbulenceFadeIn = std::max(0.0f, getFloatCI(p, "turbulenceFadeIn", 0.35f));

    cfg.auxMode = particleAuxModeFromString(getStringViewCI(p, "auxEmitMode", "Off"));
    cfg.auxParticlesPerSec = std::max(0.0f, getFloatCI(p, "auxParticlesPerSec", 12.0f));
    cfg.auxBurstCount = std::clamp(getIntCI(p, "auxBurstCount", 6), 1, 32);
    cfg.auxLifetime = std::clamp(getFloatCI(p, "auxLifetime", 0.6f), 0.05f, 10.0f);
    cfg.auxSizeScale = std::max(0.05f, getFloatCI(p, "auxSizeScale", 0.45f));
    cfg.auxVelocityScale = std::max(0.0f, getFloatCI(p, "auxVelocityScale", 0.08f));
    cfg.auxColorFromMain = std::clamp(getFloatCI(p, "auxColorFromMain", 0.75f), 0.0f, 1.0f);
    cfg.auxColor = getColorHslaCI(p, "auxColor", {0.12f, 0.95f, 0.65f, 0.80f});
    cfg.auxOpacity = std::clamp(getFloatCI(p, "auxOpacity", 0.65f), 0.0f, 1.0f);

    cfg.camera3DEnabled = getBoolCI(p, "camera3DEnabled", false);
    cfg.cameraDistance = std::max(40.0f, getFloatCI(p, "cameraDistance", 420.0f));
    cfg.cameraOrbitYawDeg = getFloatCI(p, "cameraOrbitYaw", 0.0f);
    cfg.cameraOrbitPitchDeg = getFloatCI(p, "cameraOrbitPitch", 0.0f);
    cfg.nearCameraFadeOutDistance = std::max(1.0f, getFloatCI(p, "nearCameraFadeOutDistance", 40.0f));
    cfg.dofEnabled = getBoolCI(p, "dofEnabled", false);
    cfg.dofFocusDist = std::max(25.0f, getFloatCI(p, "dofFocusDist", 420.0f));
    cfg.dofAperture = std::clamp(getFloatCI(p, "dofAperture", 0.35f), 0.0f, 3.0f);
    cfg.dofMaxBlur = std::clamp(getFloatCI(p, "dofMaxBlur", 0.85f), 0.0f, 1.0f);

    pc.baseCfg = cfg;
    pc.customImage = std::string(getStringViewCI(p, "customImage", "internalres:particle_blur01"));
    pc.emitterLayer = std::string(getStringViewCI(p, "emitterLayer", ""));
    pc.blend = iota::core::blendModeFromString(getStringViewCI(p, "blendMode", "Add"));
    return pc;
  }

  void renderSegment(const SegmentStaticConfig& seg,
                     const std::vector<ShapePoint>& pts,
                     const std::vector<float>& heightsPx,
                     float colorOffset,
                     bool closedShape,
                     iota::core::BlendMode blend) {
    if (!seg.present || seg.segKind == CachedSegmentKind::None || pts.size() < 2) {
      return;
    }
    const auto cFrom = seg.cFrom;
    const auto cTo = seg.cTo;
    const float fixedH = seg.fixedH;
    const float heightMul = seg.heightMul;
    const float barWidthScale = seg.barWidthScale;
    const bool mirror = seg.mirror;
    const bool flipEveryOther = seg.flipEveryOther;

    const bool premul = (blend == iota::core::BlendMode::PreMulAlpha);
    const bool uniformColor = (cFrom == cTo);
    auto packPreMul = [premul](iota::core::ColorRgba col) noexcept -> uint32_t {
      if (premul) {
        col.r = static_cast<uint8_t>((static_cast<uint32_t>(col.r) * col.a) / 255u);
        col.g = static_cast<uint8_t>((static_cast<uint32_t>(col.g) * col.a) / 255u);
        col.b = static_cast<uint8_t>((static_cast<uint32_t>(col.b) * col.a) / 255u);
      }
      return col.toPackedAbgrU32();
    };
    const uint32_t uniformAbgr = packPreMul(cFrom);

    const int n = static_cast<int>(pts.size());
    const float invCountM1 = 1.0f / static_cast<float>(std::max(1, n - 1));
    auto packColor = [&](int idx) noexcept -> uint32_t {
      if (uniformColor) {
        return uniformAbgr;
      }
      const float val = static_cast<float>(idx) * invCountM1 + colorOffset;
      const float frac = val - std::floor(val);
      return packPreMul(iota::core::ColorRgba::lerp(cFrom, cTo, frac));
    };

    const ShapePoint* ptsPtr = pts.data();
    const float* heightsPtr = heightsPx.data();

    if (seg.segKind == CachedSegmentKind::Line) {
      // Continuous filled polygon wave strip (indexless TriangleStrip layout)
      const bool hasFixed = (std::abs(fixedH) > 1e-4f);
      const size_t stripVertCount = static_cast<size_t>(closedShape ? (n + 1) : n) * 2u;
      scratchVerts.resize(stripVertCount);
      scratchIndices.clear();

      iota::rhi::VertexPosColUv* vPtr = scratchVerts.data();
      for (int i = 0; i < n; ++i) {
        const auto& pt = ptsPtr[i];
        float h = heightsPtr[i] * heightMul;
        if (flipEveryOther && ((i & 1) != 0)) {
          h = -h;
        }
        const float hIn = hasFixed ? h : (mirror ? -h : 0.0f);
        const float hOut = hasFixed ? (h + fixedH) : h;
        const uint32_t abgr = packColor(i);

        vPtr[i * 2 + 0] = {pt.x + pt.nx * hIn, pt.y + pt.ny * hIn, 0.0f, abgr, 0.5f, 0.5f};
        vPtr[i * 2 + 1] = {pt.x + pt.nx * hOut, pt.y + pt.ny * hOut, 0.0f, abgr, 0.5f, 0.5f};
      }
      if (closedShape) {
        vPtr[n * 2 + 0] = vPtr[0];
        vPtr[n * 2 + 1] = vPtr[1];
      }
      return;
    }

    // Compute average spacing between consecutive points for bar thickness
    float avgStep = 8.0f;
    if (n >= 2) {
      avgStep = std::max(2.0f, std::hypot(ptsPtr[1].x - ptsPtr[0].x, ptsPtr[1].y - ptsPtr[0].y));
    }
    const float halfWidth = std::max(1.0f, avgStep * 0.42f * barWidthScale);
    const bool isSharp = (seg.segKind == CachedSegmentKind::SharpBars);
    const bool isRound = (seg.segKind == CachedSegmentKind::RoundBars);
    const bool hasFixed = (std::abs(fixedH) > 1e-4f);

    if (isSharp) {
      scratchVerts.resize(static_cast<size_t>(n) * 3u);
      scratchIndices.resize(static_cast<size_t>(n) * 3u);
      iota::rhi::VertexPosColUv* vPtr = scratchVerts.data();
      uint32_t* iPtr = scratchIndices.data();
      for (int i = 0; i < n; ++i) {
        const auto& pt = ptsPtr[i];
        const float rawH = heightsPtr[i] * heightMul;
        const float hIn = hasFixed ? rawH : (mirror ? -rawH : 0.0f);
        const float hOut = hasFixed ? (rawH + fixedH) : rawH;
        const uint32_t abgr = packColor(i);
        const float tx = -pt.ny * halfWidth;
        const float ty = pt.nx * halfWidth;
        const float bx = pt.x + pt.nx * hIn;
        const float by = pt.y + pt.ny * hIn;
        const uint32_t base = static_cast<uint32_t>(i * 3);
        vPtr[base + 0] = {bx - tx, by - ty, 0.0f, abgr, 0.5f, 0.5f};
        vPtr[base + 1] = {bx + tx, by + ty, 0.0f, abgr, 0.5f, 0.5f};
        vPtr[base + 2] = {pt.x + pt.nx * hOut, pt.y + pt.ny * hOut, 0.0f, abgr, 0.5f, 0.5f};
        iPtr[base + 0] = base + 0;
        iPtr[base + 1] = base + 1;
        iPtr[base + 2] = base + 2;
      }
    } else {
      scratchVerts.resize(static_cast<size_t>(n) * 4u);
      scratchIndices.resize(static_cast<size_t>(n) * 6u);
      iota::rhi::VertexPosColUv* vPtr = scratchVerts.data();
      uint32_t* iPtr = scratchIndices.data();
      const float tipScale = isRound ? 0.65f : 1.0f;
      for (int i = 0; i < n; ++i) {
        const auto& pt = ptsPtr[i];
        const float rawH = heightsPtr[i] * heightMul;
        const float hIn = hasFixed ? rawH : (mirror ? -rawH : 0.0f);
        const float hOut = hasFixed ? (rawH + fixedH) : rawH;
        const uint32_t abgr = packColor(i);
        const float tx = -pt.ny * halfWidth;
        const float ty = pt.nx * halfWidth;
        const float bx = pt.x + pt.nx * hIn;
        const float by = pt.y + pt.ny * hIn;
        const float ox = pt.x + pt.nx * hOut;
        const float oy = pt.y + pt.ny * hOut;
        const float txs = tx * tipScale;
        const float tys = ty * tipScale;
        const uint32_t vBase = static_cast<uint32_t>(i * 4);
        const uint32_t iBase = static_cast<uint32_t>(i * 6);
        vPtr[vBase + 0] = {bx - tx, by - ty, 0.0f, abgr, 0.5f, 0.5f};
        vPtr[vBase + 1] = {bx + tx, by + ty, 0.0f, abgr, 0.5f, 0.5f};
        vPtr[vBase + 2] = {ox + txs, oy + tys, 0.0f, abgr, 0.5f, 0.5f};
        vPtr[vBase + 3] = {ox - txs, oy - tys, 0.0f, abgr, 0.5f, 0.5f};
        iPtr[iBase + 0] = vBase + 0;
        iPtr[iBase + 1] = vBase + 1;
        iPtr[iBase + 2] = vBase + 2;
        iPtr[iBase + 3] = vBase + 0;
        iPtr[iBase + 4] = vBase + 2;
        iPtr[iBase + 5] = vBase + 3;
      }
    }
  }

  void renderBarsElement(const iota::model::Project& project,
                         int compIdx,
                         int elemIdx,
                         const iota::model::Element& el,
                         const iota::dsp::MVarEvalContext& mctx,
                         int analyzerCount,
                         float layerFade,
                         RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(width, height, rect.centerX(), rect.centerY(), angleRad);

    const BarsStaticConfig& bc = getOrBuildBarsConfig(compIdx, elemIdx, el);
    const int providerIdx = std::clamp(bc.providerIdxRaw, 0, std::max(0, analyzerCount - 1));

    analyzers[static_cast<size_t>(providerIdx)].sampleBarsForLayer(bc.delay, bc.accDelay, bc.softness, scratchLayerBars);
    if (scratchLayerBars.empty()) {
      scratchLayerBars.assign(64, 0.0f);
    }

    const float heightScale = bc.heightScaleBase;

    const float minDim = static_cast<float>(std::min(width, height));
    const float minH = minDim * bc.minHFrac;
    const float maxH = std::max(0.0f, minDim * bc.maxHFrac);
    const float hFactor = minDim * heightScale * 0.002f;
    const float hSign = (hFactor < 0.0f) ? -1.0f : 1.0f;
    const float hFactorAbs = std::abs(hFactor);

    const int barCount = static_cast<int>(scratchLayerBars.size());
    scratchHeightsPx.resize(static_cast<size_t>(barCount));
    for (int i = 0; i < barCount; ++i) {
      const int srcIdx = bc.flipInput ? (barCount - 1 - i) : i;
      const float rawSample = std::max(0.0f, scratchLayerBars[static_cast<size_t>(srcIdx)]);
      scratchHeightsPx[static_cast<size_t>(i)] = (std::min(rawSample * hFactorAbs, maxH) * hSign) + minH;
    }

    const float colorBlendOffset = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "colorBlendOffset"),
        bc.colorBlendOffsetMVar,
        mctx);
    const float hdrGain = evalElementHdrGain(el, mctx);
    auto blend = bc.blend;
    if (layerFade < 0.999f && blend == iota::core::BlendMode::Opaque) {
      blend = iota::core::BlendMode::Alpha;
    }

    const auto curBarTex = barHeightsTex[static_cast<size_t>(barTexRingIdx)];
    const bool isCircleShape = (bc.shapeKind == "Circle");
    const bool isHorizontalLineShape = (bc.shapeKind == "HorizontalLine");
    const bool canUseGpuBars = shBarsGpu && curBarTex && (barTexRowCursor < kBarTexRows) &&
                               (barCount >= 2) && (barCount <= kBarTexWidth) &&
                               (isCircleShape || isHorizontalLineShape);

    if (canUseGpuBars) {
      const int row = barTexRowCursor++;
      device->updateTexture2DR32F(curBarTex, 0, row, barCount, 1, scratchHeightsPx.data());

      const int effectiveSubs = (bc.curveMode == iota::dsp::CurveInterpolationMode::None)
                                    ? 1
                                    : std::clamp(bc.curveSubs, 1, 8);
      const int renderCount = (effectiveSubs <= 1)
                                  ? barCount
                                  : ((bc.closedCurve ? barCount : (barCount - 1)) * effectiveSubs +
                                     (bc.closedCurve ? 0 : 1));
      if (renderCount < 2) {
        return;
      }

      const float minRectDim = std::min(rect.width(), rect.height());
      const float circleRad = minRectDim * 0.5f * std::max(0.05f, bc.shapeRadius);
      const float circleGap = std::clamp(bc.shapeGap, 0.0f, 0.9f);
      float avgStep = 8.0f;
      if (isHorizontalLineShape) {
        avgStep = std::max(2.0f, rect.width() / static_cast<float>(renderCount - 1));
      } else {
        const float sweep = (1.0f - circleGap) * kTwoPi;
        const float invDenom = (renderCount > 1 && circleGap > 1e-4f)
                                   ? (1.0f / static_cast<float>(renderCount - 1))
                                   : (1.0f / static_cast<float>(renderCount));
        const float chordLen = 2.0f * circleRad * std::sin(0.5f * invDenom * sweep);
        avgStep = std::max(2.0f, std::abs(chordLen));
      }

      int gpuCurveMode = 0;
      switch (bc.curveMode) {
        case iota::dsp::CurveInterpolationMode::Linear: gpuCurveMode = 1; break;
        case iota::dsp::CurveInterpolationMode::CatmullRom: gpuCurveMode = 2; break;
        case iota::dsp::CurveInterpolationMode::CubicBSpline: gpuCurveMode = 3; break;
        case iota::dsp::CurveInterpolationMode::None:
        default: gpuCurveMode = 0; break;
      }

      device->setBlendMode(blend);
      device->useShader(shBarsGpu);
      device->setUniformMat4(shBarsGpu, "u_projView", projView);
      device->bindTexture(0, texWhite);
      device->setUniformInt(shBarsGpu, "u_texture", 0);
      device->bindTexture(1, curBarTex);
      device->setUniformInt(shBarsGpu, "u_barHeightsTex", 1);
      device->setUniformFloat(shBarsGpu, "u_hdrGain", hdrGain);
      device->setUniformInt(shBarsGpu, "u_barCount", barCount);
      device->setUniformInt(shBarsGpu, "u_barTexRow", row);
      device->setUniformInt(shBarsGpu, "u_curveMode", gpuCurveMode);
      device->setUniformInt(shBarsGpu, "u_curveSubs", effectiveSubs);
      device->setUniformInt(shBarsGpu, "u_closedCurve", bc.closedCurve ? 1 : 0);
      device->setUniformInt(shBarsGpu, "u_closedShape", bc.closedShape ? 1 : 0);
      device->setUniformInt(shBarsGpu, "u_renderCount", renderCount);
      device->setUniformInt(shBarsGpu, "u_shapeKind", isHorizontalLineShape ? 1 : 0);
      device->setUniformVec4(
          shBarsGpu, "u_rectCenterSize", rect.centerX(), rect.centerY(), rect.width(), rect.height());
      device->setUniformFloat(shBarsGpu, "u_circleRad", circleRad);
      device->setUniformFloat(shBarsGpu, "u_circleGap", circleGap);
      device->setUniformFloat(shBarsGpu, "u_colorOffset", colorBlendOffset);
      device->setUniformInt(shBarsGpu, "u_premulAlpha", (blend == iota::core::BlendMode::PreMulAlpha) ? 1 : 0);

      for (const SegmentStaticConfig* segPtr : {&bc.seg1, &bc.seg2}) {
        if (!segPtr->present || segPtr->segKind == CachedSegmentKind::None) {
          continue;
        }
        auto cFrom = segPtr->cFrom;
        auto cTo = segPtr->cTo;
        applyBarsSegFade(cFrom, blend, layerFade);
        applyBarsSegFade(cTo, blend, layerFade);
        int gpuSegKind = 1;
        switch (segPtr->segKind) {
          case CachedSegmentKind::Line: gpuSegKind = 0; break;
          case CachedSegmentKind::Bars: gpuSegKind = 1; break;
          case CachedSegmentKind::RoundBars: gpuSegKind = 2; break;
          case CachedSegmentKind::SharpBars: gpuSegKind = 3; break;
          default: gpuSegKind = 1; break;
        }
        const float halfWidth = std::max(1.0f, avgStep * 0.42f * segPtr->barWidthScale);
        device->setUniformInt(shBarsGpu, "u_segKind", gpuSegKind);
        device->setUniformFloat(shBarsGpu, "u_heightMul", segPtr->heightMul);
        device->setUniformFloat(shBarsGpu, "u_fixedH", segPtr->fixedH);
        device->setUniformInt(shBarsGpu, "u_hasFixed", (std::abs(segPtr->fixedH) > 1e-4f) ? 1 : 0);
        device->setUniformInt(shBarsGpu, "u_mirror", segPtr->mirror ? 1 : 0);
        device->setUniformInt(shBarsGpu, "u_flipEveryOther", segPtr->flipEveryOther ? 1 : 0);
        device->setUniformFloat(shBarsGpu, "u_halfWidth", halfWidth);
        device->setUniformVec4(shBarsGpu,
                               "u_colorFrom",
                               static_cast<float>(cFrom.r) / 255.0f,
                               static_cast<float>(cFrom.g) / 255.0f,
                               static_cast<float>(cFrom.b) / 255.0f,
                               static_cast<float>(cFrom.a) / 255.0f);
        device->setUniformVec4(shBarsGpu,
                               "u_colorTo",
                               static_cast<float>(cTo.r) / 255.0f,
                               static_cast<float>(cTo.g) / 255.0f,
                               static_cast<float>(cTo.b) / 255.0f,
                               static_cast<float>(cTo.a) / 255.0f);

        if (segPtr->segKind == CachedSegmentKind::Line) {
          const uint32_t vCount = static_cast<uint32_t>(bc.closedShape ? (renderCount + 1) : renderCount) * 2u;
          device->drawProcedural(iota::rhi::PrimitiveTopology::TriangleStrip, vCount);
        } else if (segPtr->segKind == CachedSegmentKind::SharpBars) {
          device->drawProcedural(iota::rhi::PrimitiveTopology::Triangles, static_cast<uint32_t>(renderCount) * 3u);
        } else {
          device->drawProcedural(iota::rhi::PrimitiveTopology::Triangles, static_cast<uint32_t>(renderCount) * 6u);
        }
        if (stats) stats->drawCalls += 1;
      }
      return;
    }

    iota::dsp::interpolateBarCurve(scratchHeightsPx, bc.curveMode, bc.curveSubs, bc.closedCurve, scratchInterpHeights);

    const auto* shapeProp = findPropCI(p, "ShapePath");
    const int renderCount = static_cast<int>(scratchInterpHeights.size());
    buildShapePathPoints(shapeProp, rect, renderCount, circleUnitCache, scratchShape);

    device->setBlendMode(blend);
    device->useShader(shBuffer);
    device->setUniformMat4(shBuffer, "u_projView", projView);
    device->bindTexture(0, texWhite);
    device->setUniformInt(shBuffer, "u_texture", 0);
    device->setUniformFloat(shBuffer, "u_hdrGain", hdrGain);

    for (const SegmentStaticConfig* segPtr : {&bc.seg1, &bc.seg2}) {
      if (segPtr->present) {
        SegmentStaticConfig fadedSeg = *segPtr;
        applyBarsSegFade(fadedSeg.cFrom, blend, layerFade);
        applyBarsSegFade(fadedSeg.cTo, blend, layerFade);
        scratchVerts.clear();
        scratchIndices.clear();
        renderSegment(fadedSeg, scratchShape, scratchInterpHeights, colorBlendOffset, bc.closedShape, blend);
        if (segPtr->segKind == CachedSegmentKind::Line) {
          if (!scratchVerts.empty()) {
            device->drawVertices(iota::rhi::PrimitiveTopology::TriangleStrip, scratchVerts);
            if (stats) stats->drawCalls += 1;
          }
        } else if (!scratchVerticesEmpty()) {
          device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
          if (stats) stats->drawCalls += 1;
        }
      }
    }
  }

  bool scratchVerticesEmpty() const noexcept {
    return scratchVerts.empty() || scratchIndices.empty();
  }

  void renderParticlesElement(const iota::model::Project& project,
                              int compIdx,
                              int elemIdx,
                              const iota::model::Element& el,
                              iota::rhi::RenderTargetHandle currentTargetRt,
                              const iota::dsp::MVarEvalContext& mctx,
                              float layerFade,
                              RenderFrameStats* stats) {
    const int rid = el.runtimeId();
    auto& ps = particleSystems[rid];

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);

    const ParticleStaticConfig& pc = getOrBuildParticleConfig(compIdx, elemIdx, el);
    ParticleSimConfig cfg = pc.baseCfg;
    if (pc.hasEmitRateMVar) {
      cfg.emitRateMultiplier = std::max(0.0f, mvarEval.evaluateScalar(
          iota::dsp::MVarEvaluator::makeKey(rid, "measureEmitRate"),
          pc.emitRateMVar,
          mctx));
    } else {
      cfg.emitRateMultiplier = 1.0f;
    }
    cfg.overallSpeedMultiplier = std::max(0.0f, 1.0f + mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "MeasureOverallSpeed"),
        pc.overallSpeedMVar,
        mctx));
    if (pc.hasPhysTimeMVar) {
      cfg.physicsTimeFactor = std::clamp(
          mvarEval.evaluateScalar(iota::dsp::MVarEvaluator::makeKey(rid, "measurePhysicsTime"),
                                  pc.physTimeMVar,
                                  mctx),
          0.0f, 30.0f);
    } else {
      cfg.physicsTimeFactor = 1.0f;
    }

    // Optional LayerMask GPU-to-64x64 sampling when emitterType == LayerMask
    std::span<const EmitterSamplePoint> layerSamplesSpan{};
    if (cfg.emitterType == ParticleEmitterType::LayerMask && emitterSampleRt) {
      auto& cachedSamples = cachedEmitterSamples[rid];
      const std::string_view layerUri = pc.emitterLayer;
      const auto layerRef = parseCompositionRef(layerUri);
      const bool sampleCanvasBelow = layerUri.empty() ||
          (layerRef && (*layerRef <= 0 || *layerRef >= static_cast<int>(compTargets.size()) || *layerRef == compIdx));
      iota::rhi::TextureHandle srcLayerTex{};
      bool srcLayerIsFbo = true;
      if (sampleCanvasBelow) {
        srcLayerTex = captureCanvasSnapshot(currentTargetRt, stats);
        srcLayerIsFbo = true;
      } else {
        const auto resolvedLayer = resolveTextureUri(project, layerUri);
        srcLayerTex = resolvedLayer.tex;
        srcLayerIsFbo = resolvedLayer.isFbo;
      }
      if (srcLayerTex) {
        device->bindRenderTarget(emitterSampleRt, 64, 64);
        device->clear(0.0f, 0.0f, 0.0f, 0.0f);
        drawQuadWithBufferShader(srcLayerTex,
                                 makeOrthoProjView(64, 64),
                                 {0.0f, 0.0f, 64.0f, 64.0f},
                                 0xFFFFFFFFu,
                                 iota::core::BlendMode::Opaque,
                                 srcLayerIsFbo,
                                 stats);
        int sw = 0, sh = 0;
        const bool gotPixels = mctx.isExporting
            ? device->readRenderTargetRgba(emitterSampleRt, sw, sh, emitterSampleRgba, true)
            : device->readRenderTargetRgbaAsync(emitterSampleRt, sw, sh, emitterSampleRgba, true);
        if (gotPixels && sw == 64 && sh == 64 && emitterSampleRgba.size() == 64u * 64u * 4u) {
          cachedSamples.clear();
          for (int sy = 0; sy < 64; ++sy) {
            for (int sx = 0; sx < 64; ++sx) {
              const size_t idx = static_cast<size_t>((sy * 64 + sx) * 4);
              const uint8_t cr = emitterSampleRgba[idx + 0];
              const uint8_t cg = emitterSampleRgba[idx + 1];
              const uint8_t cb = emitterSampleRgba[idx + 2];
              const uint8_t ca = emitterSampleRgba[idx + 3];
              if (ca > 24 && (static_cast<int>(cr) + cg + cb) > 36) {
                cachedSamples.push_back({
                    (static_cast<float>(sx) + 0.5f) / 64.0f,
                    (static_cast<float>(sy) + 0.5f) / 64.0f,
                    cr, cg, cb, ca,
                });
              }
            }
          }
        }
        device->bindRenderTarget(currentTargetRt, width, height);
      }
      layerSamplesSpan = cachedSamples;
    }

    ps.step(cfg, rect, width, height, mctx.dt, layerSamplesSpan, &workerPool);
    if (stats) {
      stats->activeParticles += ps.activeCount();
      stats->activeAuxParticles += ps.auxCount();
    }

    const ResolvedTexture sprite = (cfg.shapeType == ParticleShapeType::Sprite)
                                       ? resolveTextureUri(project, pc.customImage)
                                       : ResolvedTexture{texWhite, 1, 1, true};

    auto blend = pc.blend;
    if (layerFade < 0.999f && blend == iota::core::BlendMode::Opaque) {
      blend = iota::core::BlendMode::Alpha;
    }
    const bool sortBackToFront =
        (blend == iota::core::BlendMode::Alpha || blend == iota::core::BlendMode::PreMulAlpha) &&
        (cfg.camera3DEnabled || cfg.perspectiveDepth > 0.0f);

    ps.buildInstances(cfg, rect, width, height, sortBackToFront, scratchInstances);

    if (!scratchInstances.empty()) {
      const float premulRgb = (blend == iota::core::BlendMode::Add ||
                               blend == iota::core::BlendMode::Screen ||
                               blend == iota::core::BlendMode::PreMulAlpha)
                                  ? 1.0f
                                  : 0.0f;
      const float flipV = (cfg.shapeType == ParticleShapeType::Sprite && sprite.isFbo) ? 1.0f : 0.0f;
      device->setBlendMode(blend);
      device->useShader(shParticleInstanced);
      device->setUniformMat4(shParticleInstanced, "u_projView", makeOrthoProjView(width, height));
      device->setUniformFloat(shParticleInstanced, "u_flipV", flipV);
      device->bindTexture(0, sprite.tex);
      device->setUniformInt(shParticleInstanced, "u_texture", 0);
      device->setUniformInt(shParticleInstanced, "u_particleShape", static_cast<int>(cfg.shapeType));
      device->setUniformFloat(shParticleInstanced, "u_feather", cfg.feather);
      device->setUniformFloat(shParticleInstanced, "u_premulRgb", premulRgb);
      device->setUniformFloat(shParticleInstanced, "u_hdrGain", evalElementHdrGain(el, mctx));
      device->setUniformFloat(shParticleInstanced, "u_layerFade", std::clamp(layerFade, 0.0f, 1.0f));
      const float activeGlowSize =
          (cfg.shapeType == ParticleShapeType::GlowSphere && cfg.glowOpacity > 1e-4f) ? cfg.glowSize : 1.0f;
      device->setUniformFloat(shParticleInstanced, "u_glowSize", activeGlowSize);
      device->setUniformFloat(shParticleInstanced, "u_glowOpacity", cfg.glowOpacity);
      device->setUniformFloat(shParticleInstanced, "u_glowFeather", cfg.glowFeather);
      device->drawQuadInstanced(scratchInstances);
      if (stats) stats->drawCalls += 1;
    }
  }

  void renderParticleFormElement(const iota::model::Project& project,
                                 int compIdx,
                                 int elemIdx,
                                 const iota::model::Element& el,
                                 const iota::dsp::MVarEvalContext& mctx,
                                 float layerFade,
                                 RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    auto& cache = particleFormCaches[rid];

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const float layerRotRad = computeTotalRotationRadians(layout);

    ParticleFormLayoutConfig layoutCfg;
    layoutCfg.distribution = particleFormDistributionFromString(getStringViewCI(p, "distribution", "Grid"));
    layoutCfg.gridX = getIntCI(p, "gridX", 32);
    layoutCfg.gridY = getIntCI(p, "gridY", 1);
    layoutCfg.gridZ = getIntCI(p, "gridZ", 32);
    layoutCfg.particleCount = getIntCI(p, "particleCount", 4096);
    layoutCfg.sizeX = getFloatCI(p, "sizeX", 520.0f);
    layoutCfg.sizeY = getFloatCI(p, "sizeY", 260.0f);
    layoutCfg.sizeZ = getFloatCI(p, "sizeZ", 520.0f);
    layoutCfg.spacing = getFloatCI(p, "spacing", 1.0f);
    layoutCfg.torusMinorRadius = getFloatCI(p, "torusMinorRadius", 0.35f);
    layoutCfg.boxSurfaceOnly = getBoolCI(p, "boxSurfaceOnly", false);
    layoutCfg.meshVerticesOnly = asciiEqualsIgnoreCase(getStringViewCI(p, "meshSampleMode", "Surface"), "Vertices");
    layoutCfg.randomness = getFloatCI(p, "randomness", 0.0f);
    layoutCfg.seed = getIntCI(p, "seed", 1337);
    layoutCfg.color = getColorArgbCI(p, "particleColor", {115, 215, 255, 255});
    layoutCfg.opacity = std::clamp(getFloatCI(p, "particleOpacity", 0.90f), 0.0f, 1.0f);

    std::span<const uint8_t> meshBytes;
    if (layoutCfg.distribution == ParticleFormDistribution::Mesh) {
      const std::string meshUri = getStringCI(p, "meshAsset", "");
      if (!meshUri.empty()) {
        if (meshUri.rfind("local:", 0) == 0) {
          const std::string assetName = meshUri.substr(6);
          if (auto it = project.localAssets.find(assetName); it != project.localAssets.end()) {
            meshBytes = it->second;
          }
        } else {
          auto fit = meshFileCache.find(meshUri);
          if (fit == meshFileCache.end()) {
            std::vector<uint8_t> loaded;
            std::ifstream f(iota::core::pathFromUtf8(meshUri), std::ios::binary);
            if (f) {
              loaded.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            }
            fit = meshFileCache.emplace(meshUri, std::move(loaded)).first;
          }
          meshBytes = fit->second;
        }
      }
      layoutCfg.meshContentHash = hashBytesFnv1a(meshBytes);
    }

    cache.rebuildIfNeeded(layoutCfg, meshBytes);
    const auto& instances = cache.instances();
    if (instances.empty()) {
      return;
    }

    if (stats) {
      stats->activeParticles += static_cast<uint32_t>(instances.size());
    }

    auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Add"));
    if (layerFade < 0.999f && blend == iota::core::BlendMode::Opaque) {
      blend = iota::core::BlendMode::Alpha;
    }
    const float premulRgb = (blend == iota::core::BlendMode::Add ||
                             blend == iota::core::BlendMode::Screen ||
                             blend == iota::core::BlendMode::PreMulAlpha)
                                ? 1.0f
                                : 0.0f;

    ParticleShapeType shapeType = particleShapeTypeFromString(getStringViewCI(p, "particleShape", "GlowSphere"));
    if (shapeType == ParticleShapeType::Sprite) {
      shapeType = ParticleShapeType::GlowSphere;
    }
    const float feather = std::clamp(getFloatCI(p, "feather", 0.45f), 0.02f, 1.0f);

    // Evaluate MVar audio modulations via shared MVarEvaluator (zero CPU layout rebuilds)
    const float modDisplace = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureDisplaceStrength"),
        p.getMVar("measureDisplaceStrength"), mctx);
    const float modSize = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureParticleSize"),
        p.getMVar("measureParticleSize"), mctx);
    const float modColorMix = std::clamp(mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureParticleColor"),
        p.getMVar("measureParticleColor"), mctx), 0.0f, 1.0f);
    const float modOpacity = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureParticleOpacity"),
        p.getMVar("measureParticleOpacity"), mctx);
    const float modNoiseScale = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureNoiseScale"),
        p.getMVar("measureNoiseScale"), mctx);
    const iota::core::Vec2 modOrbit = mvarEval.evaluateVec2(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureCameraOrbit"),
        p.getMVar("measureCameraOrbit"), mctx);

    const float particleSize = std::clamp(getFloatCI(p, "particleSize", 5.5f) + modSize, 0.3f, 80.0f);
    const float displaceStrength = std::clamp(getFloatCI(p, "displaceStrength", 48.0f) + modDisplace, 0.0f, 500.0f);
    const float noiseScale = std::clamp(getFloatCI(p, "noiseScale", 0.006f) + modNoiseScale, 0.0005f, 0.08f);
    const float animSpeed = std::clamp(getFloatCI(p, "animSpeed", 0.45f), 0.0f, 5.0f);
    const float timeOffset = getFloatCI(p, "timeOffset", 0.0f);

    const iota::core::ColorRgba col1 = layoutCfg.color;
    const iota::core::ColorRgba col2 = getColorArgbCI(p, "particleColor2", {255, 110, 210, 255});
    const float rF = (static_cast<float>(col1.r) + (static_cast<float>(col2.r) - static_cast<float>(col1.r)) * modColorMix) / 255.0f;
    const float gF = (static_cast<float>(col1.g) + (static_cast<float>(col2.g) - static_cast<float>(col1.g)) * modColorMix) / 255.0f;
    const float bF = (static_cast<float>(col1.b) + (static_cast<float>(col2.b) - static_cast<float>(col1.b)) * modColorMix) / 255.0f;
    const float aBase = (static_cast<float>(col1.a) + (static_cast<float>(col2.a) - static_cast<float>(col1.a)) * modColorMix) / 255.0f;
    const float finalOpacity = std::clamp(layoutCfg.opacity + modOpacity, 0.0f, 1.0f);
    const float aF = std::clamp(aBase * finalOpacity, 0.0f, 1.0f);

    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float camDist = std::clamp(getFloatCI(p, "cameraDistance", 680.0f), 80.0f, 4000.0f);
    const float fovDeg = std::clamp(getFloatCI(p, "perspectiveFov", 55.0f), 15.0f, 120.0f);
    const float camOrbitYaw = (getFloatCI(p, "cameraOrbitYaw", 24.0f) + modOrbit.x) * kDegToRad;
    const float camOrbitPitch = std::clamp(getFloatCI(p, "cameraOrbitPitch", 28.0f) + modOrbit.y, -89.0f, 89.0f) * kDegToRad;
    const float formRotX = getFloatCI(p, "formRotateX", 0.0f) * kDegToRad;
    const float formRotY = getFloatCI(p, "formRotateY", 0.0f) * kDegToRad;
    const float formRotZ = getFloatCI(p, "formRotateZ", 0.0f) * kDegToRad;

    const float minDim = static_cast<float>(std::max(1, std::min(width, height)));
    const float focalPx = (0.5f * minDim) / std::max(0.05f, std::tan(0.5f * fovDeg * kDegToRad));

    std::array<DisplacementFieldGpuData, kMaxDisplacementFields> fieldData{};
    std::array<std::string_view, kMaxDisplacementFields> fieldKeys{};
    std::array<const iota::model::PropertyEntry*, kMaxDisplacementFields> fieldEntries{};
    const int activeFieldCount = extractDisplacementFields(
        findPropCI(p, "displacementFields"), fieldData, &fieldKeys, &fieldEntries);

    // Apply per-field measureStrength MVar audio modulation
    for (int fi = 0; fi < activeFieldCount; ++fi) {
      const auto* fe = fieldEntries[static_cast<size_t>(fi)];
      if (!fe) continue;
      if (const auto* ms = fe->findChild("measureStrength")) {
        if (const auto* sv = std::get_if<std::string>(&ms->value); sv && !sv->empty() && sv->rfind("Nothing", 0) != 0) {
          const auto mvar = iota::model::parseMVarString(*sv);
          const float delta = mvarEval.evaluateScalar(
              iota::dsp::MVarEvaluator::makeKey(rid, fieldKeys[static_cast<size_t>(fi)]), mvar, mctx);
          auto& fd = fieldData[static_cast<size_t>(fi)];
          if (fd.a[0] > 1.5f && fd.a[0] < 2.5f) {
            fd.a[1] = std::clamp(fd.a[1] + delta, -500.0f, 500.0f);  // RadialWave amplitude
          } else {
            fd.a[1] = std::clamp(fd.a[1] + delta, 0.0f, 500.0f);     // Noise / Attractor strength
          }
        }
      }
    }

    static constexpr const char* kFieldUniformA[kMaxDisplacementFields] = {
        "u_pfFieldA[0]", "u_pfFieldA[1]", "u_pfFieldA[2]", "u_pfFieldA[3]",
        "u_pfFieldA[4]", "u_pfFieldA[5]", "u_pfFieldA[6]", "u_pfFieldA[7]"};
    static constexpr const char* kFieldUniformB[kMaxDisplacementFields] = {
        "u_pfFieldB[0]", "u_pfFieldB[1]", "u_pfFieldB[2]", "u_pfFieldB[3]",
        "u_pfFieldB[4]", "u_pfFieldB[5]", "u_pfFieldB[6]", "u_pfFieldB[7]"};
    static constexpr const char* kFieldUniformC[kMaxDisplacementFields] = {
        "u_pfFieldC[0]", "u_pfFieldC[1]", "u_pfFieldC[2]", "u_pfFieldC[3]",
        "u_pfFieldC[4]", "u_pfFieldC[5]", "u_pfFieldC[6]", "u_pfFieldC[7]"};

    device->setBlendMode(blend);
    device->useShader(shParticleForm);
    device->setUniformMat4(shParticleForm, "u_projView", makeOrthoProjView(width, height));
    device->setUniformVec2(shParticleForm, "u_layerCenter", rect.centerX(), rect.centerY());
    device->setUniformVec2(shParticleForm, "u_layerScale", layout.scale.x, layout.scale.y);
    device->setUniformFloat(shParticleForm, "u_layerRot", layerRotRad);
    device->setUniformVec3(shParticleForm, "u_formRotate", formRotX, formRotY, formRotZ);
    device->setUniformFloat(shParticleForm, "u_camOrbitYaw", camOrbitYaw);
    device->setUniformFloat(shParticleForm, "u_camOrbitPitch", camOrbitPitch);
    device->setUniformFloat(shParticleForm, "u_camDist", camDist);
    device->setUniformFloat(shParticleForm, "u_focalPx", focalPx);
    device->setUniformFloat(shParticleForm, "u_particleSize", particleSize);
    device->setUniformVec4(shParticleForm, "u_particleColor", rF, gF, bF, aF);
    device->setUniformFloat(shParticleForm, "u_displaceStrength", displaceStrength);
    device->setUniformFloat(shParticleForm, "u_noiseScale", noiseScale);
    device->setUniformFloat(shParticleForm, "u_time", static_cast<float>(mctx.totalTimeSec));
    device->setUniformFloat(shParticleForm, "u_animSpeed", animSpeed);
    device->setUniformFloat(shParticleForm, "u_timeOffset", timeOffset);
    device->setUniformInt(shParticleForm, "u_pfFieldCount", activeFieldCount);
    for (int fi = 0; fi < activeFieldCount; ++fi) {
      const auto& fd = fieldData[static_cast<size_t>(fi)];
      device->setUniformVec4(shParticleForm, kFieldUniformA[fi], fd.a[0], fd.a[1], fd.a[2], fd.a[3]);
      device->setUniformVec4(shParticleForm, kFieldUniformB[fi], fd.b[0], fd.b[1], fd.b[2], fd.b[3]);
      device->setUniformVec4(shParticleForm, kFieldUniformC[fi], fd.c[0], fd.c[1], fd.c[2], fd.c[3]);
    }

    device->bindTexture(0, texWhite);
    device->setUniformInt(shParticleForm, "u_texture", 0);

    // Optional Source Layer Map (Image or Composition texture sampled in kParticleFormVert)
    const bool srcEnabledProp = getBoolCI(p, "sourceMapEnabled", false);
    const std::string srcUri = getStringCI(p, "sourceMapImage", "");
    bool srcActive = false;
    ResolvedTexture srcTex{texWhite, 1, 1, false};
    if (srcEnabledProp && !srcUri.empty() && !asciiEqualsIgnoreCase(srcUri, "composition:0")) {
      const int compRefIdx = iota::model::resolveCompositionRefIndex(project, srcUri);
      if (compRefIdx != compIdx) {
        srcTex = resolveTextureUri(project, srcUri);
        if (srcTex.tex && srcTex.texW > 0 && srcTex.texH > 0) {
          srcActive = true;
        }
      }
    }
    device->bindTexture(1, srcActive ? srcTex.tex : texWhite);
    device->setUniformInt(shParticleForm, "u_sourceMap", 1);
    device->setUniformFloat(shParticleForm, "u_srcEnabled", srcActive ? 1.0f : 0.0f);
    if (srcActive) {
      auto parseSourceChannel = [](std::string_view s) noexcept -> float {
        if (asciiEqualsIgnoreCase(s, "Alpha")) return 1.0f;
        if (asciiEqualsIgnoreCase(s, "Luminance")) return 2.0f;
        if (asciiEqualsIgnoreCase(s, "LumaTimesAlpha")) return 3.0f;
        return 0.0f;
      };
      const iota::core::Vec2 mapScale = p.getVec2("sourceMapScale", {1.0f, 1.0f});
      const iota::core::Vec2 mapOffset = p.getVec2("sourceMapOffset", {0.0f, 0.0f});
      const bool flipX = getBoolCI(p, "sourceMapFlipX", false);
      const bool flipY = getBoolCI(p, "sourceMapFlipY", false);
      const bool keepAspect = getBoolCI(p, "sourceMapKeepAspect", true);
      const bool wrapRepeat = asciiEqualsIgnoreCase(getStringViewCI(p, "sourceMapWrap", "Clamp"), "Repeat");

      float aspectAdjX = 1.0f;
      float aspectAdjY = 1.0f;
      if (keepAspect && srcTex.texW > 0 && srcTex.texH > 0) {
        const float formW = std::max(1.0f, layoutCfg.sizeX);
        const float formH = std::max(1.0f,
            (layoutCfg.distribution == ParticleFormDistribution::Grid && layoutCfg.gridY <= 1)
                ? layoutCfg.sizeZ
                : layoutCfg.sizeY);
        const float formAspect = formW / formH;
        const float texAspect = static_cast<float>(srcTex.texW) / static_cast<float>(srcTex.texH);
        if (formAspect > texAspect) {
          aspectAdjX = formAspect / texAspect;
        } else {
          aspectAdjY = texAspect / formAspect;
        }
      }

      const float colorMix = std::clamp(getFloatCI(p, "sourceColorMix", 1.0f), 0.0f, 1.0f);
      const float depthDisp = std::clamp(getFloatCI(p, "sourceDepthDisplacement", 0.0f), -400.0f, 400.0f);
      const float opCh = parseSourceChannel(getStringViewCI(p, "sourceOpacityChannel", "Alpha"));
      const float opStrength = std::clamp(getFloatCI(p, "sourceOpacityStrength", 1.0f), 0.0f, 1.0f);
      const float visCh = parseSourceChannel(getStringViewCI(p, "sourceVisibilityChannel", "LumaTimesAlpha"));
      const float visThresh = std::clamp(getFloatCI(p, "sourceVisibilityThreshold", 0.05f), 0.0f, 1.0f);
      const float szCh = parseSourceChannel(getStringViewCI(p, "sourceSizeChannel", "None"));
      const float szMin = std::clamp(getFloatCI(p, "sourceSizeMin", 0.25f), 0.0f, 4.0f);
      const float szMax = std::clamp(getFloatCI(p, "sourceSizeMax", 1.75f), 0.0f, 4.0f);
      const float szInv = getBoolCI(p, "sourceSizeInvert", false) ? 1.0f : 0.0f;

      device->setUniformVec4(shParticleForm, "u_srcScaleOffset", mapScale.x, mapScale.y, mapOffset.x, mapOffset.y);
      device->setUniformVec4(shParticleForm, "u_srcFlags",
                             flipX ? 1.0f : 0.0f, flipY ? 1.0f : 0.0f,
                             srcTex.isFbo ? 1.0f : 0.0f, wrapRepeat ? 1.0f : 0.0f);
      device->setUniformVec4(shParticleForm, "u_srcAspectColor", aspectAdjX, aspectAdjY, colorMix, depthDisp);
      device->setUniformVec4(shParticleForm, "u_srcOpVis", opCh, opStrength, visCh, visThresh);
      device->setUniformVec4(shParticleForm, "u_srcSize", szCh, szMin, szMax, szInv);
    }
    const bool dofEnabled = getBoolCI(p, "dofEnabled", false);
    const float dofFocusDist = std::clamp(getFloatCI(p, "dofFocusDistance", camDist), 80.0f, 4000.0f);
    const float dofFocusRange = std::clamp(getFloatCI(p, "dofFocusRange", 220.0f), 10.0f, 2000.0f);
    const float dofMaxBlur = dofEnabled ? std::clamp(getFloatCI(p, "dofMaxBlur", 0.75f), 0.0f, 1.0f) : 0.0f;
    const float dofBokehExpand = std::clamp(getFloatCI(p, "dofBokehExpand", 1.2f), 0.0f, 3.0f);
    device->setUniformVec4(shParticleForm, "u_dofParams", dofFocusDist, dofFocusRange, dofMaxBlur, dofBokehExpand);

    // Per-particle GPU FFT Spectrum Audio React + Shell Clamp + Rim Focus
    device->bindTexture(2, spectrumTex ? spectrumTex : texBlack);
    device->setUniformInt(shParticleForm, "u_spectrumTex", 2);
    const std::string_view arModeStr = getStringViewCI(p, "audioReactMode", "Off");
    float arMode = 0.0f;
    if (asciiEqualsIgnoreCase(arModeStr, "RadialInward")) arMode = 1.0f;
    else if (asciiEqualsIgnoreCase(arModeStr, "RadialOutward")) arMode = 2.0f;
    else if (asciiEqualsIgnoreCase(arModeStr, "RadialBoth")) arMode = 3.0f;
    const float arStrength = std::clamp(getFloatCI(p, "audioReactStrength", 0.0f), 0.0f, 500.0f);
    const float arFreqRange = std::clamp(getFloatCI(p, "audioReactFreqRange", 0.65f), 0.1f, 1.0f);
    const float arHarmonic = std::clamp(getFloatCI(p, "audioReactHarmonicWarp", 0.35f), 0.0f, 2.0f);
    device->setUniformVec4(shParticleForm, "u_audioReact", arMode, arStrength, arFreqRange, arHarmonic);

    const float clampRad = getBoolCI(p, "displaceClampRadius", false) ? 1.0f : 0.0f;
    const float rimFocus = std::clamp(getFloatCI(p, "rimFocus", 0.0f), 0.0f, 1.0f);
    const float arSym = getBoolCI(p, "audioReactSymmetry", true) ? 1.0f : 0.0f;
    device->setUniformVec4(shParticleForm, "u_shellParams", clampRad, rimFocus, arSym, 0.0f);

    device->setUniformInt(shParticleForm, "u_particleShape", static_cast<int>(shapeType));
    device->setUniformFloat(shParticleForm, "u_feather", feather);
    device->setUniformFloat(shParticleForm, "u_premulRgb", premulRgb);
    device->setUniformFloat(shParticleForm, "u_hdrGain", evalElementHdrGain(el, mctx));
    device->setUniformFloat(shParticleForm, "u_layerFade", std::clamp(layerFade, 0.0f, 1.0f));
    const float glowSize = (shapeType == ParticleShapeType::GlowSphere) ? 2.6f : 1.0f;
    device->setUniformFloat(shParticleForm, "u_glowSize", glowSize);
    device->setUniformFloat(shParticleForm, "u_glowOpacity", 0.38f);
    device->setUniformFloat(shParticleForm, "u_glowFeather", 0.85f);

    device->drawQuadInstanced(instances);
    if (stats) stats->drawCalls += 1;
  }

  void renderTextElement(const iota::model::Project& project,
                         int compIdx,
                         int elemIdx,
                         const iota::model::Element& el,
                         const iota::audio::AudioEngine& audio,
                         const FrameTiming& timing,
                         const iota::dsp::MVarEvalContext& mctx,
                         float layerFade,
                         RenderFrameStats* stats) {
    const auto& p = el.props;
    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(width, height, rect.centerX(), rect.centerY(), angleRad);

    TextTokenContext tctx;
    tctx.timeCurrentSec = timing.isExporting ? mctx.trackPositionSec : audio.currentTimeSeconds();
    tctx.durationSec = audio.durationSeconds();
    tctx.artist = audio.currentArtist();
    tctx.title = audio.currentTitle();
    tctx.album = audio.currentAlbum();
    tctx.fps = timing.fpsStat;
    tctx.frameTimeMs = timing.dt * 1000.0f;
    tctx.flushCount = stats ? stats->drawCalls : 0;
    tctx.rtSwitchCount = stats ? stats->compositionsRendered : 0;

    std::string pattern = getStringCI(p, "text", "{ArtistAndTitle}");
    if (el.type == iota::model::ElementType::AppLogo) {
      pattern = "{MarkedArtistAndTitle}";
    } else if (el.type == iota::model::ElementType::StatText && pattern.empty()) {
      pattern = "{Fps} FPS";
    }
    const std::string resolved = expandTextTokens(pattern, tctx);
    const float resScale = static_cast<float>(std::min(width, height)) / 720.0f;
    const float fontSizePx = std::max(10.0f, static_cast<float>(getIntCI(p, "fontSize", 32)) * resScale);
    auto col = getColorArgbCI(p, "color", {255, 255, 255, 255});
    auto scaleAlphaU8 = [layerFade](uint8_t a) noexcept -> uint8_t {
      return static_cast<uint8_t>(std::clamp(std::lround(static_cast<float>(a) * layerFade), 0l, 255l));
    };
    col.a = scaleAlphaU8(col.a);
    const std::string face = getStringCI(p, "typeFace", "internal_2");

    TextStyle style;
    style.weight = fontWeightFromString(getStringCI(p, "fontWeight", "Default"));
    style.italic = getBoolCI(p, "fontItalic", false);
    style.alignment = textAlignmentFromString(getStringCI(p, "textAlign", "Center"));
    style.wordWrap = getBoolCI(p, "wordWrap", false);
    style.letterSpacingPx = getFloatCI(p, "letterSpacing", 0.0f) * resScale;
    style.lineSpacing = std::clamp(getFloatCI(p, "lineSpacing", 1.0f), 0.5f, 3.0f);
    style.outlineWidthPx = std::max(0.0f, getFloatCI(p, "outlineWidth", 0.0f)) * resScale;
    style.outlineColor = getColorArgbCI(p, "outlineColor", {0, 0, 0, 255});
    style.outlineColor.a = scaleAlphaU8(style.outlineColor.a);
    const auto shOff = p.getVec2("shadowOffset", {0.0f, 0.0f});
    style.shadowOffsetPx = {shOff.x * resScale, shOff.y * resScale};
    style.shadowColor = getColorArgbCI(p, "shadowColor", {0, 0, 0, 180});
    style.shadowColor.a = scaleAlphaU8(style.shadowColor.a);
    style.localAssets = &project.localAssets;

    scratchVerts.clear();
    scratchIndices.clear();
    const auto tex = fontCache.buildTextQuads(face, resolved, fontSizePx, rect, col, style, scratchVerts, scratchIndices);
    if (tex && !scratchVerticesEmpty()) {
      auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "PreMulAlpha"));
      if (layerFade < 0.999f && blend == iota::core::BlendMode::Opaque) {
        blend = iota::core::BlendMode::Alpha;
      }
      device->setBlendMode(blend);
      device->useShader(shBuffer);
      device->setUniformMat4(shBuffer, "u_projView", projView);
      device->bindTexture(0, tex);
      device->setUniformInt(shBuffer, "u_texture", 0);
      device->setUniformFloat(shBuffer, "u_hdrGain", evalElementHdrGain(el, mctx));
      device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
      if (stats) stats->drawCalls += 1;
    }
  }

  void renderBlurEffect(const iota::model::Project& project,
                        int compIdx,
                        int elemIdx,
                        const iota::model::Element& el,
                        iota::rhi::RenderTargetHandle currentTargetRt,
                        const iota::dsp::MVarEvalContext& mctx,
                        float layerFade,
                        RenderFrameStats* stats) {
    const auto& p = el.props;
    const int srcIdx = getIntCI(p, "sourceCompositionIndex", 1);
    const bool useCanvasBelow =
        (srcIdx <= 0 || srcIdx >= static_cast<int>(compTargets.size()) || srcIdx == compIdx);

    const iota::rhi::TextureHandle srcTex = useCanvasBelow
        ? captureCanvasSnapshot(currentTargetRt, stats)
        : device->renderTargetColorTexture(compTargets[static_cast<size_t>(srcIdx)]);
    const int rid = el.runtimeId();
    const float baseBlurRadius = getFloatCI(p, "blurRadius", 1.5f);
    const float reactiveBlur = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureBlurRadius"),
        p.getMVar("measureBlurRadius"),
        mctx);
    const float blurRadius = std::clamp(baseBlurRadius + reactiveBlur, 0.0f, 12.0f);
    const float blurMult = std::clamp(getFloatCI(p, "blurMultiplier", 4.0f), 0.25f, 12.0f);
    const float resScale = static_cast<float>(std::min(width, height)) / 720.0f;
    const float radiusPx = blurRadius * blurMult * resScale * 3.0f;

    const std::string blurType = getStringCI(p, "blurType", "DualKawase");
    const float blurAngle = getFloatCI(p, "blurAngle", 0.0f);
    const auto blurCenter = p.getVec2("blurCenter", {0.5f, 0.5f});

    auto [blurredTex, blurredIsFbo] =
        runBlurPipeline(srcTex, true, blurType, radiusPx, blurAngle, blurCenter, stats);

    // Restore composition render target
    device->bindRenderTarget(currentTargetRt, width, height);

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), computeTotalRotationRadians(layout));

    const std::string maskUri = getStringCI(p, "MaskImage", "");
    const bool maskActive = isMaskUriActive(maskUri);
    const ResolvedTexture maskTex = maskActive
                                        ? resolveTextureUri(project, maskUri)
                                        : ResolvedTexture{texWhite, 2, 2, true};
    const std::string maskMode = getStringCI(p, "maskMode", "Transparency");
    const std::string maskSpace = getStringCI(p, "maskSpace", "LocalUV");

    const auto contentBlend = iota::core::blendModeFromString(getStringCI(p, "blendModeContent", "Add"));
    const auto elemBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Add"));

    auto drawLayer = [&](iota::rhi::TextureHandle tex,
                         bool isFbo,
                         iota::core::Vec2 layerScale,
                         iota::core::ColorRgba tint,
                         iota::core::ColorRgba color2Add,
                         iota::core::BlendMode blend,
                         bool invertMask,
                         float layerHdrGain) {
      if (layerScale.x <= 0.001f || layerScale.y <= 0.001f) {
        return;
      }
      applyLayerFadeToColorAndBlend(tint, blend, layerFade);
      const float hw = rect.width() * 0.5f * layerScale.x;
      const float hh = rect.height() * 0.5f * layerScale.y;
      const iota::core::RectF r{rect.centerX() - hw, rect.centerY() - hh, rect.centerX() + hw, rect.centerY() + hh};
      scratchVerts.clear();
      scratchIndices.clear();
      appendQuadVertices(r, tint.toPackedAbgrU32(), isFbo, scratchVerts, scratchIndices);

      device->setBlendMode(blend);
      device->useShader(shFxLight);
      device->setUniformMat4(shFxLight, "u_projView", projView);
      device->bindTexture(0, tex);
      device->setUniformInt(shFxLight, "u_texture", 0);
      bindMaskUniforms(shFxLight, 1, maskTex, maskActive, isFbo, maskMode, maskSpace, blend, invertMask);
      device->setUniformVec4(shFxLight,
                             "Color2",
                             color2Add.r / 255.0f,
                             color2Add.g / 255.0f,
                             color2Add.b / 255.0f,
                             color2Add.a / 255.0f);
      device->setUniformFloat(shFxLight, "saturation", 1.0f);
      device->setUniformFloat(shFxLight, "u_hdrGain", layerHdrGain);
      device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
      if (stats) stats->drawCalls += 1;
    };

    const float hdrGain = evalElementHdrGain(el, mctx);
    const auto mainCol = getColorArgbCI(p, "color", {0, 0, 0, 255});
    const iota::core::ColorRgba zeroColor2{0, 0, 0, 0};
    if (getBoolCI(p, "showUnblurredContentUnder", false)) {
      drawLayer(srcTex, true, {1.0f, 1.0f}, {255, 255, 255, 255}, zeroColor2, contentBlend, true, 1.0f);
    }

    const std::array<std::pair<const char*, const char*>, 3> blurLayers = {{
        {"1layerScale", "1layerColor"},
        {"2layerScale", "2layerColor"},
        {"3layerScale", "3layerColor"},
    }};
    for (const auto& [sKey, cKey] : blurLayers) {
      const auto ls = p.getVec2(sKey, {0.0f, 0.0f});
      const auto lc = getColorArgbCI(p, cKey, {255, 255, 255, 255});
      drawLayer(blurredTex, blurredIsFbo, ls, lc, mainCol, elemBlend, false, hdrGain);
    }

    if (getBoolCI(p, "showUnblurredContent", true)) {
      drawLayer(srcTex, true, {1.0f, 1.0f}, {255, 255, 255, 255}, zeroColor2, contentBlend, false, 1.0f);
    }
  }

  void renderRgbSplitEffect(const iota::model::Project& project,
                            int compIdx,
                            int elemIdx,
                            const iota::model::Element& el,
                            iota::rhi::RenderTargetHandle currentTargetRt,
                            const iota::dsp::MVarEvalContext& mctx,
                            float layerFade,
                            RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const std::string targetUri = getStringCI(p, "targetImage", "composition:1");
    const auto compRef = parseCompositionRef(targetUri);
    const bool useCanvasBelow = targetUri.empty() ||
        (compRef && (*compRef <= 0 || *compRef >= static_cast<int>(compTargets.size()) || *compRef == compIdx));

    ResolvedTexture target{};
    if (useCanvasBelow) {
      target.tex = captureCanvasSnapshot(currentTargetRt, stats);
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
      device->bindRenderTarget(currentTargetRt, width, height);
    } else {
      target = resolveTextureUri(project, targetUri);
    }

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), computeTotalRotationRadians(layout));

    const auto baseCol = getColorArgbCI(p, "color", {255, 255, 255, 255});
    auto mainCol = baseCol;
    auto elemBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "PreMulAlpha"));
    applyLayerFadeToColorAndBlend(mainCol, elemBlend, layerFade);

    auto contentCol = baseCol;
    auto contentBlend = iota::core::blendModeFromString(getStringCI(p, "blendModeContent", "Add"));
    applyLayerFadeToColorAndBlend(contentCol, contentBlend, layerFade);

    if (getBoolCI(p, "showUnblurredContentUnder", false)) {
      drawQuadWithBufferShader(target.tex, projView, rect, contentCol.toPackedAbgrU32(), contentBlend, target.isFbo, stats);
    }

    const float mult = mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "splitMultiplier"),
        p.getMVar("splitMultiplier", iota::model::MVariableFloat::constant(1.5f)),
        mctx);
    const auto amt = mvarEval.evaluateVec2(
        iota::dsp::MVarEvaluator::makeKey(rid, "splitAmount"),
        p.getMVar("splitAmount"),
        mctx);

    const auto c0 = getColorArgbCI(p, "splitColor0", {255, 0, 0, 255});
    const auto c1 = getColorArgbCI(p, "splitColor1", {0, 255, 0, 255});
    const auto c2 = getColorArgbCI(p, "splitColor2", {0, 0, 255, 255});

    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, mainCol.toPackedAbgrU32(), target.isFbo, scratchVerts, scratchIndices);

    device->setBlendMode(elemBlend);
    device->useShader(shRgbSplit);
    device->setUniformMat4(shRgbSplit, "u_projView", projView);
    device->bindTexture(0, target.tex);
    device->setUniformInt(shRgbSplit, "u_texture", 0);
    device->setUniformVec2(shRgbSplit, "dirAmount", amt.x * mult, amt.y * mult);
    device->setUniformVec3(shRgbSplit, "splitColor0", c0.r / 255.0f, c0.g / 255.0f, c0.b / 255.0f);
    device->setUniformVec3(shRgbSplit, "splitColor1", c1.r / 255.0f, c1.g / 255.0f, c1.b / 255.0f);
    device->setUniformVec3(shRgbSplit, "splitColor2", c2.r / 255.0f, c2.g / 255.0f, c2.b / 255.0f);
    device->setUniformFloat(shRgbSplit, "u_hdrGain", evalElementHdrGain(el, mctx));
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;

    if (getBoolCI(p, "showUnblurredContent", true)) {
      drawQuadWithBufferShader(target.tex, projView, rect, contentCol.toPackedAbgrU32(), contentBlend, target.isFbo, stats);
    }
  }

  void renderMotionBlurEffect(const iota::model::Project& project,
                              int compIdx,
                              int elemIdx,
                              const iota::model::Element& el,
                              iota::rhi::RenderTargetHandle currentTargetRt,
                              const iota::dsp::MVarEvalContext& mctx,
                              float layerFade,
                              RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const std::string targetUri = getStringCI(p, "TargetImage", "composition:1");
    const auto compRef = parseCompositionRef(targetUri);
    const bool useCanvasBelow = targetUri.empty() ||
        (compRef && (*compRef <= 0 || *compRef >= static_cast<int>(compTargets.size()) || *compRef == compIdx));

    ResolvedTexture target{};
    if (useCanvasBelow) {
      target.tex = captureCanvasSnapshot(currentTargetRt, stats);
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
      device->bindRenderTarget(currentTargetRt, width, height);
    } else {
      target = resolveTextureUri(project, targetUri);
    }

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), angleRad);

    const auto baseCol = getColorArgbCI(p, "color", {255, 255, 255, 255});
    auto mainCol = baseCol;
    auto elemBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "PreMulAlpha"));
    applyLayerFadeToColorAndBlend(mainCol, elemBlend, layerFade);

    auto contentCol = baseCol;
    auto contentBlend = iota::core::blendModeFromString(getStringCI(p, "blendModeContent", "Add"));
    applyLayerFadeToColorAndBlend(contentCol, contentBlend, layerFade);

    if (getBoolCI(p, "showUnblurredContentUnder", false)) {
      drawQuadWithBufferShader(target.tex, projView, rect, contentCol.toPackedAbgrU32(), contentBlend, target.isFbo, stats);
    }

    const float mult = std::max(0.0f, mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "blurAmountMultiplier"),
        p.getMVar("blurAmountMultiplier", iota::model::MVariableFloat::constant(1.0f)),
        mctx));

    const auto* motionSrcProp = findPropCI(p, "motionSource");
    const std::string motionSrcKind =
        motionSrcProp && std::get_if<std::string>(&motionSrcProp->value)
            ? std::get<std::string>(motionSrcProp->value)
            : std::string("EffectTransform");

    const float shutterAngle = std::clamp(getFloatCI(p, "shutterAngle", 180.0f), 0.0f, 720.0f);
    const float shutterPhase = std::clamp(getFloatCI(p, "shutterPhase", 0.0f), -0.5f, 0.5f);
    const int blurSamples = std::clamp(getIntCI(p, "blurSamples", 24), 4, 64);
    const auto blurCenter = p.getVec2("blurCenter", {0.5f, 0.5f});

    iota::core::Vec2 posAmt{};
    iota::core::Vec2 scaleAmt{};
    float rotAmt = 0.0f;

    const bool useTransform = asciiEqualsIgnoreCase(motionSrcKind, "EffectTransform") ||
                              asciiEqualsIgnoreCase(motionSrcKind, "Hybrid");
    const bool useManual = asciiEqualsIgnoreCase(motionSrcKind, "Manual");
    const bool useTemporal = asciiEqualsIgnoreCase(motionSrcKind, "Temporal") ||
                             asciiEqualsIgnoreCase(motionSrcKind, "Hybrid");

    if (useTransform) {
      if (auto prevIt = motionBlurPrevTransforms.find(rid); prevIt != motionBlurPrevTransforms.end()) {
        const auto& prev = prevIt->second;
        const float dx = (rect.centerX() - prev.centerX) / static_cast<float>(std::max(1, width));
        const float dyScreen = (rect.centerY() - prev.centerY) / static_cast<float>(std::max(1, height));
        const float dyUv = target.isFbo ? -dyScreen : dyScreen;
        const float dsx = (rect.width() - prev.width) / std::max(1.0f, prev.width);
        const float dsy = (rect.height() - prev.height) / std::max(1.0f, prev.height);
        const float dRot = wrapAngleDiffPi(angleRad - prev.angleRad);
        const float shutterScale =
            (shutterAngle / 360.0f) * ((1.0f / 60.0f) / std::max(mctx.dt, 1.0f / 500.0f)) * mult;

        posAmt.x = std::clamp(dx * shutterScale, -0.35f, 0.35f);
        posAmt.y = std::clamp(dyUv * shutterScale, -0.35f, 0.35f);
        scaleAmt.x = std::clamp(dsx * shutterScale, -0.60f, 0.60f);
        scaleAmt.y = std::clamp(dsy * shutterScale, -0.60f, 0.60f);
        rotAmt = std::clamp(dRot * shutterScale, -1.5f, 1.5f);
      }
      motionBlurPrevTransforms[rid] =
          MotionBlurPrevTransform{rect.centerX(), rect.centerY(), rect.width(), rect.height(), angleRad};
    } else if (useManual) {
      const bool hasStudioManual = (findPropCI(p, "manualDirectional") != nullptr) ||
                                   (findPropCI(p, "manualZoom") != nullptr) ||
                                   (findPropCI(p, "manualSpin") != nullptr);
      if (hasStudioManual) {
        const float dirRad = getFloatCI(p, "manualAngle", 0.0f) * kPi / 180.0f;
        const float manualDir = getFloatCI(p, "manualDirectional", 0.0f);
        const float manualZoom = getFloatCI(p, "manualZoom", 0.08f);
        const float manualSpin = getFloatCI(p, "manualSpin", 0.0f);
        posAmt.x = std::cos(dirRad) * manualDir * mult;
        posAmt.y = std::sin(dirRad) * manualDir * mult;
        scaleAmt = {manualZoom * mult, manualZoom * mult};
        rotAmt = (manualSpin * kPi / 180.0f) * mult;
      } else if (motionSrcProp != nullptr) {
        // Legacy preset Manual child MVars (posBlurAmount neutral at {0.5, 0.5}, scaleBlurAmount signed)
        auto readChildMVar = [&](std::string_view k, iota::core::Vec2 def) {
          if (const auto* child = motionSrcProp->findChild(k)) {
            if (const auto* sv = std::get_if<std::string>(&child->value)) {
              return iota::model::parseMVarString(*sv, iota::model::MVariableFloat::constant2(def.x, def.y));
            }
          }
          return iota::model::MVariableFloat::constant2(def.x, def.y);
        };
        const auto manualPos = mvarEval.evaluateVec2(
            iota::dsp::MVarEvaluator::makeKey(rid, "motionManualPos"),
            readChildMVar("posBlurAmount", {0.5f, 0.5f}),
            mctx);
        const auto manualScale = mvarEval.evaluateVec2(
            iota::dsp::MVarEvaluator::makeKey(rid, "motionManualScale"),
            readChildMVar("scaleBlurAmount", {0.0f, 0.0f}),
            mctx);
        posAmt = {(manualPos.x - 0.5f) * mult, (manualPos.y - 0.5f) * mult};
        scaleAmt = {manualScale.x * mult, manualScale.y * mult};
      }
      posAmt.x = std::clamp(posAmt.x, -0.45f, 0.45f);
      posAmt.y = std::clamp(posAmt.y, -0.45f, 0.45f);
      scaleAmt.x = std::clamp(scaleAmt.x, -0.75f, 0.75f);
      scaleAmt.y = std::clamp(scaleAmt.y, -0.75f, 0.75f);
      rotAmt = std::clamp(rotAmt, -2.0f, 2.0f);
    }

    if (useTemporal) {
      auto& hist = temporalBlurHistories[rid];
      for (int k = 0; k < 2; ++k) {
        if (!hist.rt[k]) {
          hist.rt[k] = device->createRenderTarget(width, height, iota::rhi::TextureFilter::Linear, workingFormat);
        }
      }
      const float trailDecayMs = std::clamp(getFloatCI(p, "trailDecayMs", 120.0f), 0.0f, 2500.0f);
      const float tauSec = (trailDecayMs * mult) / 1000.0f;
      const float keepFactor = (!hist.initialized || tauSec < 1e-4f)
          ? 0.0f
          : std::clamp(std::exp(-std::max(mctx.dt, 0.0f) / tauSec), 0.0f, 0.985f);

      const std::string blendStr = getStringCI(p, "trailBlend", "Mix");
      int trailBlendInt = 0;
      if (asciiEqualsIgnoreCase(blendStr, "Lighten")) trailBlendInt = 1;
      else if (asciiEqualsIgnoreCase(blendStr, "Screen")) trailBlendInt = 2;

      const int writeIdx = 1 - hist.readIdx;
      device->bindRenderTarget(hist.rt[writeIdx], width, height);
      device->setBlendMode(iota::core::BlendMode::Opaque);
      device->useShader(shTemporalBlur);
      device->bindTexture(0, target.tex);
      device->setUniformInt(shTemporalBlur, "u_currentTex", 0);
      device->bindTexture(1, device->renderTargetColorTexture(hist.rt[hist.readIdx]));
      device->setUniformInt(shTemporalBlur, "u_historyTex", 1);
      device->setUniformFloat(shTemporalBlur, "u_keepFactor", keepFactor);
      device->setUniformFloat(shTemporalBlur, "u_currFlipY", target.isFbo ? 0.0f : 1.0f);
      device->setUniformInt(shTemporalBlur, "u_trailBlend", trailBlendInt);
      device->drawFullscreenQuad();
      if (stats) stats->drawCalls += 1;

      hist.readIdx = writeIdx;
      hist.initialized = true;
      target.tex = device->renderTargetColorTexture(hist.rt[hist.readIdx]);
      target.isFbo = true;
      device->bindRenderTarget(currentTargetRt, width, height);
    }

    const float aspect = static_cast<float>(std::max(1, width)) / static_cast<float>(std::max(1, height));
    const float centerV = target.isFbo ? std::clamp(1.0f - blurCenter.y, 0.0f, 1.0f) : std::clamp(blurCenter.y, 0.0f, 1.0f);

    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, mainCol.toPackedAbgrU32(), target.isFbo, scratchVerts, scratchIndices);

    device->setBlendMode(elemBlend);
    device->useShader(shMotionBlur);
    device->setUniformMat4(shMotionBlur, "u_projView", projView);
    device->bindTexture(0, target.tex);
    device->setUniformInt(shMotionBlur, "u_texture", 0);
    device->setUniformVec2(shMotionBlur, "u_posAmount", posAmt.x, posAmt.y);
    device->setUniformVec2(shMotionBlur, "u_scaleAmount", scaleAmt.x, scaleAmt.y);
    device->setUniformFloat(shMotionBlur, "u_rotAmount", rotAmt);
    device->setUniformFloat(shMotionBlur, "u_shutterPhase", shutterPhase);
    device->setUniformVec2(shMotionBlur, "u_center", std::clamp(blurCenter.x, 0.0f, 1.0f), centerV);
    device->setUniformFloat(shMotionBlur, "u_aspect", aspect);
    device->setUniformInt(shMotionBlur, "u_samples", blurSamples);
    device->setUniformFloat(shMotionBlur, "u_hdrGain", evalElementHdrGain(el, mctx));
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;

    if (getBoolCI(p, "showUnblurredContent", false)) {
      drawQuadWithBufferShader(target.tex, projView, rect, contentCol.toPackedAbgrU32(), contentBlend, target.isFbo, stats);
    }
  }

  void renderShakeEffect(const iota::model::Project& project,
                         int compIdx,
                         int elemIdx,
                         const iota::model::Element& el,
                         iota::rhi::RenderTargetHandle currentTargetRt,
                         const iota::dsp::MVarEvalContext& mctx,
                         float layerFade,
                         RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const std::string targetUri = getStringCI(p, "TargetImage", "composition:0");
    const auto compRef = parseCompositionRef(targetUri);
    const bool useCanvasBelow = targetUri.empty() ||
        (compRef && (*compRef <= 0 || *compRef >= static_cast<int>(compTargets.size()) || *compRef == compIdx));

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), angleRad);
    auto mainCol = getColorArgbCI(p, "color", {255, 255, 255, 255});
    auto elemBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Opaque"));
    applyLayerFadeToColorAndBlend(mainCol, elemBlend, layerFade);

    const bool fullCoverage =
        (std::abs(angleRad) < 1e-4f && rect.left <= 0.5f && rect.top <= 0.5f &&
         rect.right >= static_cast<float>(width) - 0.5f &&
         rect.bottom >= static_cast<float>(height) - 0.5f);

    ResolvedTexture target{};
    if (useCanvasBelow) {
      if (elemBlend == iota::core::BlendMode::Opaque && fullCoverage && canvasSnapshotRt &&
          compIdx >= 0 && compIdx < static_cast<int>(compTargets.size()) &&
          currentTargetRt == compTargets[static_cast<size_t>(compIdx)]) {
        std::swap(compTargets[static_cast<size_t>(compIdx)], canvasSnapshotRt);
        currentTargetRt = compTargets[static_cast<size_t>(compIdx)];
        target.tex = device->renderTargetColorTexture(canvasSnapshotRt);
      } else {
        target.tex = captureCanvasSnapshot(currentTargetRt, stats);
      }
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
      device->bindRenderTarget(currentTargetRt, width, height);
    } else {
      target = resolveTextureUri(project, targetUri);
    }

    ShakeConfig cfg;
    cfg.style = shakeStyleFromString(getStringCI(p, "style", "Normal"));
    const float baseAmp = std::max(0.0f, getFloatCI(p, "amplitude", 0.35f));
    const float reactiveAmp = std::max(0.0f, mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureAmplitude"),
        p.getMVar("measureAmplitude"),
        mctx));
    cfg.amplitude = baseAmp + reactiveAmp;
    cfg.frequency = std::max(0.0f, getFloatCI(p, "frequency", 6.0f));
    cfg.stillness = std::clamp(getFloatCI(p, "stillness", 0.70f), 0.0f, 1.0f);
    cfg.twitchFreq = std::max(0.0f, getFloatCI(p, "twitchFreq", 2.0f));
    cfg.drift = std::clamp(getFloatCI(p, "drift", 0.30f), 0.0f, 1.0f);
    cfg.centerBias = std::max(0.0f, getFloatCI(p, "centerBias", 0.0f));
    cfg.zDist = std::clamp(getFloatCI(p, "zDist", 1.0f), 0.1f, 8.0f);
    cfg.phase = getFloatCI(p, "phase", 0.0f);
    cfg.seed = getFloatCI(p, "seed", 0.0f);
    cfg.still = getBoolCI(p, "still", false);
    cfg.octaves = std::clamp(getIntCI(p, "octaves", 3), 1, 10);

    cfg.xRandAmp = getFloatCI(p, "xRandAmp", 0.18f);
    cfg.xRandFreq = getFloatCI(p, "xRandFreq", 1.0f);
    cfg.xWaveAmp = getFloatCI(p, "xWaveAmp", 0.0f);
    cfg.xWaveFreq = getFloatCI(p, "xWaveFreq", 0.5f);
    cfg.xPhase = getFloatCI(p, "xPhase", 0.0f);
    cfg.yRandAmp = getFloatCI(p, "yRandAmp", 0.14f);
    cfg.yRandFreq = getFloatCI(p, "yRandFreq", 1.0f);
    cfg.yWaveAmp = getFloatCI(p, "yWaveAmp", 0.0f);
    cfg.yWaveFreq = getFloatCI(p, "yWaveFreq", 0.5f);
    cfg.yPhase = getFloatCI(p, "yPhase", 0.0f);
    cfg.zRandAmp = getFloatCI(p, "zRandAmp", 0.08f);
    cfg.zRandFreq = getFloatCI(p, "zRandFreq", 1.0f);
    cfg.zWaveAmp = getFloatCI(p, "zWaveAmp", 0.0f);
    cfg.zWaveFreq = getFloatCI(p, "zWaveFreq", 0.5f);
    cfg.zPhase = getFloatCI(p, "zPhase", 0.0f);
    cfg.tiltRandAmp = getFloatCI(p, "tiltRandAmp", 3.5f);
    cfg.tiltRandFreq = getFloatCI(p, "tiltRandFreq", 1.0f);
    cfg.tiltWaveAmp = getFloatCI(p, "tiltWaveAmp", 0.0f);
    cfg.tiltWaveFreq = getFloatCI(p, "tiltWaveFreq", 0.5f);
    cfg.tiltPhase = getFloatCI(p, "tiltPhase", 0.0f);
    cfg.twitchAmp = getFloatCI(p, "twitchAmp", 0.0f);

    cfg.redAmp = std::max(0.0f, getFloatCI(p, "redAmp", 1.0f));
    cfg.greenAmp = std::max(0.0f, getFloatCI(p, "greenAmp", 1.0f));
    cfg.blueAmp = std::max(0.0f, getFloatCI(p, "blueAmp", 1.0f));
    cfg.redPhase = getFloatCI(p, "redPhase", 0.0f);
    cfg.greenPhase = getFloatCI(p, "greenPhase", 0.0f);
    cfg.bluePhase = getFloatCI(p, "bluePhase", 0.0f);
    cfg.rgbRandomness = std::max(0.0f, getFloatCI(p, "rgbRandomness", 0.0f));
    cfg.rgbFrequency = std::max(0.0f, getFloatCI(p, "rgbFrequency", 2.0f));

    const bool moBlurOn = getBoolCI(p, "motionBlur", true);
    const float moBlurLen = std::clamp(getFloatCI(p, "moBlurLength", 0.65f), 0.0f, 4.0f);
    const float rgbPhase = std::clamp(getFloatCI(p, "rgbPhase", 0.0f), 0.0f, 1.0f);
    const float cropL = std::clamp(getFloatCI(p, "cropLeft", 0.0f), 0.0f, 0.45f);
    const float cropR = std::clamp(getFloatCI(p, "cropRight", 0.0f), 0.0f, 0.45f);
    const float cropT = std::clamp(getFloatCI(p, "cropTop", 0.0f), 0.0f, 0.45f);
    const float cropB = std::clamp(getFloatCI(p, "cropBottom", 0.0f), 0.0f, 0.45f);

    const double halfShutterSec = (moBlurOn && moBlurLen > 1e-4f)
                                      ? (0.5 * static_cast<double>(moBlurLen) / 60.0)
                                      : 0.0;
    const int samples = (moBlurOn && moBlurLen > 1e-4f && !cfg.still && cfg.amplitude > 1e-4f)
                            ? std::clamp(getIntCI(p, "blurSamples", 16), 4, 48)
                            : 1;

    const ShakeRgbPoses poses1 = evaluateCameraShakeRgb(cfg, mctx.totalTimeSec, rgbPhase);
    const ShakeRgbPoses poses0 =
        (halfShutterSec > 1e-6) ? evaluateCameraShakeRgb(cfg, mctx.totalTimeSec - halfShutterSec, rgbPhase) : poses1;
    const ShakeRgbPoses poses2 =
        (halfShutterSec > 1e-6) ? evaluateCameraShakeRgb(cfg, mctx.totalTimeSec + halfShutterSec, rgbPhase) : poses1;

    const int wrapX = static_cast<int>(shakeWrapModeFromString(getStringCI(p, "wrapX", "Reflect")));
    const int wrapY = static_cast<int>(shakeWrapModeFromString(getStringCI(p, "wrapY", "Reflect")));
    const float aspect = static_cast<float>(std::max(1, width)) / static_cast<float>(std::max(1, height));
    const float ySign = target.isFbo ? -1.0f : 1.0f;

    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, mainCol.toPackedAbgrU32(), target.isFbo, scratchVerts, scratchIndices);

    device->setBlendMode(elemBlend);
    device->useShader(shShake);
    device->setUniformMat4(shShake, "u_projView", projView);
    device->bindTexture(0, target.tex);
    device->setUniformInt(shShake, "u_texture", 0);
    device->setUniformVec4(shShake, "u_pose0", poses0.g.offsetX, poses0.g.offsetY * ySign, poses0.g.zDist, poses0.g.tiltRad);
    device->setUniformVec4(shShake, "u_pose1", poses1.g.offsetX, poses1.g.offsetY * ySign, poses1.g.zDist, poses1.g.tiltRad);
    device->setUniformVec4(shShake, "u_pose2", poses2.g.offsetX, poses2.g.offsetY * ySign, poses2.g.zDist, poses2.g.tiltRad);
    device->setUniformInt(shShake, "u_splitChannels", poses1.splitChannels ? 1 : 0);
    if (poses1.splitChannels) {
      device->setUniformVec4(shShake, "u_poseR0", poses0.r.offsetX, poses0.r.offsetY * ySign, poses0.r.zDist, poses0.r.tiltRad);
      device->setUniformVec4(shShake, "u_poseR1", poses1.r.offsetX, poses1.r.offsetY * ySign, poses1.r.zDist, poses1.r.tiltRad);
      device->setUniformVec4(shShake, "u_poseR2", poses2.r.offsetX, poses2.r.offsetY * ySign, poses2.r.zDist, poses2.r.tiltRad);
      device->setUniformVec4(shShake, "u_poseB0", poses0.b.offsetX, poses0.b.offsetY * ySign, poses0.b.zDist, poses0.b.tiltRad);
      device->setUniformVec4(shShake, "u_poseB1", poses1.b.offsetX, poses1.b.offsetY * ySign, poses1.b.zDist, poses1.b.tiltRad);
      device->setUniformVec4(shShake, "u_poseB2", poses2.b.offsetX, poses2.b.offsetY * ySign, poses2.b.zDist, poses2.b.tiltRad);
    }
    if (target.isFbo) {
      device->setUniformVec4(shShake, "u_crop", cropL, cropR, cropB, cropT);
    } else {
      device->setUniformVec4(shShake, "u_crop", cropL, cropR, cropT, cropB);
    }
    device->setUniformFloat(shShake, "u_aspect", aspect);
    device->setUniformInt(shShake, "u_wrapX", wrapX);
    device->setUniformInt(shShake, "u_wrapY", wrapY);
    device->setUniformInt(shShake, "u_samples", samples);
    device->setUniformFloat(shShake, "u_hdrGain", evalElementHdrGain(el, mctx));
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  void renderTwitchEffect(const iota::model::Project& project,
                          int compIdx,
                          int elemIdx,
                          const iota::model::Element& el,
                          iota::rhi::RenderTargetHandle currentTargetRt,
                          const iota::dsp::MVarEvalContext& mctx,
                          float layerFade,
                          RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const std::string targetUri = getStringCI(p, "TargetImage", "composition:0");
    const auto compRef = parseCompositionRef(targetUri);
    const bool useCanvasBelow = targetUri.empty() ||
        (compRef && (*compRef <= 0 || *compRef >= static_cast<int>(compTargets.size()) || *compRef == compIdx));

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), angleRad);
    auto mainCol = getColorArgbCI(p, "color", {255, 255, 255, 255});
    auto elemBlend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Opaque"));
    applyLayerFadeToColorAndBlend(mainCol, elemBlend, layerFade);

    const bool fullCoverage =
        (std::abs(angleRad) < 1e-4f && rect.left <= 0.5f && rect.top <= 0.5f &&
         rect.right >= static_cast<float>(width) - 0.5f &&
         rect.bottom >= static_cast<float>(height) - 0.5f);

    auto isActiveMVar = [](const iota::model::MVariableFloat& mv) {
      for (const auto& s : mv.slots) {
        if (!s.measureWhat.empty() && !asciiEqualsIgnoreCase(s.measureWhat, "Nothing")) {
          return true;
        }
      }
      return false;
    };
    auto evalOpDrive = [&](const char* key) -> float {
      if (findPropCI(p, key) == nullptr) {
        return -1.0f;
      }
      const auto mv = p.getMVar(key);
      if (!isActiveMVar(mv)) {
        return -1.0f;
      }
      return std::max(0.0f, mvarEval.evaluateScalar(
          iota::dsp::MVarEvaluator::makeKey(rid, key), mv, mctx));
    };

    TwitchConfig cfg;
    const float baseAmount = std::max(0.0f, getFloatCI(p, "amount", 0.0f));
    const float reactiveAmount = std::max(0.0f, mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureAmount"),
        p.getMVar("measureAmount"),
        mctx));
    cfg.amount = baseAmount + reactiveAmount;

    cfg.enableSlide = getBoolCI(p, "enableSlide", true);
    cfg.enableScale = getBoolCI(p, "enableScale", true);
    cfg.enableLight = getBoolCI(p, "enableLight", true);
    cfg.enableColor = getBoolCI(p, "enableColor", false);
    cfg.enableBlur = getBoolCI(p, "enableBlur", true);
    cfg.enableSlice = getBoolCI(p, "enableSlice", false);

    cfg.slideDrive = evalOpDrive("measureSlide");
    cfg.scaleDrive = evalOpDrive("measureScale");
    cfg.lightDrive = evalOpDrive("measureLight");
    cfg.colorDrive = evalOpDrive("measureColor");
    cfg.blurDrive = evalOpDrive("measureBlur");
    cfg.sliceDrive = evalOpDrive("measureSlice");

    auto effOpDrive = [&](bool enabled, float overrideVal) {
      if (!enabled) return 0.0f;
      return std::max(0.0f, (overrideVal >= 0.0f) ? overrideVal : cfg.amount);
    };
    const float maxOpDrive = std::max({
        effOpDrive(cfg.enableSlide, cfg.slideDrive),
        effOpDrive(cfg.enableScale, cfg.scaleDrive),
        effOpDrive(cfg.enableLight, cfg.lightDrive),
        effOpDrive(cfg.enableColor, cfg.colorDrive),
        effOpDrive(cfg.enableBlur, cfg.blurDrive),
        effOpDrive(cfg.enableSlice, cfg.sliceDrive),
    });

    const float hdrGain = evalElementHdrGain(el, mctx);
    if (useCanvasBelow && elemBlend == iota::core::BlendMode::Opaque && fullCoverage &&
        maxOpDrive <= 1e-6f && mainCol.r == 255 && mainCol.g == 255 &&
        mainCol.b == 255 && mainCol.a == 255 && std::abs(hdrGain - 1.0f) <= 1e-5f) {
      twitchPrevPoses[rid] = TwitchPose{};
      return;
    }

    ResolvedTexture target{};
    if (useCanvasBelow) {
      if (elemBlend == iota::core::BlendMode::Opaque && fullCoverage && canvasSnapshotRt &&
          compIdx >= 0 && compIdx < static_cast<int>(compTargets.size()) &&
          currentTargetRt == compTargets[static_cast<size_t>(compIdx)]) {
        std::swap(compTargets[static_cast<size_t>(compIdx)], canvasSnapshotRt);
        currentTargetRt = compTargets[static_cast<size_t>(compIdx)];
        target.tex = device->renderTargetColorTexture(canvasSnapshotRt);
      } else {
        target.tex = captureCanvasSnapshot(currentTargetRt, stats);
      }
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
      device->bindRenderTarget(currentTargetRt, width, height);
    } else {
      target = resolveTextureUri(project, targetUri);
    }

    const float baseSpeed = std::max(0.1f, getFloatCI(p, "speed", 12.0f));
    const float reactiveSpeed = std::max(0.0f, mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "measureSpeed"),
        p.getMVar("measureSpeed"),
        mctx));
    cfg.speed = baseSpeed + reactiveSpeed;

    cfg.mode = twitchModeFromString(getStringCI(p, "twitchMode", "Random"));
    cfg.threshold = std::clamp(getFloatCI(p, "threshold", 0.45f), 0.0f, 0.95f);
    cfg.randomSeed = getFloatCI(p, "randomSeed", 0.0f);
    cfg.timePhase = getFloatCI(p, "timePhase", 0.0f);

    cfg.slideAmount = std::max(0.0f, getFloatCI(p, "slideAmount", 0.22f));
    cfg.slideDirection = twitchSlideDirectionFromString(getStringCI(p, "slideDirection", "Both"));
    cfg.slideAngle = getFloatCI(p, "slideAngle", 90.0f);
    cfg.slideRandomness = std::clamp(getFloatCI(p, "slideRandomness", 1.0f), 0.0f, 1.0f);
    cfg.slideRgbSplit = std::max(0.0f, getFloatCI(p, "slideRgbSplit", 0.35f));
    cfg.slideRgbAngle = getFloatCI(p, "slideRgbAngle", 0.0f);
    cfg.slideRgbAutoAngle = getBoolCI(p, "slideRgbAutoAngle", true);

    cfg.scaleAmount = std::max(0.0f, getFloatCI(p, "scaleAmount", 0.18f));
    cfg.scaleDirection = twitchScaleDirectionFromString(getStringCI(p, "scaleDirection", "ZoomIn"));
    cfg.scaleRotation = getFloatCI(p, "scaleRotation", 3.0f);
    cfg.scaleRandomness = std::clamp(getFloatCI(p, "scaleRandomness", 1.0f), 0.0f, 1.0f);

    cfg.lightAmount = std::max(0.0f, getFloatCI(p, "lightAmount", 0.55f));
    cfg.lightBehavior = twitchLightBehaviorFromString(getStringCI(p, "lightBehavior", "Brighten"));
    cfg.lightRandomness = std::clamp(getFloatCI(p, "lightRandomness", 1.0f), 0.0f, 1.0f);

    cfg.colorAmount = std::clamp(getFloatCI(p, "colorAmount", 0.55f), 0.0f, 1.0f);
    cfg.colorMode = twitchColorModeFromString(getStringCI(p, "colorMode", "HueShift"));
    cfg.colorRandomness = std::clamp(getFloatCI(p, "colorRandomness", 1.0f), 0.0f, 1.0f);

    cfg.blurAmount = std::max(0.0f, getFloatCI(p, "blurAmount", 0.35f));
    cfg.blurDirection = twitchBlurDirectionFromString(getStringCI(p, "blurDirection", "Directional"));
    cfg.blurAngle = getFloatCI(p, "blurAngle", 0.0f);
    cfg.blurRandomness = std::clamp(getFloatCI(p, "blurRandomness", 1.0f), 0.0f, 1.0f);

    cfg.sliceAmount = std::clamp(getFloatCI(p, "sliceAmount", 0.25f), 0.0f, 1.0f);
    cfg.sliceCount = std::clamp(getIntCI(p, "sliceCount", 18), 2, 96);
    cfg.sliceRgbSplit = std::max(0.0f, getFloatCI(p, "sliceRgbSplit", 0.40f));
    cfg.sliceRandomness = std::clamp(getFloatCI(p, "sliceRandomness", 1.0f), 0.0f, 1.0f);

    const bool moBlurOn = getBoolCI(p, "motionBlur", true);
    const float moBlurLen = std::clamp(getFloatCI(p, "moBlurLength", 0.65f), 0.0f, 4.0f);
    const double halfShutterSec = (moBlurOn && moBlurLen > 1e-4f)
                                      ? (0.5 * static_cast<double>(moBlurLen) / 60.0)
                                      : 0.0;

    TwitchFrameState tw = evaluateTwitch(cfg, mctx.totalTimeSec, halfShutterSec);
    if (moBlurOn && moBlurLen > 1e-4f) {
      if (const auto prevIt = twitchPrevPoses.find(rid); prevIt != twitchPrevPoses.end()) {
        const float effSlideRand = (cfg.mode == TwitchMode::Direct) ? 0.0f : cfg.slideRandomness;
        const float effScaleRand = (cfg.mode == TwitchMode::Direct) ? 0.0f : cfg.scaleRandomness;
        const float wSlide = 0.5f * std::clamp(moBlurLen, 0.0f, 3.0f) * (1.0f - effSlideRand);
        const float wScale = 0.5f * std::clamp(moBlurLen, 0.0f, 3.0f) * (1.0f - effScaleRand);
        const TwitchPose& prev = prevIt->second;
        const float dx = tw.pose1.slideX - prev.slideX;
        const float dy = tw.pose1.slideY - prev.slideY;
        const float ds = tw.pose1.scale - prev.scale;
        const float dt = tw.pose1.tiltRad - prev.tiltRad;
        tw.pose0.slideX -= dx * wSlide;
        tw.pose2.slideX += dx * wSlide;
        tw.pose0.slideY -= dy * wSlide;
        tw.pose2.slideY += dy * wSlide;
        tw.pose0.scale = std::max(0.2f, tw.pose0.scale - ds * wScale);
        tw.pose2.scale = std::max(0.2f, tw.pose2.scale + ds * wScale);
        tw.pose0.tiltRad -= dt * wScale;
        tw.pose2.tiltRad += dt * wScale;
      }
      twitchPrevPoses[rid] = tw.pose1;
    }

    const bool hasMotionDelta =
        (halfShutterSec > 1e-6) &&
        (std::abs(tw.pose2.slideX - tw.pose0.slideX) > 1e-5f ||
         std::abs(tw.pose2.slideY - tw.pose0.slideY) > 1e-5f ||
         std::abs(tw.pose2.scale - tw.pose0.scale) > 1e-5f ||
         std::abs(tw.pose2.tiltRad - tw.pose0.tiltRad) > 1e-5f);
    const bool hasBlurActive = (tw.blurRadius > 1e-5f) || hasMotionDelta;
    const int samples = hasBlurActive ? std::clamp(getIntCI(p, "blurSamples", 12), 4, 32) : 1;

    const int wrapX = static_cast<int>(shakeWrapModeFromString(getStringCI(p, "wrapX", "Reflect")));
    const int wrapY = static_cast<int>(shakeWrapModeFromString(getStringCI(p, "wrapY", "Reflect")));
    const float aspect = static_cast<float>(std::max(1, width)) / static_cast<float>(std::max(1, height));
    const float ySign = target.isFbo ? -1.0f : 1.0f;

    const auto lightTint = getColorArgbCI(p, "lightTint", {255, 255, 255, 255});
    const float lightVignette = std::clamp(getFloatCI(p, "lightVignette", 0.20f), 0.0f, 1.0f);
    const auto colorTint = getColorArgbCI(p, "colorTint", {255, 70, 180, 255});
    const float colorSat = std::clamp(getFloatCI(p, "colorSaturation", 1.35f), 0.0f, 2.5f);

    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, mainCol.toPackedAbgrU32(), target.isFbo, scratchVerts, scratchIndices);

    device->setBlendMode(elemBlend);
    device->useShader(shTwitch);
    device->setUniformMat4(shTwitch, "u_projView", projView);
    device->bindTexture(0, target.tex);
    device->setUniformInt(shTwitch, "u_texture", 0);
    device->setUniformVec4(shTwitch, "u_pose0", tw.pose0.slideX, tw.pose0.slideY * ySign, tw.pose0.scale, tw.pose0.tiltRad);
    device->setUniformVec4(shTwitch, "u_pose1", tw.pose1.slideX, tw.pose1.slideY * ySign, tw.pose1.scale, tw.pose1.tiltRad);
    device->setUniformVec4(shTwitch, "u_pose2", tw.pose2.slideX, tw.pose2.slideY * ySign, tw.pose2.scale, tw.pose2.tiltRad);
    device->setUniformVec2(shTwitch, "u_rgbSplit", tw.rgbSplitX, tw.rgbSplitY * ySign);
    device->setUniformVec4(shTwitch, "u_lightParams", tw.lightDelta, lightVignette, 0.0f, 0.0f);
    device->setUniformVec4(shTwitch, "u_lightTint",
                           static_cast<float>(lightTint.r) / 255.0f,
                           static_cast<float>(lightTint.g) / 255.0f,
                           static_cast<float>(lightTint.b) / 255.0f,
                           static_cast<float>(lightTint.a) / 255.0f);
    device->setUniformVec4(shTwitch, "u_colorParams",
                           tw.colorMix,
                           tw.colorHueShift,
                           colorSat,
                           static_cast<float>(static_cast<int>(cfg.colorMode)));
    device->setUniformVec4(shTwitch, "u_colorTint",
                           static_cast<float>(colorTint.r) / 255.0f,
                           static_cast<float>(colorTint.g) / 255.0f,
                           static_cast<float>(colorTint.b) / 255.0f,
                           static_cast<float>(colorTint.a) / 255.0f);
    device->setUniformVec4(shTwitch, "u_blurParams",
                           tw.blurRadius,
                           tw.blurDirX,
                           tw.blurDirY * ySign,
                           static_cast<float>(static_cast<int>(cfg.blurDirection)));
    device->setUniformVec4(shTwitch, "u_sliceParams",
                           tw.sliceStrength,
                           static_cast<float>(cfg.sliceCount),
                           tw.sliceSeed,
                           tw.sliceRgbSplit);
    device->setUniformFloat(shTwitch, "u_aspect", aspect);
    device->setUniformInt(shTwitch, "u_wrapX", wrapX);
    device->setUniformInt(shTwitch, "u_wrapY", wrapY);
    device->setUniformInt(shTwitch, "u_samples", samples);
    device->setUniformInt(shTwitch, "u_colorSwapDir", tw.colorSwapDir);
    device->setUniformFloat(shTwitch, "u_hdrGain", hdrGain);
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  void renderMirrorEffect(const iota::model::Project& project,
                          int compIdx,
                          int elemIdx,
                          const iota::model::Element& el,
                          iota::rhi::RenderTargetHandle currentTargetRt,
                          const iota::dsp::MVarEvalContext& mctx,
                          float layerFade,
                          RenderFrameStats* stats) {
    const auto& p = el.props;
    const std::string targetUri = getStringCI(p, "TargetImage", "composition:1");
    const auto compRef = parseCompositionRef(targetUri);
    const bool useCanvasBelow = targetUri.empty() ||
        (compRef && (*compRef <= 0 || *compRef >= static_cast<int>(compTargets.size()) || *compRef == compIdx));

    ResolvedTexture target{};
    if (useCanvasBelow) {
      target.tex = captureCanvasSnapshot(currentTargetRt, stats);
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
      device->bindRenderTarget(currentTargetRt, width, height);
    } else {
      target = resolveTextureUri(project, targetUri);
    }
    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), computeTotalRotationRadians(layout));

    auto mainCol = getColorArgbCI(p, "color", {255, 255, 255, 255});
    auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "PreMulAlpha"));
    applyLayerFadeToColorAndBlend(mainCol, blend, layerFade);
    const uint32_t abgr = mainCol.toPackedAbgrU32();
    const std::string mode = getStringCI(p, "mirrorMode", "Horizontal");
    const bool flip = getBoolCI(p, "flipMirror", false);

    const float vTop = target.isFbo ? 1.0f : 0.0f;
    const float vBot = target.isFbo ? 0.0f : 1.0f;
    const float vMid = 0.5f;

    scratchVerts.clear();
    scratchIndices.clear();
    auto pushUvQuad = [&](iota::core::RectF q, float u0, float v0, float u1, float v1) {
      const uint32_t b = static_cast<uint32_t>(scratchVerts.size());
      scratchVerts.push_back({q.left, q.top, 0.0f, abgr, u0, v0});
      scratchVerts.push_back({q.right, q.top, 0.0f, abgr, u1, v0});
      scratchVerts.push_back({q.right, q.bottom, 0.0f, abgr, u1, v1});
      scratchVerts.push_back({q.left, q.bottom, 0.0f, abgr, u0, v1});
      scratchIndices.push_back(b + 0);
      scratchIndices.push_back(b + 1);
      scratchIndices.push_back(b + 2);
      scratchIndices.push_back(b + 0);
      scratchIndices.push_back(b + 2);
      scratchIndices.push_back(b + 3);
    };

    const float cx = rect.centerX();
    const float cy = rect.centerY();
    const float ua = flip ? 0.0f : 1.0f;
    const float ub = 0.5f;
    const float va = flip ? vBot : vTop;
    const float vb = vMid;
    if (mode == "Vertical") {
      pushUvQuad({rect.left, rect.top, rect.right, cy}, 0.0f, va, 1.0f, vb);
      pushUvQuad({rect.left, cy, rect.right, rect.bottom}, 0.0f, vb, 1.0f, va);
    } else if (mode == "HorizontalAndVertical") {
      pushUvQuad({rect.left, rect.top, cx, cy}, ua, va, ub, vb);
      pushUvQuad({cx, rect.top, rect.right, cy}, ub, va, ua, vb);
      pushUvQuad({rect.left, cy, cx, rect.bottom}, ua, vb, ub, va);
      pushUvQuad({cx, cy, rect.right, rect.bottom}, ub, vb, ua, va);
    } else {
      pushUvQuad({rect.left, rect.top, cx, rect.bottom}, ua, vTop, ub, vBot);
      pushUvQuad({cx, rect.top, rect.right, rect.bottom}, ub, vTop, ua, vBot);
    }

    device->setBlendMode(blend);
    device->useShader(shBuffer);
    device->setUniformMat4(shBuffer, "u_projView", projView);
    device->bindTexture(0, target.tex);
    device->setUniformInt(shBuffer, "u_texture", 0);
    device->setUniformFloat(shBuffer, "u_hdrGain", 1.0f);
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  void renderCustomShaderElement(const iota::model::Project& project,
                                 int compIdx,
                                 int elemIdx,
                                 const iota::model::Element& el,
                                 iota::rhi::RenderTargetHandle sourceCanvasRt,
                                 iota::rhi::RenderTargetHandle drawTargetRt,
                                 const iota::dsp::MVarEvalContext& mctx,
                                 float layerFade,
                                 RenderFrameStats* stats) {
    const auto& p = el.props;
    const std::string targetUri = getStringCI(p, "TargetImage", "composition:1");
    const auto compRef = parseCompositionRef(targetUri);
    const int stableRef = iota::model::resolveCompositionRefIndex(project, targetUri);
    const bool useCanvasBelow =
        (compRef && *compRef <= 0) ||
        (stableRef >= 0 && stableRef == compIdx) ||
        (compRef && (*compRef >= static_cast<int>(compTargets.size()) || *compRef == compIdx));

    ResolvedTexture target{};
    if (activeCubemapFace >= 0) {
      target.tex = texBlack;
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
    } else if (useCanvasBelow) {
      target.tex = captureCanvasSnapshot(sourceCanvasRt, stats);
      target.texW = width;
      target.texH = height;
      target.isFbo = true;
      device->bindRenderTarget(drawTargetRt, width, height);
    } else {
      target = resolveTextureUri(project, targetUri);
    }
    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    const iota::core::RectF rect = computeElementRect(layout, width, height);
    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), computeTotalRotationRadians(layout));

    const std::string vsRaw = getStringCI(p, "shaderVertex", "");
    const std::string fsRaw = getStringCI(p, "shaderFragment", "");

    auto resolveShaderSource = [&](std::string_view raw, std::string& outErr) -> std::string {
      std::string_view trimmed = raw;
      while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) {
        trimmed.remove_prefix(1);
      }
      while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
        trimmed.remove_suffix(1);
      }
      if (trimmed.rfind("local:", 0) == 0) {
        const std::string assetName(trimmed.substr(6));
        const auto it = project.localAssets.find(assetName);
        if (it == project.localAssets.end()) {
          outErr = "Shader asset not found: " + std::string(trimmed);
          return {};
        }
        std::string src(stripUtf8BomSv(std::string_view(
            reinterpret_cast<const char*>(it->second.data()), it->second.size())));
        if (src.empty()) {
          outErr = "Shader asset is empty: " + std::string(trimmed);
          return {};
        }
        return src;
      }
      return std::string(stripUtf8BomSv(raw));
    };

    std::string resolveErr;
    const std::string vsSrc = resolveShaderSource(vsRaw, resolveErr);
    const std::string fsSrc = resolveErr.empty() ? resolveShaderSource(fsRaw, resolveErr) : std::string{};

    iota::rhi::ShaderHandle sh = shBuffer;
    const std::vector<ShaderParamSpec>* shaderParams = nullptr;
    bool usesFeedback = false;
    if (!resolveErr.empty()) {
      if (stats) stats->lastError = resolveErr;
    } else if (!fsSrc.empty()) {
      const std::string key = vsSrc + "\n---\n" + fsSrc;
      auto it = customShaders.find(key);
      if (it == customShaders.end()) {
        auto parsedParams = parseShaderParamAnnotations(fsSrc);
        if (!vsSrc.empty()) {
          for (auto& vp : parseShaderParamAnnotations(vsSrc)) {
            bool dup = false;
            for (const auto& fp : parsedParams) {
              if (fp.name == vp.name) {
                dup = true;
                break;
              }
            }
            if (!dup) parsedParams.push_back(std::move(vp));
          }
        }
        const bool fbUsed = (fsSrc.find("u_prevFrame") != std::string::npos);
        std::string err;
        auto created = device->createShader(adaptCustomGlslTo450(vsSrc, false),
                                            adaptCustomGlslTo450(fsSrc, true),
                                            &err);
        if (!created) {
          created = shBuffer;
          while (!err.empty() && err.back() == '\0') err.pop_back();
          if (err.empty()) err = "Custom shader compilation failed.";
          if (stats) stats->lastError = err;
          auto [insIt, ok] = customShaders.emplace(
              key, CachedCustomShader{created, std::move(err), std::move(parsedParams), fbUsed});
          (void)ok;
          shaderParams = &insIt->second.params;
          usesFeedback = insIt->second.usesFeedback;
        } else {
          auto [insIt, ok] = customShaders.emplace(
              key, CachedCustomShader{created, {}, std::move(parsedParams), fbUsed});
          (void)ok;
          shaderParams = &insIt->second.params;
          usesFeedback = insIt->second.usesFeedback;
        }
        sh = created;
      } else {
        sh = it->second.handle;
        shaderParams = &it->second.params;
        usesFeedback = it->second.usesFeedback;
        if (stats && !it->second.error.empty()) {
          stats->lastError = it->second.error;
        }
      }
    }

    // Resolve optional secondary textures u_texture1..3
    auto resolveExtraTex = [&](const char* propKey) -> iota::rhi::TextureHandle {
      const std::string uri = getStringCI(p, propKey, "");
      if (uri.empty()) return texWhite;
      if (asciiEqualsIgnoreCase(uri, "composition:0")) {
        const auto snapTex = captureCanvasSnapshot(sourceCanvasRt, stats);
        device->bindRenderTarget(drawTargetRt, width, height);
        return snapTex;
      }
      return resolveTextureUri(project, uri).tex;
    };
    const iota::rhi::TextureHandle extraTex1 = resolveExtraTex("TargetImage1");
    const iota::rhi::TextureHandle extraTex2 = resolveExtraTex("TargetImage2");
    const iota::rhi::TextureHandle extraTex3 = resolveExtraTex("TargetImage3");

    iota::core::ColorRgba shaderCol{255, 255, 255, 255};
    auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "PreMulAlpha"));
    applyLayerFadeToColorAndBlend(shaderCol, blend, layerFade);

    // Optional frame-to-frame feedback ping-pong FBO when shader declares u_prevFrame
    ShaderFeedbackState* fbState = nullptr;
    iota::rhi::TextureHandle prevFrameTex = texBlack;
    int writeFbIdx = 0;
    if (usesFeedback) {
      const int rid = el.runtimeId();
      const int fbKey = (rid >= 0) ? rid : (-(compIdx * 10000 + elemIdx + 1));
      fbState = &shaderFeedbackStates[fbKey];
      for (int k = 0; k < 2; ++k) {
        if (!fbState->rt[k]) {
          fbState->rt[k] = device->createRenderTarget(
              std::max(1, width), std::max(1, height), iota::rhi::TextureFilter::Linear, workingFormat);
          fbState->initialized = false;
        } else {
          int rw = 0, rh = 0;
          if (!device->renderTargetSize(fbState->rt[k], rw, rh) || rw != width || rh != height) {
            device->resizeRenderTarget(fbState->rt[k], std::max(1, width), std::max(1, height));
            fbState->initialized = false;
          }
        }
      }
      if (fbState->initialized) {
        prevFrameTex = device->renderTargetColorTexture(fbState->rt[fbState->readIdx]);
      }
      writeFbIdx = 1 - fbState->readIdx;
      device->bindRenderTarget(fbState->rt[writeFbIdx], width, height);
      device->clear(0.0f, 0.0f, 0.0f, 0.0f);
    }

    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, shaderCol.toPackedAbgrU32(), target.isFbo, scratchVerts, scratchIndices);

    device->setBlendMode(fbState != nullptr ? iota::core::BlendMode::Opaque : blend);
    device->useShader(sh);
    device->setUniformMat4(sh, "u_projView", projView);
    device->bindTexture(0, target.tex);
    device->setUniformInt(sh, "u_texture", 0);
    device->bindTexture(1, extraTex1);
    device->setUniformInt(sh, "u_texture1", 1);
    device->bindTexture(2, extraTex2);
    device->setUniformInt(sh, "u_texture2", 2);
    device->bindTexture(3, extraTex3);
    device->setUniformInt(sh, "u_texture3", 3);
    device->bindTexture(4, spectrumTex);
    device->setUniformInt(sh, "u_spectrumTex", 4);
    if (fbState != nullptr) {
      device->bindTexture(5, prevFrameTex);
      device->setUniformInt(sh, "u_prevFrame", 5);
    }
    iota::rhi::CubemapTargetHandle boundCm = dummyCubemap;
    int hasEnvCm = 0;
    if (activeCubemapFace < 0) {
      auto tryPickCubemapFromUri = [&](const std::string& uri) {
        if (hasEnvCm != 0 || uri.empty() || asciiEqualsIgnoreCase(uri, "composition:0")) return;
        const int refIdx = iota::model::resolveCompositionRefIndex(project, uri);
        if (refIdx >= 0 && refIdx < static_cast<int>(compCubemaps.size()) && compCubemaps[static_cast<size_t>(refIdx)]) {
          boundCm = compCubemaps[static_cast<size_t>(refIdx)];
          hasEnvCm = 1;
        }
      };
      tryPickCubemapFromUri(getStringCI(p, "TargetImage", ""));
      tryPickCubemapFromUri(getStringCI(p, "TargetImage1", ""));
      if (hasEnvCm == 0 && compIdx >= 0 && compIdx < static_cast<int>(project.compositions.size())) {
        const auto& curComp = project.compositions[static_cast<size_t>(compIdx)];
        const int scanLimit = (elemIdx >= 0 && elemIdx < static_cast<int>(curComp.elements.size()))
                                  ? elemIdx
                                  : static_cast<int>(curComp.elements.size());
        for (int bi = scanLimit - 1; bi >= 0; --bi) {
          const auto& bel = curComp.elements[static_cast<size_t>(bi)];
          if (!getBoolCI(bel.props, "visible", true)) continue;
          tryPickCubemapFromUri(getStringCI(bel.props, "customImage", ""));
          if (hasEnvCm != 0) break;
        }
      }
    }
    device->bindCubemapTexture(6, boundCm);
    device->setUniformInt(sh, "u_envCubemap", 6);
    device->setUniformInt(sh, "u_hasEnvCubemap", hasEnvCm);
    device->setUniformInt(sh, "u_cubemapFace", activeCubemapFace);
    device->setUniformFloat(sh, "u_time", static_cast<float>(mctx.totalTimeSec));
    device->setUniformVec2(sh, "u_resolution", static_cast<float>(width), static_cast<float>(height));
    device->setUniformFloat(sh, "u_beat", mctx.beat);
    device->setUniformVec4(sh, "u_soundKeys", mctx.soundKeys[0], mctx.soundKeys[1], mctx.soundKeys[2], mctx.beat);
    device->setUniformFloat(sh, "u_hdrGain", evalElementHdrGain(el, mctx));
    device->setUniformFloat(sh, "u_opacity", std::clamp(layerFade, 0.0f, 1.0f));
    if (shaderParams != nullptr && !shaderParams->empty()) {
      for (const auto& sp : *shaderParams) {
        switch (sp.type) {
          case ShaderParamType::Float:
            device->setUniformFloat(sh, sp.name, getFloatCI(p, sp.name, sp.defVal[0]));
            break;
          case ShaderParamType::Vec2: {
            const auto v = p.getVec2(sp.name, {sp.defVal[0], sp.defVal[1]});
            device->setUniformVec2(sh, sp.name, v.x, v.y);
            break;
          }
          case ShaderParamType::Color: {
            auto toU8 = [](float x) noexcept -> uint8_t {
              return static_cast<uint8_t>(std::clamp(std::lround(x * 255.0f), 0l, 255l));
            };
            const iota::core::ColorRgba defC{
                toU8(sp.defVal[0]), toU8(sp.defVal[1]), toU8(sp.defVal[2]), toU8(sp.defVal[3])};
            const auto c = getColorArgbCI(p, sp.name, defC);
            device->setUniformVec4(sh,
                                   sp.name,
                                   static_cast<float>(c.r) / 255.0f,
                                   static_cast<float>(c.g) / 255.0f,
                                   static_cast<float>(c.b) / 255.0f,
                                   static_cast<float>(c.a) / 255.0f);
            break;
          }
          case ShaderParamType::Int:
            device->setUniformInt(sh, sp.name, getIntCI(p, sp.name, static_cast<int>(std::llround(sp.defVal[0]))));
            break;
          case ShaderParamType::Bool:
            device->setUniformInt(sh, sp.name, getBoolCI(p, sp.name, sp.defVal[0] >= 0.5f) ? 1 : 0);
            break;
        }
      }
    }
    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;

    if (fbState != nullptr) {
      fbState->readIdx = writeFbIdx;
      fbState->initialized = true;
      device->bindRenderTarget(drawTargetRt, width, height);
      drawQuadWithBufferShader(device->renderTargetColorTexture(fbState->rt[fbState->readIdx]),
                               makeOrthoProjView(width, height),
                               {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                               0xFFFFFFFFu,
                               blend,
                               true,
                               stats);
    }
  }

  void renderVideoElement(const iota::model::Project& project,
                          int compIdx,
                          int elemIdx,
                          const iota::model::Element& el,
                          const iota::dsp::MVarEvalContext& mctx,
                          float layerFade,
                          RenderFrameStats* stats) {
    const auto& p = el.props;
    const int rid = el.runtimeId();
    const int stateKey = (rid >= 0) ? rid : (-(compIdx * 10000 + elemIdx + 1));
    auto& state = videoStates[stateKey];
    if (!state.decoder) {
      state.decoder = createVideoDecoder();
    }

    std::string rawPath = getStringCI(p, "videoPath", "");
    while (!rawPath.empty() && std::isspace(static_cast<unsigned char>(rawPath.front()))) rawPath.erase(rawPath.begin());
    while (!rawPath.empty() && std::isspace(static_cast<unsigned char>(rawPath.back()))) rawPath.pop_back();

    const bool isLocal = (rawPath.rfind("local:", 0) == 0);
    const void* curLocalId = nullptr;
    const iota::model::SharedBytes* localBytesPtr = nullptr;
    if (isLocal) {
      const std::string assetName = rawPath.substr(6);
      if (const auto it = project.localAssets.find(assetName); it != project.localAssets.end()) {
        curLocalId = it->second.sharedId();
        localBytesPtr = &it->second;
      }
    }

    const bool sourceChanged =
        !state.openAttempted ||
        state.sourceSpec != rawPath ||
        (isLocal && state.localAssetId != curLocalId) ||
        (!isLocal && state.basePathSnapshot != projectBasePath);

    if (sourceChanged) {
      state.resetSource(device);
      state.sourceSpec = rawPath;
      state.basePathSnapshot = projectBasePath;
      state.localAssetId = curLocalId;
      state.openAttempted = true;

      std::string openErr;
      if (rawPath.empty()) {
        state.offline = true;
        state.status.offline = true;
        state.status.error = "No video file selected.";
      } else if (isLocal) {
        if (!localBytesPtr || localBytesPtr->empty()) {
          state.offline = true;
          state.status.offline = true;
          state.status.error = "Bundled video asset not found: " + rawPath;
        } else if (!state.decoder->openFromMemory(*localBytesPtr, rawPath.substr(6), &openErr)) {
          state.offline = true;
          state.status.offline = true;
          state.status.error = openErr.empty() ? "Failed to open bundled video." : openErr;
        } else {
          state.status.resolvedPath = rawPath;
        }
      } else {
        const auto resolved = iota::core::resolvePortableMediaPath(rawPath, projectBasePath);
        if (!resolved) {
          state.offline = true;
          state.status.offline = true;
          state.status.error = "Media offline (file not found): " + rawPath;
        } else if (!state.decoder->openFromFile(*resolved, &openErr)) {
          state.offline = true;
          state.status.offline = true;
          state.status.error = openErr.empty() ? "Failed to open video file." : openErr;
          state.status.resolvedPath = iota::core::pathToUtf8(*resolved);
        } else {
          state.status.resolvedPath = iota::core::pathToUtf8(*resolved);
        }
      }

      if (!state.offline && state.decoder && state.decoder->isOpen()) {
        const auto& inf = state.decoder->info();
        state.status.open = true;
        state.status.offline = false;
        state.status.width = inf.width;
        state.status.height = inf.height;
        state.status.durationSec = inf.durationSec;
        state.status.fps = inf.fps;
        state.status.hasAlpha = inf.hasAlpha;
        state.status.hasAudio = inf.hasAudio;
        state.status.codecName = inf.codecName;
      } else if (stats && !state.status.error.empty() && !rawPath.empty()) {
        stats->lastError = state.status.error;
      }
    }

    auto ensurePlaneTex = [&](iota::rhi::TextureHandle& h,
                              int w,
                              int hPx,
                              iota::rhi::PixelFormat fmt,
                              const uint8_t* data,
                              int stride) {
      if (!h) {
        iota::rhi::TextureDesc td;
        td.width = std::max(1, w);
        td.height = std::max(1, hPx);
        td.format = fmt;
        td.filter = iota::rhi::TextureFilter::Linear;
        td.wrap = iota::rhi::TextureWrap::ClampToEdge;
        h = device->createTexture2D(td);
      }
      if (h && data) {
        device->updateTexture2DPlane(h, w, hPx, fmt, data, stride);
      }
    };

    bool visibleByLoop = true;
    if (!state.offline && state.decoder && state.decoder->isOpen()) {
      const auto& inf = state.decoder->info();
      const float inPt = getFloatCI(p, "inPointSec", 0.0f);
      const float clipStart = getFloatCI(p, "clipStartSec", 0.0f);
      const float clipEnd = getFloatCI(p, "clipEndSec", -1.0f);
      const float rate = getFloatCI(p, "playbackRate", 1.0f);
      const std::string loopMode = getStringCI(p, "loopMode", "Loop");
      const bool freeze = getBoolCI(p, "freezeFrame", false);

      const double srcTime = computeVideoSourceTimeSec(
          mctx.compLocalTimeSec,
          inPt,
          clipStart,
          clipEnd,
          inf.durationSec,
          rate,
          loopMode,
          freeze,
          visibleByLoop);
      if (!visibleByLoop) {
        return;
      }

      std::string decErr;
      auto frame = mctx.isExporting
                       ? state.decoder->decodeFrameExactSync(srcTime, &decErr)
                       : state.decoder->requestFrameAsync(srcTime, &decErr);
      if (!decErr.empty() && stats) {
        stats->lastError = decErr;
      }
      if (frame && frame->width > 0 && frame->height > 0 &&
          frame->frameSerial != state.uploadedFrameSerial) {
        if (frame->layout == VideoPixelLayout::Rgba8) {
          ensurePlaneTex(state.texRgba,
                         frame->width,
                         frame->height,
                         iota::rhi::PixelFormat::Rgba8,
                         frame->planeY.data(),
                         frame->strideY);
          state.frameIsRgba = true;
          state.frameHasAlpha = true;
        } else {
          ensurePlaneTex(state.texY,
                         frame->width,
                         frame->height,
                         iota::rhi::PixelFormat::R8,
                         frame->planeY.data(),
                         frame->strideY);
          ensurePlaneTex(state.texU,
                         frame->uvWidth,
                         frame->uvHeight,
                         iota::rhi::PixelFormat::R8,
                         frame->planeU.data(),
                         frame->strideU);
          ensurePlaneTex(state.texV,
                         frame->uvWidth,
                         frame->uvHeight,
                         iota::rhi::PixelFormat::R8,
                         frame->planeV.data(),
                         frame->strideV);
          if (frame->layout == VideoPixelLayout::Yuva420P && !frame->planeA.empty()) {
            ensurePlaneTex(state.texA,
                           frame->width,
                           frame->height,
                           iota::rhi::PixelFormat::R8,
                           frame->planeA.data(),
                           frame->strideA);
            state.frameHasAlpha = true;
          } else {
            state.frameHasAlpha = false;
          }
          state.frameIsRgba = false;
        }
        state.frameWidth = frame->width;
        state.frameHeight = frame->height;
        state.frameColorSpace = frame->colorSpace;
        state.frameFullRange = frame->fullRange;
        state.uploadedFrameSerial = frame->frameSerial;
      }
    }

    const bool drawOfflineCard = state.offline;
    if (!drawOfflineCard && state.uploadedFrameSerial == 0) {
      return;
    }

    const int contentW = drawOfflineCard ? 256 : std::max(1, state.frameWidth);
    const int contentH = drawOfflineCard ? 144 : std::max(1, state.frameHeight);

    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    iota::core::RectF rect = computeElementRect(layout, width, height);
    rect = adjustAspectRect(rect,
                            contentW,
                            contentH,
                            getBoolCI(p, "keepAspectRatio", true),
                            getBoolCI(p, "keepAspectRatioAndCropToFit", false));
    const float angleRad = computeTotalRotationRadians(layout);
    const glm::mat4 projView = makeRotatedOrthoProjView(width, height, rect.centerX(), rect.centerY(), angleRad);

    auto tintedRgba = getColorHslaCI(p, "Color", {0.0f, 0.0f, 1.0f, 1.0f}).toRgba();
    auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Alpha"));
    applyLayerFadeToColorAndBlend(tintedRgba, blend, layerFade);

    const float sat = std::clamp(mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(rid, "saturation"),
        p.getMVar("saturation", iota::model::MVariableFloat::constant(1.0f)),
        mctx), 0.0f, 2.0f);

    const std::string maskUri = getStringCI(p, "MaskImage", "");
    const bool maskActive = isMaskUriActive(maskUri);
    const ResolvedTexture maskTex = maskActive
                                        ? resolveTextureUri(project, maskUri)
                                        : ResolvedTexture{texWhite, 2, 2, false};
    const std::string maskMode = getStringCI(p, "maskMode", "Transparency");
    const std::string maskSpace = getStringCI(p, "maskSpace", "LocalUV");

    scratchVerts.clear();
    scratchIndices.clear();
    appendQuadVertices(rect, tintedRgba.toPackedAbgrU32(), false, scratchVerts, scratchIndices);

    device->setBlendMode(blend);
    device->useShader(shVideoYuv);
    device->setUniformMat4(shVideoYuv, "u_projView", projView);

    if (drawOfflineCard) {
      const auto offlineTex = getInternalTexture("internalres:media_offline");
      device->bindTexture(0, offlineTex);
      device->bindTexture(1, texWhite);
      device->bindTexture(2, texWhite);
      device->bindTexture(3, texWhite);
      device->setUniformFloat(shVideoYuv, "u_isRgba", 1.0f);
      device->setUniformFloat(shVideoYuv, "u_hasAlpha", 0.0f);
      device->setUniformInt(shVideoYuv, "u_colorSpace", 0);
      device->setUniformFloat(shVideoYuv, "u_fullRange", 1.0f);
    } else if (state.frameIsRgba && state.texRgba) {
      device->bindTexture(0, state.texRgba);
      device->bindTexture(1, texWhite);
      device->bindTexture(2, texWhite);
      device->bindTexture(3, texWhite);
      device->setUniformFloat(shVideoYuv, "u_isRgba", 1.0f);
      device->setUniformFloat(shVideoYuv, "u_hasAlpha", 1.0f);
      device->setUniformInt(shVideoYuv, "u_colorSpace", 0);
      device->setUniformFloat(shVideoYuv, "u_fullRange", 1.0f);
    } else {
      device->bindTexture(0, state.texY ? state.texY : texBlack);
      device->bindTexture(1, state.texU ? state.texU : texWhite);
      device->bindTexture(2, state.texV ? state.texV : texWhite);
      device->bindTexture(3, (state.frameHasAlpha && state.texA) ? state.texA : texWhite);
      device->setUniformFloat(shVideoYuv, "u_isRgba", 0.0f);
      device->setUniformFloat(shVideoYuv, "u_hasAlpha", state.frameHasAlpha ? 1.0f : 0.0f);
      device->setUniformInt(shVideoYuv, "u_colorSpace", static_cast<int>(state.frameColorSpace));
      device->setUniformFloat(shVideoYuv, "u_fullRange", state.frameFullRange ? 1.0f : 0.0f);
    }
    device->setUniformInt(shVideoYuv, "u_texY", 0);
    device->setUniformInt(shVideoYuv, "u_texU", 1);
    device->setUniformInt(shVideoYuv, "u_texV", 2);
    device->setUniformInt(shVideoYuv, "u_texA", 3);

    bindMaskUniforms(shVideoYuv, 4, maskTex, maskActive, false, maskMode, maskSpace, blend);
    device->setUniformFloat(shVideoYuv, "saturation", sat);
    device->setUniformFloat(shVideoYuv, "u_hdrGain", evalElementHdrGain(el, mctx));

    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }

  void renderShapeElement(const iota::model::Project& project,
                          int compIdx,
                          int elemIdx,
                          const iota::model::Element& el,
                          const iota::dsp::MVarEvalContext& mctx,
                          float layerFade,
                          RenderFrameStats* stats) {
    const auto& p = el.props;
    const LayoutSpec layout = extractLayoutSpec(project, compIdx, elemIdx, el, mvarEval, mctx);
    iota::core::RectF rect = computeElementRect(layout, width, height);
    if (getBoolCI(p, "keepAspectRatio", true)) {
      const float side = std::min(rect.width(), rect.height());
      const float cx = rect.centerX();
      const float cy = rect.centerY();
      rect = {cx - 0.5f * side, cy - 0.5f * side, cx + 0.5f * side, cy + 0.5f * side};
    }
    const float shapeW = std::max(2.0f, rect.width());
    const float shapeH = std::max(2.0f, rect.height());
    const float resScale = static_cast<float>(std::min(width, height)) / 720.0f;

    const auto* stProp = findPropCI(p, "shapeType");
    std::string stName = "Rectangle";
    if (stProp) {
      if (const auto* sv = std::get_if<std::string>(&stProp->value)) {
        stName = *sv;
      }
    }
    auto childNum = [&](std::string_view key, float defVal) -> float {
      if (!stProp) return defVal;
      for (const auto& ch : stProp->children) {
        if (asciiEqualsIgnoreCase(ch.key, key)) {
          if (const auto* dv = std::get_if<double>(&ch.entry.value)) return static_cast<float>(*dv);
          if (const auto* iv = std::get_if<int64_t>(&ch.entry.value)) return static_cast<float>(*iv);
        }
      }
      return defVal;
    };

    int shapeKind = 0;
    float p0 = 0.0f, p1 = 0.0f, p2 = 0.0f;
    if (asciiEqualsIgnoreCase(stName, "Ellipse")) {
      shapeKind = 1;
    } else if (asciiEqualsIgnoreCase(stName, "Ring")) {
      shapeKind = 2;
      p0 = childNum("innerRadius", 0.60f);
      p1 = childNum("startAngle", 0.0f);
      p2 = childNum("sweepAngle", 360.0f);
    } else if (asciiEqualsIgnoreCase(stName, "Polygon")) {
      shapeKind = 3;
      p0 = childNum("sides", 6.0f);
      p1 = childNum("cornerRadius", 0.0f);
    } else if (asciiEqualsIgnoreCase(stName, "Star")) {
      shapeKind = 4;
      p0 = childNum("points", 5.0f);
      p1 = childNum("innerRadius", 0.45f);
      p2 = childNum("cornerRadius", 0.0f);
    } else if (asciiEqualsIgnoreCase(stName, "Line")) {
      shapeKind = 5;
      p0 = childNum("lineAngle", 0.0f);
      p1 = childNum("lineLength", 1.0f);
    } else {
      shapeKind = 0;
      p0 = childNum("cornerRadius", 0.12f);
    }

    const bool fillEnabled = getBoolCI(p, "fillEnabled", true);
    const std::string fillTypeStr = getStringCI(p, "fillType", "Solid");
    int fillType = 0;
    if (asciiEqualsIgnoreCase(fillTypeStr, "LinearGradient")) fillType = 1;
    else if (asciiEqualsIgnoreCase(fillTypeStr, "RadialGradient")) fillType = 2;
    const auto fillC0 = getColorArgbCI(p, "fillColor", {255, 255, 255, 255});
    const auto fillC1 = getColorArgbCI(p, "fillColorTo", {80, 175, 255, 255});
    const float gradRad = getFloatCI(p, "gradientAngle", 0.0f) * (kPi / 180.0f);
    const float fillOpacity = std::clamp(getFloatCI(p, "fillOpacity", 1.0f), 0.0f, 1.0f);

    const bool strokeEnabled = getBoolCI(p, "strokeEnabled", true);
    const auto strokeCol = getColorArgbCI(p, "strokeColor", {255, 255, 255, 255});
    const float strokeW = strokeEnabled ? std::max(0.0f, getFloatCI(p, "strokeWidth", 4.0f) * resScale) : 0.0f;
    const float strokeOpacity = std::clamp(getFloatCI(p, "strokeOpacity", 1.0f), 0.0f, 1.0f);
    const std::string strokeAlignStr = getStringCI(p, "strokeAlign", "Center");
    int strokeAlign = 0;
    if (asciiEqualsIgnoreCase(strokeAlignStr, "Inside")) strokeAlign = 1;
    else if (asciiEqualsIgnoreCase(strokeAlignStr, "Outside")) strokeAlign = 2;
    const float roundCap = asciiEqualsIgnoreCase(getStringCI(p, "strokeCap", "Round"), "Butt") ? 0.0f : 1.0f;

    const float featherPx = std::max(0.0f, getFloatCI(p, "featherPx", 0.0f) * resScale);
    const float trimStart = getFloatCI(p, "trimStart", 0.0f);
    const float trimEnd = getFloatCI(p, "trimEnd", 1.0f);
    const float trimOffset = getFloatCI(p, "trimOffset", 0.0f);
    const float dashCount = std::max(0.0f, getFloatCI(p, "dashCount", 0.0f));
    const float dashDuty = std::clamp(getFloatCI(p, "dashDuty", 0.5f), 0.02f, 0.98f);
    const float dashOffset = getFloatCI(p, "dashOffset", 0.0f);
    const float hdrGain = evalElementHdrGain(el, mctx);

    const float padPx = strokeW + featherPx + 4.0f;
    const iota::core::RectF padRect{rect.left - padPx, rect.top - padPx, rect.right + padPx, rect.bottom + padPx};
    const float uPadX = padPx / shapeW;
    const float uPadY = padPx / shapeH;

    iota::core::ColorRgba tint{255, 255, 255, 255};
    auto blend = iota::core::blendModeFromString(getStringCI(p, "blendMode", "Alpha"));
    applyLayerFadeToColorAndBlend(tint, blend, layerFade);
    const uint32_t abgr = tint.toPackedAbgrU32();

    scratchVerts.clear();
    scratchIndices.clear();
    scratchVerts.push_back({padRect.left, padRect.top, 0.0f, abgr, -uPadX, -uPadY});
    scratchVerts.push_back({padRect.right, padRect.top, 0.0f, abgr, 1.0f + uPadX, -uPadY});
    scratchVerts.push_back({padRect.right, padRect.bottom, 0.0f, abgr, 1.0f + uPadX, 1.0f + uPadY});
    scratchVerts.push_back({padRect.left, padRect.bottom, 0.0f, abgr, -uPadX, 1.0f + uPadY});
    scratchIndices.insert(scratchIndices.end(), {0u, 1u, 2u, 0u, 2u, 3u});

    const glm::mat4 projView = makeRotatedOrthoProjView(
        width, height, rect.centerX(), rect.centerY(), computeTotalRotationRadians(layout));

    const std::string maskUri = getStringCI(p, "MaskImage", "");
    const bool maskActive = isMaskUriActive(maskUri);
    const ResolvedTexture maskTex =
        maskActive ? resolveTextureUri(project, maskUri) : ResolvedTexture{texWhite, 2, 2, false};
    const std::string maskMode = getStringCI(p, "maskMode", "Transparency");
    const std::string maskSpace = getStringCI(p, "maskSpace", "LocalUV");

    device->setBlendMode(blend);
    device->useShader(shShapeSdf);
    device->setUniformMat4(shShapeSdf, "u_projView", projView);
    device->setUniformVec4(shShapeSdf, "u_shapeGeom", shapeW, shapeH, static_cast<float>(shapeKind), featherPx);
    device->setUniformVec4(shShapeSdf, "u_shapeParams", p0, p1, p2, 0.0f);
    device->setUniformVec4(shShapeSdf, "u_fillColor0",
                           fillC0.r / 255.0f, fillC0.g / 255.0f, fillC0.b / 255.0f, fillC0.a / 255.0f);
    device->setUniformVec4(shShapeSdf, "u_fillColor1",
                           fillC1.r / 255.0f, fillC1.g / 255.0f, fillC1.b / 255.0f, fillC1.a / 255.0f);
    device->setUniformVec4(shShapeSdf, "u_fillCfg",
                           fillEnabled ? 1.0f : 0.0f,
                           static_cast<float>(fillType),
                           gradRad,
                           fillOpacity);
    device->setUniformVec4(shShapeSdf, "u_strokeColor",
                           strokeCol.r / 255.0f, strokeCol.g / 255.0f, strokeCol.b / 255.0f, strokeCol.a / 255.0f);
    device->setUniformVec4(shShapeSdf, "u_strokeCfg",
                           strokeEnabled ? 1.0f : 0.0f,
                           strokeW,
                           static_cast<float>(strokeAlign),
                           strokeOpacity);
    device->setUniformVec4(shShapeSdf, "u_trimCfg", trimStart, trimEnd, trimOffset, roundCap);
    device->setUniformVec4(shShapeSdf, "u_dashCfg", dashCount, dashDuty, dashOffset, hdrGain);
    bindMaskUniforms(shShapeSdf, 0, maskTex, maskActive, false, maskMode, maskSpace, blend);

    device->drawIndexed(iota::rhi::PrimitiveTopology::Triangles, scratchVerts, scratchIndices);
    if (stats) stats->drawCalls += 1;
  }
};

SceneRenderer::SceneRenderer() : impl_(std::make_unique<Impl>()) {}
SceneRenderer::~SceneRenderer() { shutdown(); }

bool SceneRenderer::initialize(iota::rhi::IRenderDevice* device, std::string* outError) {
  if (!device) {
    if (outError) *outError = "Null IRenderDevice";
    return false;
  }
  impl_->device = device;
  impl_->fontCache.setDevice(device);

  if (!impl_->createBuiltinShaders(outError)) {
    return false;
  }

  const uint8_t whitePx[4] = {255, 255, 255, 255};
  const uint8_t blackPx[4] = {0, 0, 0, 255};
  impl_->texWhite = device->createTexture2D({1, 1, whitePx, iota::rhi::TextureFilter::Nearest,
                                             iota::rhi::TextureWrap::ClampToEdge, false},
                                            outError);
  impl_->texBlack = device->createTexture2D({1, 1, blackPx, iota::rhi::TextureFilter::Nearest,
                                             iota::rhi::TextureWrap::ClampToEdge, false},
                                            outError);
  bool barTexOk = true;
  for (auto& tex : impl_->barHeightsTex) {
    tex = device->createTexture2D({Impl::kBarTexWidth, Impl::kBarTexRows, nullptr,
                                   iota::rhi::TextureFilter::Nearest,
                                   iota::rhi::TextureWrap::ClampToEdge, false,
                                   iota::rhi::PixelFormat::R32F},
                                  outError);
    if (!tex) {
      barTexOk = false;
    }
  }
  impl_->spectrumTex = device->createTexture2D({Impl::kSpectrumTexWidth, 2, nullptr,
                                                iota::rhi::TextureFilter::Linear,
                                                iota::rhi::TextureWrap::ClampToEdge, false,
                                                iota::rhi::PixelFormat::R32F},
                                               outError);
  impl_->dummyCubemap = device->createCubemapRenderTarget(2, iota::rhi::TextureFilter::Linear, iota::rhi::PixelFormat::Rgba8);
  impl_->initialized = (impl_->texWhite && impl_->texBlack && barTexOk && impl_->spectrumTex);
  return impl_->initialized;
}

void SceneRenderer::shutdown() {
  if (!impl_ || !impl_->device) {
    return;
  }
  impl_->fontCache.shutdown();

  for (auto rt : impl_->compTargets) impl_->device->destroyRenderTarget(rt);
  impl_->compTargets.clear();
  for (auto cm : impl_->compCubemaps) {
    if (cm) impl_->device->destroyCubemapRenderTarget(cm);
  }
  impl_->compCubemaps.clear();
  if (impl_->dummyCubemap) {
    impl_->device->destroyCubemapRenderTarget(impl_->dummyCubemap);
    impl_->dummyCubemap = {};
  }
  if (impl_->shCubemapEquirect) {
    impl_->device->destroyShader(impl_->shCubemapEquirect);
    impl_->shCubemapEquirect = {};
  }
  for (auto* rt : {&impl_->finalRt, &impl_->tonemapRt, &impl_->blurFullA, &impl_->blurFullB,
                   &impl_->canvasSnapshotRt, &impl_->maskScratchRt, &impl_->layerFxRt, &impl_->trackMatteRt, &impl_->emitterSampleRt}) {
    if (*rt) {
      impl_->device->destroyRenderTarget(*rt);
      *rt = {};
    }
  }
  impl_->workingFormat = iota::rhi::PixelFormat::Rgba8;
  for (auto& rt : impl_->blurDownRts) {
    if (rt) {
      impl_->device->destroyRenderTarget(rt);
      rt = {};
    }
  }
  for (auto& rt : impl_->blurUpRts) {
    if (rt) {
      impl_->device->destroyRenderTarget(rt);
      rt = {};
    }
  }
  for (auto& rt : impl_->bloomDownRts) {
    if (rt) {
      impl_->device->destroyRenderTarget(rt);
      rt = {};
    }
  }
  for (auto& rt : impl_->bloomUpRts) {
    if (rt) {
      impl_->device->destroyRenderTarget(rt);
      rt = {};
    }
  }
  for (auto& [id, hist] : impl_->temporalBlurHistories) {
    for (int k = 0; k < 2; ++k) {
      if (hist.rt[k]) {
        impl_->device->destroyRenderTarget(hist.rt[k]);
        hist.rt[k] = {};
      }
    }
  }
  impl_->temporalBlurHistories.clear();
  impl_->activeFinalRt = {};

  for (auto& [k, t] : impl_->internalTexCache) {
    if (t != impl_->texWhite && t != impl_->texBlack) impl_->device->destroyTexture(t);
  }
  impl_->internalTexCache.clear();
  for (auto& [k, t] : impl_->localTexCache) {
    impl_->device->destroyTexture(t);
  }
  impl_->localTexCache.clear();

  for (auto& tex : impl_->barHeightsTex) {
    if (tex) {
      impl_->device->destroyTexture(tex);
      tex = {};
    }
  }
  if (impl_->texWhite) { impl_->device->destroyTexture(impl_->texWhite); impl_->texWhite = {}; }
  for (auto& [id, fb] : impl_->shaderFeedbackStates) {
    for (int k = 0; k < 2; ++k) {
      if (fb.rt[k]) impl_->device->destroyRenderTarget(fb.rt[k]);
    }
  }
  impl_->shaderFeedbackStates.clear();
  if (impl_->spectrumTex) { impl_->device->destroyTexture(impl_->spectrumTex); impl_->spectrumTex = {}; }
  if (impl_->texBlack) { impl_->device->destroyTexture(impl_->texBlack); impl_->texBlack = {}; }

  for (auto& [k, entry] : impl_->customShaders) {
    if (entry.handle != impl_->shBuffer) impl_->device->destroyShader(entry.handle);
  }
  impl_->customShaders.clear();

  for (auto& [rid, vs] : impl_->videoStates) {
    vs.resetSource(impl_->device);
  }
  impl_->videoStates.clear();
  impl_->particleFormCaches.clear();
  impl_->meshFileCache.clear();

  for (auto* sh : {&impl_->shBuffer, &impl_->shFxLight, &impl_->shKawaseDown, &impl_->shKawaseUp,
                   &impl_->shGaussianSep, &impl_->shRadialBlur, &impl_->shRgbSplit,
                   &impl_->shMotionBlur, &impl_->shTemporalBlur, &impl_->shParticle,
                   &impl_->shParticleInstanced, &impl_->shParticleForm, &impl_->shBarsGpu, &impl_->shShake, &impl_->shTwitch,
                   &impl_->shBloomPrefilter, &impl_->shBloomDown, &impl_->shBloomUp,
                   &impl_->shTonemap, &impl_->shFxaa, &impl_->shVideoYuv, &impl_->shShapeSdf, &impl_->shProgBlend}) {
    if (*sh) {
      impl_->device->destroyShader(*sh);
      *sh = {};
    }
  }
  impl_->initialized = false;
  impl_->device = nullptr;
}

void SceneRenderer::resetSimulation() {
  impl_->mvarEval.reset();
  impl_->soundKeysProc.reset();
  for (auto& a : impl_->analyzers) {
    a.reset();
  }
  impl_->analyzerCaches.clear();
  impl_->audioProviderCfgCache.clear();
  impl_->layoutStaticCache.clear();
  impl_->barsStaticCache.clear();
  impl_->particleStaticCache.clear();
  impl_->particleSystems.clear();
  impl_->particleFormCaches.clear();
  impl_->meshFileCache.clear();
  impl_->cachedEmitterSamples.clear();
  impl_->motionBlurPrevTransforms.clear();
  impl_->compCubemapLastRenderFrame.assign(impl_->compCubemapLastRenderFrame.size(), 0);
  impl_->twitchPrevPoses.clear();
  for (auto& [id, hist] : impl_->temporalBlurHistories) {
    hist.initialized = false;
  }
  for (auto& [id, fb] : impl_->shaderFeedbackStates) {
    fb.initialized = false;
  }
  impl_->prevActiveElementIds.clear();
}

void SceneRenderer::setProjectBasePath(const std::filesystem::path& projectPath) {
  if (!impl_) return;
  impl_->projectBasePath = projectPath;
}

std::optional<VideoLayerStatus> SceneRenderer::queryVideoLayerStatus(int elementRuntimeId) const {
  if (!impl_) return std::nullopt;
  if (const auto it = impl_->videoStates.find(elementRuntimeId); it != impl_->videoStates.end()) {
    return it->second.status;
  }
  return std::nullopt;
}

void SceneRenderer::invalidateLocalAssets() {
  if (!impl_ || !impl_->device) return;
  for (auto& [k, t] : impl_->localTexCache) {
    impl_->device->destroyTexture(t);
  }
  impl_->localTexCache.clear();
  for (auto& [rid, vs] : impl_->videoStates) {
    if (vs.sourceSpec.rfind("local:", 0) == 0 || vs.offline) {
      vs.resetSource(impl_->device);
    }
  }
  impl_->missingDiskPaths.clear();
  impl_->fontCache.invalidateCustomFonts();
}

AssetThumbnail SceneRenderer::resolveAssetPreview(const iota::model::Project& project,
                                                      std::string_view uri) {
  if (!impl_ || !impl_->initialized || !impl_->device) {
    return {};
  }
  const auto resolved = impl_->resolveTextureUri(project, uri);
  return {resolved.tex, resolved.texW, resolved.texH, resolved.isFbo};
}

iota::rhi::RenderTargetHandle SceneRenderer::renderFrame(const iota::model::Project& project,
                                                         const iota::audio::AudioEngine& audio,
                                                         const FrameTiming& timing,
                                                         int width,
                                                         int height,
                                                         iota::rhi::RenderTargetHandle outputTarget,
                                                         RenderFrameStats* outStats) {
  if (!impl_->initialized || project.compositions.empty()) {
    return {};
  }
  if (outStats) {
    *outStats = RenderFrameStats{};
  }
  const auto frameCpuStart = std::chrono::steady_clock::now();
  impl_->device->beginFrame();
  impl_->barTexRingIdx = (impl_->barTexRingIdx + 1) % 3;
  impl_->barTexRowCursor = 0;

  const int compCount = static_cast<int>(project.compositions.size());
  int rootCompIdx = !timing.targetCompositionId.empty()
                        ? iota::model::findCompositionIndexById(project, timing.targetCompositionId)
                        : iota::model::resolveMainCompositionIndex(project);
  if (rootCompIdx < 0 || rootCompIdx >= compCount) {
    rootCompIdx = 0;
  }
  const double queryTime = timing.isExporting ? timing.playAccumTimeSec : audio.currentTimeSeconds();
  impl_->rebuildTrackIndex(project);
  const auto& rootCompProps = impl_->resolveAnimatedProps(
      rootCompIdx, -1, project.compositions[static_cast<size_t>(rootCompIdx)].props, queryTime, impl_->scratchAnimComp0Props);
  const bool hdrEnabled =
      !timing.forceSdrTargets &&
      (rootCompProps.contains("hdrPipeline")
           ? getBoolCI(rootCompProps, "hdrPipeline", true)
           : getBoolCI(project.compositions[0].props, "hdrPipeline", true));
  impl_->ensureRenderTargets(
      compCount,
      width,
      height,
      hdrEnabled ? iota::rhi::PixelFormat::Rgba16F : iota::rhi::PixelFormat::Rgba8);
  const int rootW = impl_->width;
  const int rootH = impl_->height;

  // Count, cache-check, extract PCM once, and evaluate active AudioProviders in parallel
  auto& jobs = impl_->scratchProviderJobs;
  jobs.clear();
  const bool isPlaying = audio.isPlaying();
  const int sampleRate = audio.sampleRate();
  const double trackDuration = audio.durationSeconds();
  const uint64_t trackRev = audio.trackRevision();
  const bool dynamicEval = isPlaying || timing.isExporting;

  if (impl_->audioProviderCfgCache.size() >= 1024u) {
    impl_->audioProviderCfgCache.clear();
  }
  for (int ci = 0; ci < compCount; ++ci) {
    const auto& elems = project.compositions[static_cast<size_t>(ci)].elements;
    for (int ei = 0; ei < static_cast<int>(elems.size()); ++ei) {
      const auto& baseEl = elems[static_cast<size_t>(ei)];
      if (baseEl.type == iota::model::ElementType::AudioProvider) {
        const auto& el = impl_->resolveAnimatedElement(ci, ei, baseEl, queryTime, impl_->scratchAnimElem);
        const uint64_t aKey = makeElementCacheKey(ci, ei, el.runtimeId());
        const uint64_t aHash = hashPropertyBag(el.props);
        auto& ac = impl_->audioProviderCfgCache[aKey];
        if (ac.propHash != aHash) {
          ac.propHash = aHash;
          ac.cfg = iota::dsp::spectrumConfigFromElement(el);
        }
        const auto& cfg = ac.cfg;
        const int reqSamples = (cfg.kind == iota::dsp::SampleProviderKind::Spectrum2)
                                   ? std::clamp((cfg.audioDurationMs * sampleRate) / 1000, 64, 32768)
                                   : std::clamp(1 << cfg.inputSizePow, 32, 32768);
        jobs.push_back({jobs.size(), reqSamples, true, cfg});
      }
    }
  }
  if (jobs.empty()) {
    jobs.push_back({0u, 4096, true, iota::dsp::SpectrumConfig{}});
  }

  const size_t neededAnalyzers = jobs.size();
  if (impl_->analyzers.size() < neededAnalyzers) {
    impl_->analyzers.resize(neededAnalyzers);
  }
  if (impl_->analyzerCaches.size() < neededAnalyzers) {
    impl_->analyzerCaches.resize(neededAnalyzers);
  }

  int maxReqSamples = 0;
  auto& activeJobIndices = impl_->scratchActiveJobIndices;
  activeJobIndices.clear();
  for (size_t i = 0; i < jobs.size(); ++i) {
    auto& job = jobs[i];
    const auto& cache = impl_->analyzerCaches[job.slot];
    const auto& lastRes = impl_->analyzers[job.slot].lastResult();
    if (!dynamicEval && cache.valid && cache.pausedSettled &&
        cache.trackRevision == trackRev &&
        cache.sampleRate == sampleRate &&
        std::abs(cache.queryTime - queryTime) <= 1e-6 &&
        std::abs(cache.visOffsetMs - timing.visOffsetMs) <= 1e-4f &&
        cache.cfg == job.cfg &&
        !lastRes.smoothedBars.empty()) {
      job.needsEval = false;
      continue;
    }
    job.needsEval = true;
    maxReqSamples = std::max(maxReqSamples, job.reqSamples);
    activeJobIndices.push_back(i);
  }

  if (!activeJobIndices.empty() && maxReqSamples > 0) {
    audio.extractMonoWindow(queryTime, maxReqSamples, timing.visOffsetMs, impl_->scratchPcm);
  }

  auto runJob = [&](size_t activeIdx) {
    const auto& job = jobs[activeJobIndices[activeIdx]];
    auto& analyzer = impl_->analyzers[job.slot];
    analyzer.setConfig(job.cfg);

    const size_t avail = impl_->scratchPcm.size();
    const size_t spanLen = std::min(avail, static_cast<size_t>(std::max(0, job.reqSamples)));
    iota::dsp::AudioFrameInput fi;
    fi.monoPcm = std::span<const float>(impl_->scratchPcm.data(), spanLen);
    fi.sampleRate = sampleRate;
    fi.dt = timing.dt;
    fi.songTimeSec = timing.totalTimeSec;
    fi.trackPositionSec = queryTime;
    fi.trackDurationSec = trackDuration;
    fi.isPlaying = isPlaying;
    fi.isExporting = timing.isExporting;
    auto& cache = impl_->analyzerCaches[job.slot];
    const bool sameKeyAsPrev = !dynamicEval && cache.valid &&
        cache.trackRevision == trackRev &&
        cache.sampleRate == sampleRate &&
        std::abs(cache.queryTime - queryTime) <= 1e-6 &&
        std::abs(cache.visOffsetMs - timing.visOffsetMs) <= 1e-4f &&
        cache.cfg == job.cfg;
    if (sameKeyAsPrev) {
      cache.prevSmoothedBars = analyzer.lastResult().smoothedBars;
      cache.prevBeat = analyzer.lastResult().beat;
    }

    const auto& res = analyzer.process(fi);

    bool atRest = (res.beat <= 1e-4f);
    if (atRest) {
      for (float v : res.smoothedBars) {
        if (v > 1e-4f) {
          atRest = false;
          break;
        }
      }
    }

    if (sameKeyAsPrev) {
      bool converged = (std::abs(res.beat - cache.prevBeat) <= 1e-4f) &&
                       (res.smoothedBars.size() == cache.prevSmoothedBars.size());
      if (converged) {
        for (size_t b = 0; b < res.smoothedBars.size(); ++b) {
          if (std::abs(res.smoothedBars[b] - cache.prevSmoothedBars[b]) > 1e-4f) {
            converged = false;
            break;
          }
        }
      }
      if (converged) {
        cache.stableFrames = static_cast<uint16_t>(std::min<int>(cache.stableFrames + 1, 64));
      } else {
        cache.stableFrames = 0;
      }
      cache.pausedSettled = (cache.stableFrames >= (atRest ? 2u : 24u));
    } else if (!dynamicEval && atRest) {
      cache.stableFrames = 1;
      cache.pausedSettled = true;
    } else {
      cache.stableFrames = 0;
      cache.pausedSettled = false;
    }

    cache.valid = true;
    cache.trackRevision = trackRev;
    cache.sampleRate = sampleRate;
    cache.queryTime = queryTime;
    cache.visOffsetMs = timing.visOffsetMs;
    cache.cfg = job.cfg;
  };

  if (activeJobIndices.size() >= 2u) {
    impl_->workerPool.parallelFor(activeJobIndices.size(), 1u, [&](size_t begin, size_t end) {
      for (size_t k = begin; k < end; ++k) {
        runJob(k);
      }
    });
  } else if (activeJobIndices.size() == 1u) {
    runJob(0u);
  }

  const int providerSlot = static_cast<int>(neededAnalyzers);
  if (!impl_->analyzers.empty()) {
    const auto& primaryRes = impl_->analyzers[0].lastResult();
    if (outStats) {
      outStats->beat = primaryRes.beat;
      outStats->peakBarIndex = primaryRes.peakBarIndex;
      outStats->lastBars = primaryRes.smoothedBars;
    }
    if (impl_->spectrumTex) {
      auto resampleBars = [](const std::vector<float>& src, std::array<float, 256>& dst) {
        if (src.empty()) {
          dst.fill(0.0f);
          return;
        }
        const float maxRef = 100.0f;
        const size_t n = src.size();
        for (size_t i = 0; i < 256; ++i) {
          const float u = static_cast<float>(i) / 255.0f;
          const float fIdx = u * static_cast<float>(n - 1);
          const size_t i0 = static_cast<size_t>(fIdx);
          const size_t i1 = std::min(n - 1, i0 + 1);
          const float frac = fIdx - static_cast<float>(i0);
          const float v = src[i0] * (1.0f - frac) + src[i1] * frac;
          dst[i] = std::clamp(v / maxRef, 0.0f, 4.0f);
        }
      };
      resampleBars(primaryRes.smoothedBars, impl_->scratchSpectrumRow0);
      resampleBars(primaryRes.rawBars, impl_->scratchSpectrumRow1);
      impl_->device->updateTexture2DR32F(impl_->spectrumTex, 0, 0, Impl::kSpectrumTexWidth, 1,
                                         impl_->scratchSpectrumRow0.data());
      impl_->device->updateTexture2DR32F(impl_->spectrumTex, 0, 1, Impl::kSpectrumTexWidth, 1,
                                         impl_->scratchSpectrumRow1.data());
    }
  }

  const iota::model::Element* soundKeysEl = nullptr;
  for (int ci = 0; ci < compCount; ++ci) {
    const auto& elems = project.compositions[static_cast<size_t>(ci)].elements;
    for (int ei = 0; ei < static_cast<int>(elems.size()); ++ei) {
      const auto& baseEl = elems[static_cast<size_t>(ei)];
      if (baseEl.type == iota::model::ElementType::SoundKeys) {
        const auto& animEl =
            impl_->resolveAnimatedElement(ci, ei, baseEl, queryTime, impl_->scratchAnimSoundKeysEl);
        if (getBoolCI(animEl.props, "visible", true)) {
          soundKeysEl = &animEl;
          break;
        }
      }
    }
    if (soundKeysEl) {
      break;
    }
  }

  std::array<float, 3> soundKeysVals{0.0f, 0.0f, 0.0f};
  if (soundKeysEl) {
    const auto skCfg = iota::dsp::soundKeysConfigFromElement(*soundKeysEl);
    const int skSlot = std::clamp(skCfg.audioProviderIndex - 1, 0, std::max(0, providerSlot - 1));
    const auto& skAnalyzer = impl_->analyzers[static_cast<size_t>(skSlot)];
    const auto& skBars =
        skCfg.useRawSpectrum ? skAnalyzer.lastResult().rawBars : skAnalyzer.lastResult().smoothedBars;
    const auto& skRes = impl_->soundKeysProc.process(skBars, skCfg, timing.dt);
    soundKeysVals = skRes.outputs;
    if (outStats) {
      outStats->soundKeysOutputs = skRes.outputs;
      outStats->soundKeysRaw = skRes.rawNormalized;
      outStats->soundKeysSpectrum = skBars;
      outStats->soundKeysBarFreqsHz = skAnalyzer.cachedBarFrequencies();
      outStats->soundKeysCeiling = skRes.effectiveCeiling;
      outStats->soundKeysPeak = skRes.spectrumPeak;
    }
  } else if (outStats) {
    outStats->soundKeysOutputs = {};
    outStats->soundKeysRaw = {};
    outStats->soundKeysSpectrum = impl_->analyzers[0].lastResult().smoothedBars;
    outStats->soundKeysBarFreqsHz = impl_->analyzers[0].cachedBarFrequencies();
    float peak = 0.0f;
    for (float v : outStats->soundKeysSpectrum) {
      peak = std::max(peak, v);
    }
    outStats->soundKeysPeak = peak;
    outStats->soundKeysCeiling = std::max(50.0f, peak * 1.25f);
  }
  const auto dspCpuEnd = std::chrono::steady_clock::now();

  iota::dsp::MVarEvalContext mctx;
  mctx.dt = timing.dt;
  mctx.totalTimeSec = timing.totalTimeSec;
  mctx.playAccumTimeSec = timing.playAccumTimeSec;
  mctx.trackPositionSec = queryTime;
  mctx.trackDurationSec = audio.durationSeconds();
  mctx.beat = outStats ? outStats->beat : impl_->analyzers[0].lastResult().beat;
  mctx.peakBarIndex = outStats ? outStats->peakBarIndex : impl_->analyzers[0].lastResult().peakBarIndex;
  mctx.soundKeys = soundKeysVals;
  mctx.isPlaying = audio.isPlaying();
  mctx.isExporting = timing.isExporting;
  mctx.frameCounter = static_cast<uint32_t>(timing.totalTimeSec * 60.0);

  const double globalTrackDur = audio.durationSeconds();
  bool cycleDetected = false;
  const std::vector<int> compOrder =
      impl_->computeCompositionOrder(project, rootCompIdx, queryTime, globalTrackDur, &cycleDetected);
  if (cycleDetected && outStats) {
    outStats->lastError = "Circular composition reference detected; cycle broken safely.";
  }
  std::unordered_set<int> currActiveElementIds;
  currActiveElementIds.reserve(impl_->prevActiveElementIds.size() + 16);

  // Per-composition FBO dimensions: root uses (rootW, rootH); nested comps with custom dims use their own dimensions.
  const float rootNaturalW = static_cast<float>(std::max(16, iota::model::effectiveCompositionWidth(project, rootCompIdx)));
  const float previewScaleRatio = std::clamp(static_cast<float>(rootW) / rootNaturalW, 0.25f, 2.0f);
  const float precompScale =
      timing.isExporting ? 1.0f : std::clamp(timing.precompResolutionScale, 0.25f, 1.0f);
  std::vector<int> compWidths(static_cast<size_t>(compCount), rootW);
  std::vector<int> compHeights(static_cast<size_t>(compCount), rootH);
  for (int ci : compOrder) {
    if (ci == rootCompIdx) continue;
    const auto& c = project.compositions[static_cast<size_t>(ci)];
    int cw = rootW;
    int ch = rootH;
    if (c.width >= 16 && c.height >= 16) {
      cw = timing.isExporting
               ? c.width
               : std::max(16, static_cast<int>(std::lround(static_cast<float>(c.width) * previewScaleRatio)));
      ch = timing.isExporting
               ? c.height
               : std::max(16, static_cast<int>(std::lround(static_cast<float>(c.height) * previewScaleRatio)));
    }
    if (precompScale < 0.999f) {
      cw = std::max(16, (static_cast<int>(std::lround(static_cast<float>(cw) * precompScale)) + 1) & ~1);
      ch = std::max(16, (static_cast<int>(std::lround(static_cast<float>(ch) * precompScale)) + 1) & ~1);
    }
    if (cw != rootW || ch != rootH) {
      compWidths[static_cast<size_t>(ci)] = cw;
      compHeights[static_cast<size_t>(ci)] = ch;
      impl_->device->resizeRenderTarget(impl_->compTargets[static_cast<size_t>(ci)], cw, ch);
    }
  }

  ++impl_->renderFrameCounter;
  if (static_cast<int>(impl_->compCubemaps.size()) < compCount) {
    impl_->compCubemaps.resize(static_cast<size_t>(compCount));
    impl_->compCubemapLastRenderFrame.resize(static_cast<size_t>(compCount), 0);
  }

  for (int compIdx : compOrder) {
    const auto& comp = project.compositions[static_cast<size_t>(compIdx)];
    const auto& compProps = (compIdx == rootCompIdx)
                                ? rootCompProps
                                : impl_->resolveAnimatedProps(
                                      compIdx, -1, comp.props, queryTime, impl_->scratchAnimCompProps);
    const double compStart = std::max(0.0, static_cast<double>(getFloatCI(compProps, "startOffsetSec", 0.0f)));
    const double compDurProp = static_cast<double>(getFloatCI(compProps, "durationSec", 0.0f));
    const double compDur = (compDurProp > 0.001)
                               ? compDurProp
                               : std::max(0.0, globalTrackDur - compStart);
    double compLocalTime = queryTime - compStart;
    if (comp.fps >= 1) {
      const double cfps = static_cast<double>(std::clamp(comp.fps, 1, 240));
      compLocalTime = std::floor(compLocalTime * cfps) / cfps;
    }
    impl_->currentCompLocalTime = compLocalTime;
    impl_->width = compWidths[static_cast<size_t>(compIdx)];
    impl_->height = compHeights[static_cast<size_t>(compIdx)];

    iota::dsp::MVarEvalContext compMctx = mctx;
    compMctx.trackPositionSec = compLocalTime;
    compMctx.compLocalTimeSec = compLocalTime;
    compMctx.compDurationSec = compDur;
    if (comp.fps >= 1) {
      compMctx.totalTimeSec = std::floor(timing.totalTimeSec * static_cast<double>(comp.fps)) /
                              static_cast<double>(comp.fps);
    }

    auto rt = impl_->compTargets[static_cast<size_t>(compIdx)];
    if (comp.environmentMode == "Cubemap360") {
      int faceSz = std::clamp(comp.cubemapFaceSize, 128, 2048);
      if (!timing.isExporting && timing.cubemapMaxFaceSize >= 128) {
        faceSz = std::min(faceSz, timing.cubemapMaxFaceSize);
      }
      auto& cm = impl_->compCubemaps[static_cast<size_t>(compIdx)];
      bool cubemapDirty = false;
      if (!cm || impl_->device->cubemapFaceSize(cm) != faceSz ||
          impl_->device->cubemapFormat(cm) != impl_->workingFormat) {
        if (cm) impl_->device->destroyCubemapRenderTarget(cm);
        cm = impl_->device->createCubemapRenderTarget(faceSz, iota::rhi::TextureFilter::Linear, impl_->workingFormat);
        cubemapDirty = true;
      }
      const int interval = timing.isExporting ? 1 : std::max(1, timing.cubemapUpdateInterval);
      auto& lastRendered = impl_->compCubemapLastRenderFrame[static_cast<size_t>(compIdx)];
      const bool shouldRenderCubemap =
          cubemapDirty || interval <= 1 || lastRendered == 0 ||
          (impl_->renderFrameCounter - lastRendered >= static_cast<uint64_t>(interval));
      if (cm && shouldRenderCubemap) {
        lastRendered = impl_->renderFrameCounter;
        const int savedW = impl_->width;
        const int savedH = impl_->height;
        impl_->width = faceSz;
        impl_->height = faceSz;
        if (outStats) outStats->compositionsRendered += 1;
        for (int face = 0; face < 6; ++face) {
          impl_->activeCubemapFace = face;
          impl_->device->bindCubemapFace(cm, face);
          impl_->device->clear(0.0f, 0.0f, 0.0f, 1.0f);
          for (int elemIdx = 0; elemIdx < static_cast<int>(comp.elements.size()); ++elemIdx) {
            const auto& baseEl = comp.elements[static_cast<size_t>(elemIdx)];
            const auto& el = impl_->resolveAnimatedElement(compIdx, elemIdx, baseEl, compLocalTime, impl_->scratchAnimElem);
            if (el.type == iota::model::ElementType::Null || !getBoolCI(el.props, "visible", true)) continue;
            float layerFade = 1.0f;
            if (!evalElementTimelineState(el, compLocalTime, compDur, layerFade) || layerFade <= 0.001f) continue;
            if (el.type == iota::model::ElementType::CustomShader) {
              impl_->renderCustomShaderElement(project, compIdx, elemIdx, el, rt, rt, compMctx, layerFade, outStats);
              impl_->device->bindCubemapFace(cm, face);
            }
          }
        }
        impl_->activeCubemapFace = -1;
        impl_->width = savedW;
        impl_->height = savedH;

        // Project 360° cubemap onto 2D compTargets[compIdx] as an equirectangular preview
        impl_->device->bindRenderTarget(rt, impl_->width, impl_->height);
        impl_->device->setBlendMode(iota::core::BlendMode::Opaque);
        impl_->device->useShader(impl_->shCubemapEquirect);
        impl_->device->bindCubemapTexture(6, cm);
        impl_->device->setUniformInt(impl_->shCubemapEquirect, "u_envCubemap", 6);
        impl_->device->drawFullscreenQuad();
        if (outStats) outStats->drawCalls += 1;
        continue;
      }
    } else if (impl_->compCubemaps[static_cast<size_t>(compIdx)]) {
      impl_->device->destroyCubemapRenderTarget(impl_->compCubemaps[static_cast<size_t>(compIdx)]);
      impl_->compCubemaps[static_cast<size_t>(compIdx)] = {};
    }

    impl_->device->bindRenderTarget(rt, impl_->width, impl_->height);
    if (compIdx == rootCompIdx) {
      impl_->device->clear(0.03f, 0.03f, 0.045f, 1.0f);
    } else {
      impl_->device->clear(0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (outStats) outStats->compositionsRendered += 1;

    // Pre-scan active inline Track Matte references so matte layers render on demand rather than directly.
    std::unordered_set<int> hiddenMatteIds;
    for (int i = 0; i < static_cast<int>(comp.elements.size()); ++i) {
      const auto& cel = comp.elements[static_cast<size_t>(i)];
      const int tmId = getIntCI(cel.props, "trackMatteLayerId", -1);
      if (tmId >= 0 && tmId != cel.runtimeId()) {
        const std::string tmMode = getStringCI(cel.props, "trackMatteMode", "None");
        if (!asciiEqualsIgnoreCase(tmMode, "None") && !tmMode.empty()) {
          hiddenMatteIds.insert(tmId);
        }
      }
    }

    auto dispatchElementToRt = [&](int eIdx,
                                   const iota::model::Element& elRef,
                                   iota::rhi::RenderTargetHandle& targetRt,
                                   float fadeVal,
                                   bool allowOwnMaskScratch) {
      switch (elRef.type) {
        case iota::model::ElementType::Null:
          break;
        case iota::model::ElementType::Image:
          impl_->renderImageElement(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::Video:
          impl_->renderVideoElement(project, compIdx, eIdx, elRef, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::Shape:
          impl_->renderShapeElement(project, compIdx, eIdx, elRef, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::Bars:
          if (allowOwnMaskScratch && hasActiveMaskProp(elRef.props)) {
            impl_->beginMaskScratchPass();
            impl_->renderBarsElement(project, compIdx, eIdx, elRef, compMctx, providerSlot, fadeVal, outStats);
            impl_->finishMaskScratchPass(targetRt, project, elRef, outStats);
          } else {
            impl_->renderBarsElement(project, compIdx, eIdx, elRef, compMctx, providerSlot, fadeVal, outStats);
          }
          break;
        case iota::model::ElementType::Particles:
          impl_->renderParticlesElement(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::ParticleForm:
          if (allowOwnMaskScratch && hasActiveMaskProp(elRef.props)) {
            impl_->beginMaskScratchPass();
            impl_->renderParticleFormElement(project, compIdx, eIdx, elRef, compMctx, fadeVal, outStats);
            impl_->finishMaskScratchPass(targetRt, project, elRef, outStats);
          } else {
            impl_->renderParticleFormElement(project, compIdx, eIdx, elRef, compMctx, fadeVal, outStats);
          }
          break;
        case iota::model::ElementType::Text:
        case iota::model::ElementType::StatText:
        case iota::model::ElementType::AppLogo:
          if (allowOwnMaskScratch && hasActiveMaskProp(elRef.props)) {
            impl_->beginMaskScratchPass();
            impl_->renderTextElement(project, compIdx, eIdx, elRef, audio, timing, compMctx, fadeVal, outStats);
            impl_->finishMaskScratchPass(targetRt, project, elRef, outStats);
          } else {
            impl_->renderTextElement(project, compIdx, eIdx, elRef, audio, timing, compMctx, fadeVal, outStats);
          }
          break;
        case iota::model::ElementType::BlurEffect:
          impl_->renderBlurEffect(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::RgbSplitEffect:
          impl_->renderRgbSplitEffect(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::MotionBlurEffect:
          impl_->renderMotionBlurEffect(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::ShakeEffect:
          impl_->renderShakeEffect(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          if (targetRt == impl_->compTargets[static_cast<size_t>(compIdx)]) {
            targetRt = impl_->compTargets[static_cast<size_t>(compIdx)];
          }
          break;
        case iota::model::ElementType::TwitchEffect:
          impl_->renderTwitchEffect(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          if (targetRt == impl_->compTargets[static_cast<size_t>(compIdx)]) {
            targetRt = impl_->compTargets[static_cast<size_t>(compIdx)];
          }
          break;
        case iota::model::ElementType::MirrorEffect:
          impl_->renderMirrorEffect(project, compIdx, eIdx, elRef, targetRt, compMctx, fadeVal, outStats);
          break;
        case iota::model::ElementType::CustomShader:
          if (allowOwnMaskScratch && hasActiveMaskProp(elRef.props)) {
            const auto scratchRt = impl_->beginMaskScratchPass();
            impl_->renderCustomShaderElement(project, compIdx, eIdx, elRef, targetRt, scratchRt, compMctx, fadeVal, outStats);
            impl_->finishMaskScratchPass(targetRt, project, elRef, outStats);
          } else {
            impl_->renderCustomShaderElement(project, compIdx, eIdx, elRef, targetRt, targetRt, compMctx, fadeVal, outStats);
          }
          break;
        default:
          break;
      }
    };

    auto applyInlineEffectsStack = [&](const std::vector<iota::model::Element>& fxStack,
                                       iota::rhi::RenderTargetHandle& targetRt,
                                       int synthIdxBase) {
      for (int fxIdx = 0; fxIdx < static_cast<int>(fxStack.size()); ++fxIdx) {
        iota::model::Element fx = fxStack[static_cast<size_t>(fxIdx)];
        if (!getBoolCI(fx.props, "visible", true)) {
          continue;
        }
        float fxFade = 1.0f;
        if (!evalElementTimelineState(fx, compLocalTime, compDur, fxFade) || fxFade <= 0.001f) {
          continue;
        }
        const int fxRid = fx.runtimeId();
        if (fxRid >= 0) {
          currActiveElementIds.insert(fxRid);
        }
        if (fx.type == iota::model::ElementType::BlurEffect) {
          fx.props.setInt("sourceCompositionIndex", 0, 0, 16, "1_appearance");
        } else {
          fx.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
          if (fx.props.contains("targetImage")) {
            fx.props.setString("targetImage", "composition:0", "img composition:0", "1_appearance");
          }
        }
        if (outStats) outStats->elementsEvaluated += 1;
        const int synthIdx = synthIdxBase + fxIdx;
        const auto fxBlend = iota::core::blendModeFromString(getStringCI(fx.props, "blendMode", "Alpha"));
        if (iota::core::isProgrammableBlendMode(fxBlend)) {
          const auto bgSnapTex = impl_->captureCanvasSnapshot(targetRt, outStats);
          auto scratchTarget = impl_->beginMaskScratchPass();
          dispatchElementToRt(synthIdx, fx, scratchTarget, fxFade, false);
          impl_->compositeProgrammableBlend(
              targetRt, impl_->device->renderTargetColorTexture(impl_->maskScratchRt), bgSnapTex, fxBlend, outStats);
        } else {
          impl_->device->bindRenderTarget(targetRt, impl_->width, impl_->height);
          dispatchElementToRt(synthIdx, fx, targetRt, fxFade, true);
          if (targetRt == impl_->compTargets[static_cast<size_t>(compIdx)]) {
            targetRt = impl_->compTargets[static_cast<size_t>(compIdx)];
          }
        }
      }
    };

    for (int elemIdx = 0; elemIdx < static_cast<int>(comp.elements.size()); ++elemIdx) {
      const auto& baseEl = comp.elements[static_cast<size_t>(elemIdx)];
      const auto& el = impl_->resolveAnimatedElement(compIdx, elemIdx, baseEl, compLocalTime, impl_->scratchAnimElem);
      if (el.type == iota::model::ElementType::Null) {
        continue;
      }
      if (!getBoolCI(el.props, "visible", true)) {
        continue;
      }
      const int rid = el.runtimeId();
      if (rid >= 0 && hiddenMatteIds.count(rid) > 0) {
        continue;
      }

      float layerFade = 1.0f;
      if (!evalElementTimelineState(el, compLocalTime, compDur, layerFade)) {
        continue;
      }
      if (rid >= 0 && iota::model::elementSupportsTimelineTrim(el.type)) {
        currActiveElementIds.insert(rid);
      }
      if (layerFade <= 0.001f) {
        continue;
      }

      if (outStats) outStats->elementsEvaluated += 1;

      // Check for active inline Track Matte
      const int tmId = getIntCI(el.props, "trackMatteLayerId", -1);
      const std::string tmMode = getStringCI(el.props, "trackMatteMode", "None");
      int matteIdx = -1;
      if (tmId >= 0 && tmId != rid && !tmMode.empty() && !asciiEqualsIgnoreCase(tmMode, "None")) {
        for (int mi = 0; mi < static_cast<int>(comp.elements.size()); ++mi) {
          if (comp.elements[static_cast<size_t>(mi)].runtimeId() == tmId) {
            matteIdx = mi;
            break;
          }
        }
      }

      bool hasActiveLayerFx = false;
      for (const auto& lfx : baseEl.effects) {
        if (getBoolCI(lfx.props, "visible", true)) {
          hasActiveLayerFx = true;
          break;
        }
      }

      const auto reqBlend = iota::core::blendModeFromString(getStringCI(el.props, "blendMode", "Alpha"));
      const bool useProgBlend = iota::core::isProgrammableBlendMode(reqBlend);

      if (hasActiveLayerFx) {
        // AE-style per-layer Effect Stack: render isolated layer -> run effects -> composite to comp RT
        auto fxRt = impl_->beginLayerFxPass();
        iota::model::Element isolatedEl = el;
        isolatedEl.props.setString("blendMode", "Alpha", "_child Alpha PreMulAlpha Screen Add AddAlpha Opaque", "1_appearance");
        dispatchElementToRt(elemIdx, isolatedEl, fxRt, layerFade, true);
        applyInlineEffectsStack(baseEl.effects, fxRt, 20000 + elemIdx * 128);

        const iota::rhi::TextureHandle fxTex = impl_->device->renderTargetColorTexture(fxRt);
        if (useProgBlend) {
          const auto bgSnapTex = impl_->captureCanvasSnapshot(rt, outStats);
          iota::rhi::TextureHandle srcTexForBlend = fxTex;
          if (matteIdx >= 0) {
            auto scratchTarget = impl_->beginMaskScratchPass();
            impl_->drawQuadWithBufferShader(
                fxTex, makeOrthoProjView(impl_->width, impl_->height),
                {0.0f, 0.0f, static_cast<float>(impl_->width), static_cast<float>(impl_->height)},
                0xFFFFFFFFu, iota::core::BlendMode::Opaque, true, outStats);
            (void)scratchTarget;
            auto matteTarget = impl_->beginTrackMattePass();
            const auto& matteEl = impl_->resolveAnimatedElement(
                compIdx, matteIdx, comp.elements[static_cast<size_t>(matteIdx)], compLocalTime, impl_->scratchMatteElem);
            float matteFade = 1.0f;
            if (evalElementTimelineState(matteEl, compLocalTime, compDur, matteFade) && matteFade > 0.001f) {
              dispatchElementToRt(matteIdx, matteEl, matteTarget, matteFade, false);
            }
            impl_->device->bindRenderTarget(impl_->blurFullA, impl_->width, impl_->height);
            impl_->device->clear(0.0f, 0.0f, 0.0f, 0.0f);
            impl_->finishTrackMattePass(impl_->blurFullA, el, tmMode, outStats);
            srcTexForBlend = impl_->device->renderTargetColorTexture(impl_->blurFullA);
          }
          impl_->compositeProgrammableBlend(rt, srcTexForBlend, bgSnapTex, reqBlend, outStats);
        } else if (matteIdx >= 0) {
          auto scratchTarget = impl_->beginMaskScratchPass();
          impl_->drawQuadWithBufferShader(
              fxTex, makeOrthoProjView(impl_->width, impl_->height),
              {0.0f, 0.0f, static_cast<float>(impl_->width), static_cast<float>(impl_->height)},
              0xFFFFFFFFu, iota::core::BlendMode::Opaque, true, outStats);
          (void)scratchTarget;
          auto matteTarget = impl_->beginTrackMattePass();
          const auto& matteEl = impl_->resolveAnimatedElement(
              compIdx, matteIdx, comp.elements[static_cast<size_t>(matteIdx)], compLocalTime, impl_->scratchMatteElem);
          float matteFade = 1.0f;
          if (evalElementTimelineState(matteEl, compLocalTime, compDur, matteFade) && matteFade > 0.001f) {
            dispatchElementToRt(matteIdx, matteEl, matteTarget, matteFade, false);
          }
          impl_->finishTrackMattePass(rt, el, tmMode, outStats);
        } else {
          iota::core::BlendMode compBlend = iota::core::BlendMode::PreMulAlpha;
          if (reqBlend == iota::core::BlendMode::Add || reqBlend == iota::core::BlendMode::AddAlpha) {
            compBlend = iota::core::BlendMode::Add;
          } else if (reqBlend == iota::core::BlendMode::Screen) {
            compBlend = iota::core::BlendMode::Screen;
          } else if (reqBlend == iota::core::BlendMode::Opaque) {
            compBlend = iota::core::BlendMode::Opaque;
          }
          impl_->device->bindRenderTarget(rt, impl_->width, impl_->height);
          impl_->drawQuadWithBufferShader(
              fxTex, makeOrthoProjView(impl_->width, impl_->height),
              {0.0f, 0.0f, static_cast<float>(impl_->width), static_cast<float>(impl_->height)},
              0xFFFFFFFFu, compBlend, true, outStats);
        }
      } else if (useProgBlend) {
        const auto bgSnapTex = impl_->captureCanvasSnapshot(rt, outStats);
        auto scratchTarget = impl_->beginMaskScratchPass();
        dispatchElementToRt(elemIdx, el, scratchTarget, layerFade, false);

        iota::rhi::TextureHandle srcTexForBlend = impl_->device->renderTargetColorTexture(impl_->maskScratchRt);
        if (matteIdx >= 0) {
          auto matteTarget = impl_->beginTrackMattePass();
          const auto& matteEl = impl_->resolveAnimatedElement(
              compIdx, matteIdx, comp.elements[static_cast<size_t>(matteIdx)], compLocalTime, impl_->scratchMatteElem);
          float matteFade = 1.0f;
          if (evalElementTimelineState(matteEl, compLocalTime, compDur, matteFade) && matteFade > 0.001f) {
            dispatchElementToRt(matteIdx, matteEl, matteTarget, matteFade, false);
          }
          impl_->device->bindRenderTarget(impl_->blurFullA, impl_->width, impl_->height);
          impl_->device->clear(0.0f, 0.0f, 0.0f, 0.0f);
          impl_->finishTrackMattePass(impl_->blurFullA, el, tmMode, outStats);
          srcTexForBlend = impl_->device->renderTargetColorTexture(impl_->blurFullA);
        }
        impl_->compositeProgrammableBlend(rt, srcTexForBlend, bgSnapTex, reqBlend, outStats);
      } else if (matteIdx >= 0) {
        auto scratchTarget = impl_->beginMaskScratchPass();
        dispatchElementToRt(elemIdx, el, scratchTarget, layerFade, false);

        auto matteTarget = impl_->beginTrackMattePass();
        const auto& matteEl = impl_->resolveAnimatedElement(
            compIdx, matteIdx, comp.elements[static_cast<size_t>(matteIdx)], compLocalTime, impl_->scratchMatteElem);
        float matteFade = 1.0f;
        if (evalElementTimelineState(matteEl, compLocalTime, compDur, matteFade) && matteFade > 0.001f) {
          dispatchElementToRt(matteIdx, matteEl, matteTarget, matteFade, false);
        }

        impl_->finishTrackMattePass(rt, el, tmMode, outStats);
      } else {
        dispatchElementToRt(elemIdx, el, rt, layerFade, true);
        rt = impl_->compTargets[static_cast<size_t>(compIdx)];
      }
    }

    // AE-style inline Composition Effects stack (automatically targets this composition's canvas)
    applyInlineEffectsStack(comp.effects, rt, 10000);

    // Intro / outro fade overlay on root rendered composition
    if (compIdx == rootCompIdx) {
      const float introDur = getFloatCI(compProps, "introFadeDuration", 0.0f);
      const float outroDur = getFloatCI(compProps, "outroFadeDuration", 0.0f);
      float introAlpha = 0.0f;
      float outroAlpha = 0.0f;
      if (introDur > 0.001f && compLocalTime < introDur) {
        introAlpha = std::clamp(1.0f - static_cast<float>(compLocalTime / introDur), 0.0f, 1.0f);
      }
      if (outroDur > 0.001f && compDur > outroDur && compLocalTime > (compDur - outroDur)) {
        outroAlpha = std::clamp(static_cast<float>((compLocalTime - (compDur - outroDur)) / outroDur), 0.0f, 1.0f);
      }
      const float fadeAlpha = std::max(introAlpha, outroAlpha);
      if (fadeAlpha > 0.001f) {
        auto fadeCol = getColorArgbCI(compProps, "introFadeColor", {0, 0, 0, 223});
        fadeCol.a = static_cast<uint8_t>(std::clamp(static_cast<float>(fadeCol.a) * fadeAlpha, 0.0f, 255.0f));
        const auto blend = iota::core::blendModeFromString(getStringCI(compProps, "introBlendMode", "Alpha"));
        impl_->drawQuadWithBufferShader(impl_->texWhite,
                                        makeOrthoProjView(impl_->width, impl_->height),
                                        {0.0f, 0.0f, static_cast<float>(impl_->width), static_cast<float>(impl_->height)},
                                        fadeCol.toPackedAbgrU32(),
                                        blend,
                                        false,
                                        outStats);
      }
    }
  }

  for (const int prevRid : impl_->prevActiveElementIds) {
    if (currActiveElementIds.find(prevRid) == currActiveElementIds.end()) {
      impl_->particleSystems.erase(prevRid);
      impl_->particleFormCaches.erase(prevRid);
      impl_->cachedEmitterSamples.erase(prevRid);
      impl_->motionBlurPrevTransforms.erase(prevRid);
      impl_->twitchPrevPoses.erase(prevRid);
      if (auto histIt = impl_->temporalBlurHistories.find(prevRid);
          histIt != impl_->temporalBlurHistories.end()) {
        histIt->second.initialized = false;
      }
      if (auto fbIt = impl_->shaderFeedbackStates.find(prevRid);
          fbIt != impl_->shaderFeedbackStates.end()) {
        fbIt->second.initialized = false;
      }
      if (auto vsIt = impl_->videoStates.find(prevRid); vsIt != impl_->videoStates.end()) {
        vsIt->second.resetSource(impl_->device);
        impl_->videoStates.erase(vsIt);
      }
      impl_->mvarEval.eraseElement(prevRid);
    }
  }
  impl_->prevActiveElementIds = std::move(currActiveElementIds);

  impl_->width = rootW;
  impl_->height = rootH;
  const auto comp0Rt = impl_->compTargets[static_cast<size_t>(rootCompIdx)];
  const auto dstRt = outputTarget ? outputTarget : impl_->finalRt;
  const auto& comp0Props = rootCompProps;

  const float exposureEv = std::clamp(getFloatCI(comp0Props, "exposureEv", 0.0f), -6.0f, 6.0f);
  const float exposure = std::pow(2.0f, exposureEv);
  const bool bloomEnabled = getBoolCI(comp0Props, "bloomEnabled", false);
  const float bloomThreshold = std::max(0.0f, getFloatCI(comp0Props, "bloomThreshold", 0.90f));
  const float bloomSoftKnee = std::clamp(getFloatCI(comp0Props, "bloomSoftKnee", 0.50f), 0.0f, 1.0f);
  const float baseBloomIntensity = std::max(0.0f, getFloatCI(comp0Props, "bloomIntensity", 0.50f));
  float bloomAudioBoost = 0.0f;
  if (comp0Props.contains("measureBloomIntensity")) {
    bloomAudioBoost = std::max(0.0f, impl_->mvarEval.evaluateScalar(
        iota::dsp::MVarEvaluator::makeKey(-100, "comp0_measureBloomIntensity"),
        comp0Props.getMVar("measureBloomIntensity"),
        mctx));
  }
  const float effectiveBloom = bloomEnabled ? (baseBloomIntensity + bloomAudioBoost) : 0.0f;
  const float bloomRadius = std::clamp(getFloatCI(comp0Props, "bloomRadius", 0.72f), 0.05f, 0.98f);
  const float bloomAnamorphic = std::clamp(getFloatCI(comp0Props, "bloomAnamorphic", 0.0f), 0.0f, 1.0f);
  const auto bloomTint = getColorArgbCI(comp0Props, "bloomTint", {255, 255, 255, 255});

  const std::string tonemapStr = getStringCI(comp0Props, "tonemapMode", "None");
  int tonemapInt = 0;
  if (asciiEqualsIgnoreCase(tonemapStr, "ACES")) tonemapInt = 1;
  else if (asciiEqualsIgnoreCase(tonemapStr, "AgX")) tonemapInt = 2;
  else if (asciiEqualsIgnoreCase(tonemapStr, "PBRNeutral")) tonemapInt = 3;
  else if (asciiEqualsIgnoreCase(tonemapStr, "Reinhard")) tonemapInt = 4;

  const float contrast = std::clamp(getFloatCI(comp0Props, "contrast", 1.0f), 0.1f, 4.0f);
  const float saturation = std::clamp(getFloatCI(comp0Props, "saturation", 1.0f), 0.0f, 4.0f);
  const float gamma = std::clamp(getFloatCI(comp0Props, "gamma", 1.0f), 0.1f, 4.0f);
  const float vignette = std::clamp(getFloatCI(comp0Props, "vignette", 0.0f), 0.0f, 1.0f);

  const bool hdrPostActive =
      (effectiveBloom > 1e-4f) || (tonemapInt != 0) ||
      (std::abs(exposureEv) > 1e-4f) || (std::abs(contrast - 1.0f) > 1e-4f) ||
      (std::abs(saturation - 1.0f) > 1e-4f) || (std::abs(gamma - 1.0f) > 1e-4f) ||
      (vignette > 1e-4f);

  if (outStats) {
    outStats->hdrPipelineActive = (impl_->workingFormat == iota::rhi::PixelFormat::Rgba16F);
    outStats->bloomActive = (effectiveBloom > 1e-4f);
  }

  auto runFxaaPass = [&](iota::rhi::RenderTargetHandle srcRt, iota::rhi::RenderTargetHandle outRt) {
    impl_->device->bindRenderTarget(outRt, impl_->width, impl_->height);
    impl_->device->setBlendMode(iota::core::BlendMode::Opaque);
    impl_->device->useShader(impl_->shFxaa);
    impl_->device->bindTexture(0, impl_->device->renderTargetColorTexture(srcRt));
    impl_->device->setUniformInt(impl_->shFxaa, "u_texture", 0);
    impl_->device->setUniformFloat(impl_->shFxaa, "resolutionW", static_cast<float>(impl_->width));
    impl_->device->setUniformFloat(impl_->shFxaa, "resolutionH", static_cast<float>(impl_->height));
    impl_->device->drawFullscreenQuad();
    if (outStats) outStats->drawCalls += 1;
  };

  if (hdrPostActive) {
    const iota::rhi::TextureHandle comp0Tex = impl_->device->renderTargetColorTexture(comp0Rt);
    const iota::rhi::TextureHandle bloomTex = (effectiveBloom > 1e-4f)
        ? impl_->runBloomPipeline(comp0Tex,
                                  exposure,
                                  bloomThreshold,
                                  bloomSoftKnee,
                                  bloomRadius,
                                  bloomAnamorphic,
                                  outStats)
        : impl_->texBlack;

    const auto postTarget = timing.fxaaEnabled ? impl_->tonemapRt : dstRt;
    impl_->device->bindRenderTarget(postTarget, impl_->width, impl_->height);
    impl_->device->setBlendMode(iota::core::BlendMode::Opaque);
    impl_->device->useShader(impl_->shTonemap);
    impl_->device->bindTexture(0, comp0Tex);
    impl_->device->setUniformInt(impl_->shTonemap, "u_sceneTex", 0);
    impl_->device->bindTexture(1, bloomTex);
    impl_->device->setUniformInt(impl_->shTonemap, "u_bloomTex", 1);
    impl_->device->setUniformInt(impl_->shTonemap, "u_tonemapMode", tonemapInt);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_exposure", exposure);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_bloomAmount", effectiveBloom);
    impl_->device->setUniformVec3(impl_->shTonemap,
                                  "u_bloomTint",
                                  static_cast<float>(bloomTint.r) / 255.0f,
                                  static_cast<float>(bloomTint.g) / 255.0f,
                                  static_cast<float>(bloomTint.b) / 255.0f);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_contrast", contrast);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_saturation", saturation);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_gamma", gamma);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_vignette", vignette);
    impl_->device->setUniformFloat(impl_->shTonemap, "u_dither", timing.fxaaEnabled ? 0.0f : 1.0f);
    impl_->device->drawFullscreenQuad();
    if (outStats) outStats->drawCalls += 1;

    if (timing.fxaaEnabled) {
      runFxaaPass(impl_->tonemapRt, dstRt);
    }
    impl_->activeFinalRt = dstRt;
  } else if (timing.fxaaEnabled) {
    runFxaaPass(comp0Rt, dstRt);
    impl_->activeFinalRt = dstRt;
  } else if ((outputTarget && outputTarget != comp0Rt) ||
             impl_->workingFormat != iota::rhi::PixelFormat::Rgba8) {
    impl_->device->bindRenderTarget(dstRt, impl_->width, impl_->height);
    impl_->drawQuadWithBufferShader(impl_->device->renderTargetColorTexture(comp0Rt),
                                    makeOrthoProjView(impl_->width, impl_->height),
                                    {0.0f, 0.0f, static_cast<float>(impl_->width), static_cast<float>(impl_->height)},
                                    0xFFFFFFFFu,
                                    iota::core::BlendMode::Opaque,
                                    true,
                                    outStats,
                                    1.0f);
    impl_->activeFinalRt = dstRt;
  } else {
    impl_->activeFinalRt = comp0Rt;
  }

  impl_->device->bindRenderTarget({}, 0, 0);
  impl_->device->endFrame();

  if (outStats) {
    const auto fStats = impl_->fontCache.stats();
    outStats->cachedGlyphs = fStats.cachedGlyphs;
    outStats->fontUsingDirectWrite = fStats.usingDirectWrite;
    outStats->fontUsingNativeBackend = fStats.usingNativeFontBackend;
    outStats->cachedLocalTextures = static_cast<int>(impl_->localTexCache.size());
    int openVid = 0;
    int offVid = 0;
    for (const auto& [rid, vs] : impl_->videoStates) {
      (void)rid;
      if (vs.decoder && vs.decoder->isOpen()) {
        ++openVid;
      }
      if (vs.offline) {
        ++offVid;
      }
    }
    outStats->activeVideoDecoders = openVid;
    outStats->offlineVideoDecoders = offVid;
    outStats->cpuDspMs = std::chrono::duration<float, std::milli>(dspCpuEnd - frameCpuStart).count();
    outStats->cpuRenderMs =
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frameCpuStart).count();
    outStats->cpuSceneMs = std::max(0.0f, outStats->cpuRenderMs - outStats->cpuDspMs);
    outStats->gpuRenderMs = impl_->device->lastGpuFrameTimeMs();
  }
  return impl_->activeFinalRt;
}

iota::rhi::RenderTargetHandle SceneRenderer::hdrSceneRenderTarget() const noexcept {
  if (!impl_ || impl_->compTargets.empty()) {
    return {};
  }
  return impl_->compTargets[0];
}

iota::rhi::RenderTargetHandle SceneRenderer::finalRenderTarget() const noexcept {
  return impl_->activeFinalRt;
}

iota::rhi::TextureHandle SceneRenderer::finalOutputTexture() const noexcept {
  if (!impl_->device || !impl_->activeFinalRt) {
    return {};
  }
  return impl_->device->renderTargetColorTexture(impl_->activeFinalRt);
}

}  // namespace iota::engine
