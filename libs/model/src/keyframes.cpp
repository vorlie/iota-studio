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

#include "iota/model/keyframes.hpp"

#include "iota/model/measured_var.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace iota::model {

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

const PropertyEntry* findEntryCI(const PropertyBag& bag, std::string_view key) noexcept {
  if (const auto* exact = bag.find(key)) return exact;
  for (const auto& item : bag.items()) {
    if (eqCI(item.key, key)) return &item.entry;
  }
  return nullptr;
}

PropertyEntry* findEntryMutCI(PropertyBag& bag, std::string_view key) noexcept {
  if (auto* exact = bag.find(key)) return exact;
  for (auto& item : bag.items()) {
    if (eqCI(item.key, key)) return &item.entry;
  }
  return nullptr;
}

const PropertyEntry* findChildCI(const PropertyEntry& parent, std::string_view key) noexcept {
  if (const auto* exact = parent.findChild(key)) return exact;
  for (const auto& c : parent.children) {
    if (eqCI(c.key, key)) return &c.entry;
  }
  return nullptr;
}

PropertyEntry* findChildMutCI(PropertyEntry& parent, std::string_view key) noexcept {
  if (auto* exact = parent.findChild(key)) return exact;
  for (auto& c : parent.children) {
    if (eqCI(c.key, key)) return &c.entry;
  }
  return nullptr;
}

float keyframeAsFloat(const KeyframeValue& v, float fallback = 0.0f) noexcept {
  if (const auto* f = std::get_if<float>(&v)) return *f;
  if (const auto* i = std::get_if<int64_t>(&v)) return static_cast<float>(*i);
  if (const auto* b = std::get_if<bool>(&v)) return *b ? 1.0f : 0.0f;
  if (const auto* v2 = std::get_if<iota::core::Vec2>(&v)) return v2->x;
  return fallback;
}

int64_t keyframeAsInt(const KeyframeValue& v, int64_t fallback = 0) noexcept {
  if (const auto* i = std::get_if<int64_t>(&v)) return *i;
  if (const auto* f = std::get_if<float>(&v)) return static_cast<int64_t>(std::llround(*f));
  if (const auto* b = std::get_if<bool>(&v)) return *b ? 1 : 0;
  return fallback;
}

iota::core::Vec2 keyframeAsVec2(const KeyframeValue& v) noexcept {
  if (const auto* v2 = std::get_if<iota::core::Vec2>(&v)) return *v2;
  if (const auto* f = std::get_if<float>(&v)) return {*f, *f};
  if (const auto* i = std::get_if<int64_t>(&v)) {
    const float fv = static_cast<float>(*i);
    return {fv, fv};
  }
  return {};
}

iota::core::ColorRgba keyframeAsColorRgba(const KeyframeValue& v) noexcept {
  if (const auto* c = std::get_if<iota::core::ColorRgba>(&v)) return *c;
  if (const auto* hs = std::get_if<iota::core::ColorHslaNorm>(&v)) return hs->toRgba();
  if (const auto* i = std::get_if<int64_t>(&v)) {
    return iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*i));
  }
  return {255, 255, 255, 255};
}

iota::core::ColorHslaNorm keyframeAsColorHsla(const KeyframeValue& v) noexcept {
  if (const auto* hs = std::get_if<iota::core::ColorHslaNorm>(&v)) return *hs;
  if (const auto* c = std::get_if<iota::core::ColorRgba>(&v)) {
    return iota::core::ColorHslaNorm::fromRgba(*c);
  }
  if (const auto* i = std::get_if<int64_t>(&v)) {
    return iota::core::ColorHslaNorm::fromRgba(
        iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*i)));
  }
  return {};
}

bool keyframeAsBool(const KeyframeValue& v) noexcept {
  if (const auto* b = std::get_if<bool>(&v)) return *b;
  if (const auto* i = std::get_if<int64_t>(&v)) return *i != 0;
  if (const auto* f = std::get_if<float>(&v)) return *f >= 0.5f;
  return false;
}

KeyframeValueType inferTypeFromEntry(const PropertyEntry& entry) noexcept {
  const auto spec = parseTypeTag(entry.typeTag);
  switch (spec.tag) {
    case PropertyTypeTag::Int:
    case PropertyTypeTag::HiddenInt:
      return KeyframeValueType::Int;
    case PropertyTypeTag::Vec2f:
    case PropertyTypeTag::MVarVec2f:
      return KeyframeValueType::Vec2;
    case PropertyTypeTag::ColorRgb:
    case PropertyTypeTag::ColorRgba:
    case PropertyTypeTag::ColorRgbHl:
      return KeyframeValueType::ColorRgba;
    case PropertyTypeTag::ColorHsla4f:
    case PropertyTypeTag::ColorHslaAlpha4f:
      return KeyframeValueType::ColorHsla;
    case PropertyTypeTag::Bool:
    case PropertyTypeTag::ProBool:
      return KeyframeValueType::Bool;
    case PropertyTypeTag::Text:
    case PropertyTypeTag::ProText:
    case PropertyTypeTag::CodeText:
    case PropertyTypeTag::Image:
    case PropertyTypeTag::ParticleImage:
    case PropertyTypeTag::Asset:
    case PropertyTypeTag::ProAsset:
    case PropertyTypeTag::Select:
    case PropertyTypeTag::Child:
      return KeyframeValueType::String;
    case PropertyTypeTag::Float:
    case PropertyTypeTag::MVarFloat:
      return KeyframeValueType::Float;
    default:
      break;
  }

  if (std::holds_alternative<int64_t>(entry.value)) return KeyframeValueType::Int;
  if (std::holds_alternative<bool>(entry.value)) return KeyframeValueType::Bool;
  if (const auto* sv = std::get_if<std::string>(&entry.value)) {
    if (iota::core::parseF2(*sv)) return KeyframeValueType::Vec2;
    if (iota::core::parseHsla4f(*sv)) return KeyframeValueType::ColorHsla;
    return KeyframeValueType::String;
  }
  return KeyframeValueType::Float;
}

KeyframeValue readValueFromEntry(const PropertyEntry& entry, KeyframeValueType valType) {
  switch (valType) {
    case KeyframeValueType::Int: {
      if (const auto* i = std::get_if<int64_t>(&entry.value)) return *i;
      if (const auto* d = std::get_if<double>(&entry.value)) return static_cast<int64_t>(*d);
      if (const auto* b = std::get_if<bool>(&entry.value)) return int64_t{*b ? 1 : 0};
      return int64_t{0};
    }
    case KeyframeValueType::Vec2: {
      if (const auto* s = std::get_if<std::string>(&entry.value)) {
        if (auto v2 = iota::core::parseF2(*s)) return *v2;
        const auto mv = parseMVarString(*s);
        for (const auto& sl : mv.slots) {
          if (eqCI(sl.measureWhat, "Constant")) return iota::core::Vec2{sl.a, sl.b};
        }
      }
      return iota::core::Vec2{};
    }
    case KeyframeValueType::ColorRgba: {
      if (const auto* i = std::get_if<int64_t>(&entry.value)) {
        return iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*i));
      }
      if (const auto* d = std::get_if<double>(&entry.value)) {
        return iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*d));
      }
      return iota::core::ColorRgba{255, 255, 255, 255};
    }
    case KeyframeValueType::ColorHsla: {
      if (const auto* s = std::get_if<std::string>(&entry.value)) {
        if (auto hs = iota::core::parseHsla4f(*s)) return *hs;
      }
      if (const auto* i = std::get_if<int64_t>(&entry.value)) {
        return iota::core::ColorHslaNorm::fromRgba(
            iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*i)));
      }
      return iota::core::ColorHslaNorm{};
    }
    case KeyframeValueType::Bool: {
      if (const auto* b = std::get_if<bool>(&entry.value)) return *b;
      if (const auto* i = std::get_if<int64_t>(&entry.value)) return (*i != 0);
      if (const auto* d = std::get_if<double>(&entry.value)) return (*d != 0.0);
      return false;
    }
    case KeyframeValueType::String: {
      if (const auto* s = std::get_if<std::string>(&entry.value)) return *s;
      return std::string{};
    }
    case KeyframeValueType::Float:
    default: {
      if (const auto* d = std::get_if<double>(&entry.value)) return static_cast<float>(*d);
      if (const auto* i = std::get_if<int64_t>(&entry.value)) return static_cast<float>(*i);
      if (const auto* b = std::get_if<bool>(&entry.value)) return *b ? 1.0f : 0.0f;
      if (const auto* s = std::get_if<std::string>(&entry.value)) {
        const auto mv = parseMVarString(*s);
        for (const auto& sl : mv.slots) {
          if (eqCI(sl.measureWhat, "Constant")) return sl.a;
        }
      }
      return 0.0f;
    }
  }
}

void writeEntryFromKeyframeValue(PropertyEntry& entry, const KeyframeValue& val) {
  const auto spec = parseTypeTag(entry.typeTag);
  if (spec.tag == PropertyTypeTag::MVarFloat || spec.tag == PropertyTypeTag::MVarVec2f) {
    MVariableFloat mv{};
    if (const auto* s = std::get_if<std::string>(&entry.value)) {
      mv = parseMVarString(*s);
    }
    MVariableFloat rebuilt;
    if (spec.tag == PropertyTypeTag::MVarVec2f) {
      const auto v2 = keyframeAsVec2(val);
      rebuilt.slots.push_back(MeasuredVar{"Constant", v2.x, v2.y});
    } else {
      const float f = keyframeAsFloat(val);
      rebuilt.slots.push_back(MeasuredVar{"Constant", f, f});
    }
    for (const auto& sl : mv.slots) {
      if (!sl.measureWhat.empty() && !eqCI(sl.measureWhat, "Nothing") && !eqCI(sl.measureWhat, "Constant")) {
        rebuilt.slots.push_back(sl);
      }
    }
    entry.value = formatMVarString(rebuilt);
    return;
  }

  switch (spec.tag) {
    case PropertyTypeTag::Bool:
    case PropertyTypeTag::ProBool:
      entry.value = int64_t{keyframeAsBool(val) ? 1 : 0};
      return;
    case PropertyTypeTag::Int:
    case PropertyTypeTag::HiddenInt:
      entry.value = keyframeAsInt(val);
      return;
    case PropertyTypeTag::Vec2f:
      entry.value = iota::core::formatF2(keyframeAsVec2(val));
      return;
    case PropertyTypeTag::ColorRgb:
    case PropertyTypeTag::ColorRgba:
    case PropertyTypeTag::ColorRgbHl:
      entry.value = static_cast<int64_t>(keyframeAsColorRgba(val).toArgbInt32());
      return;
    case PropertyTypeTag::ColorHsla4f:
    case PropertyTypeTag::ColorHslaAlpha4f:
      entry.value = iota::core::formatHsla4f(keyframeAsColorHsla(val));
      return;
    case PropertyTypeTag::Text:
    case PropertyTypeTag::ProText:
    case PropertyTypeTag::CodeText:
    case PropertyTypeTag::Image:
    case PropertyTypeTag::ParticleImage:
    case PropertyTypeTag::Asset:
    case PropertyTypeTag::ProAsset:
    case PropertyTypeTag::Select:
    case PropertyTypeTag::Child:
      if (std::holds_alternative<std::string>(val)) {
        entry.value = std::get<std::string>(val);
      }
      return;
    case PropertyTypeTag::Float:
      entry.value = static_cast<double>(keyframeAsFloat(val));
      return;
    default:
      break;
  }

  if (const auto* f = std::get_if<float>(&val)) {
    entry.value = static_cast<double>(*f);
  } else if (const auto* i = std::get_if<int64_t>(&val)) {
    entry.value = *i;
  } else if (const auto* v2 = std::get_if<iota::core::Vec2>(&val)) {
    entry.value = iota::core::formatF2(*v2);
  } else if (const auto* c = std::get_if<iota::core::ColorRgba>(&val)) {
    entry.value = static_cast<int64_t>(c->toArgbInt32());
  } else if (const auto* hs = std::get_if<iota::core::ColorHslaNorm>(&val)) {
    entry.value = iota::core::formatHsla4f(*hs);
  } else if (const auto* b = std::get_if<bool>(&val)) {
    entry.value = int64_t{*b ? 1 : 0};
  } else if (const auto* s = std::get_if<std::string>(&val)) {
    entry.value = *s;
  }
}

float evalCubic1D(float u, float p0, float p1, float p2, float p3) noexcept {
  const float inv = 1.0f - u;
  return inv * inv * inv * p0 + 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u * p3;
}

float evalCubic1DDeriv(float u, float p0, float p1, float p2, float p3) noexcept {
  const float inv = 1.0f - u;
  return 3.0f * inv * inv * (p1 - p0) + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (p3 - p2);
}

void legacyEasingControlPoints(
    const Keyframe& k0, float& x1, float& y1, float& x2, float& y2) noexcept {
  switch (k0.easing) {
    case KeyframeEasing::EaseIn:
      x1 = 0.42f; y1 = 0.0f; x2 = 1.0f; y2 = 1.0f;
      break;
    case KeyframeEasing::EaseOut:
      x1 = 0.0f; y1 = 0.0f; x2 = 0.58f; y2 = 1.0f;
      break;
    case KeyframeEasing::EaseInOut:
      x1 = 0.42f; y1 = 0.0f; x2 = 0.58f; y2 = 1.0f;
      break;
    case KeyframeEasing::CubicBezier:
      x1 = std::clamp(k0.cp1x, 0.0f, 1.0f);
      y1 = k0.cp1y;
      x2 = std::clamp(k0.cp2x, 0.0f, 1.0f);
      y2 = k0.cp2y;
      break;
    case KeyframeEasing::Linear:
    default:
      x1 = 1.0f / 3.0f; y1 = 1.0f / 3.0f; x2 = 2.0f / 3.0f; y2 = 2.0f / 3.0f;
      break;
  }
}

float keyframeScalarOrComponent(const KeyframeTrack& track, int keyIdx, int componentIdx) noexcept {
  const auto& v = track.keyframes[static_cast<size_t>(keyIdx)].value;
  switch (track.valueType) {
    case KeyframeValueType::Int:
      return static_cast<float>(keyframeAsInt(v));
    case KeyframeValueType::Vec2: {
      const auto v2 = keyframeAsVec2(v);
      return (componentIdx == 1) ? v2.y : v2.x;
    }
    case KeyframeValueType::Bool:
      return keyframeAsBool(v) ? 1.0f : 0.0f;
    case KeyframeValueType::Float:
    default:
      return keyframeAsFloat(v);
  }
}

float colorRgbaDist(const iota::core::ColorRgba& a, const iota::core::ColorRgba& b) noexcept {
  float fa[4]{}, fb[4]{};
  a.toFloat4(fa);
  b.toFloat4(fb);
  float s = 0.0f;
  for (int i = 0; i < 4; ++i) {
    const float d = fb[i] - fa[i];
    s += d * d;
  }
  return std::sqrt(s);
}

float colorHslaDist(const iota::core::ColorHslaNorm& a, const iota::core::ColorHslaNorm& b) noexcept {
  const float dh = b.h - a.h;
  const float ds = b.s - a.s;
  const float dl = b.l - a.l;
  const float da = b.a - a.a;
  return std::sqrt(dh * dh + ds * ds + dl * dl + da * da);
}

float segmentDistance(const KeyframeTrack& track, int segIdx) noexcept {
  const auto& k0 = track.keyframes[static_cast<size_t>(segIdx)];
  const auto& k1 = track.keyframes[static_cast<size_t>(segIdx + 1)];
  switch (track.valueType) {
    case KeyframeValueType::Vec2: {
      const auto a = keyframeAsVec2(k0.value);
      const auto b = keyframeAsVec2(k1.value);
      return std::hypot(b.x - a.x, b.y - a.y);
    }
    case KeyframeValueType::ColorRgba:
      return colorRgbaDist(keyframeAsColorRgba(k0.value), keyframeAsColorRgba(k1.value));
    case KeyframeValueType::ColorHsla:
      return colorHslaDist(keyframeAsColorHsla(k0.value), keyframeAsColorHsla(k1.value));
    case KeyframeValueType::Int:
      return static_cast<float>(keyframeAsInt(k1.value) - keyframeAsInt(k0.value));
    case KeyframeValueType::Float:
    default:
      return keyframeAsFloat(k1.value) - keyframeAsFloat(k0.value);
  }
}

}  // namespace

std::string_view keyframeEasingToString(KeyframeEasing easing) noexcept {
  switch (easing) {
    case KeyframeEasing::Hold: return "hold";
    case KeyframeEasing::EaseIn: return "easeIn";
    case KeyframeEasing::EaseOut: return "easeOut";
    case KeyframeEasing::EaseInOut: return "easeInOut";
    case KeyframeEasing::CubicBezier: return "bezier";
    case KeyframeEasing::Linear:
    default:
      return "linear";
  }
}

KeyframeEasing keyframeEasingFromString(std::string_view name) noexcept {
  if (eqCI(name, "hold") || eqCI(name, "step")) return KeyframeEasing::Hold;
  if (eqCI(name, "easeIn") || eqCI(name, "ease_in")) return KeyframeEasing::EaseIn;
  if (eqCI(name, "easeOut") || eqCI(name, "ease_out")) return KeyframeEasing::EaseOut;
  if (eqCI(name, "easeInOut") || eqCI(name, "ease_in_out")) return KeyframeEasing::EaseInOut;
  if (eqCI(name, "bezier") || eqCI(name, "cubicBezier") || eqCI(name, "cubic_bezier")) {
    return KeyframeEasing::CubicBezier;
  }
  return KeyframeEasing::Linear;
}

std::string_view keyframeTangentModeToString(KeyframeTangentMode mode) noexcept {
  switch (mode) {
    case KeyframeTangentMode::Auto: return "auto";
    case KeyframeTangentMode::Broken: return "broken";
    case KeyframeTangentMode::Continuous:
    default:
      return "continuous";
  }
}

KeyframeTangentMode keyframeTangentModeFromString(std::string_view name) noexcept {
  if (eqCI(name, "auto")) return KeyframeTangentMode::Auto;
  if (eqCI(name, "broken") || eqCI(name, "free")) return KeyframeTangentMode::Broken;
  return KeyframeTangentMode::Continuous;
}

std::string_view keyframeValueTypeToString(KeyframeValueType type) noexcept {
  switch (type) {
    case KeyframeValueType::Int: return "int";
    case KeyframeValueType::Vec2: return "vec2";
    case KeyframeValueType::ColorRgba: return "colorRgba";
    case KeyframeValueType::ColorHsla: return "colorHsla";
    case KeyframeValueType::Bool: return "bool";
    case KeyframeValueType::String: return "string";
    case KeyframeValueType::Float:
    default:
      return "float";
  }
}

KeyframeValueType keyframeValueTypeFromString(std::string_view name) noexcept {
  if (eqCI(name, "int") || eqCI(name, "int64")) return KeyframeValueType::Int;
  if (eqCI(name, "vec2") || eqCI(name, "f2")) return KeyframeValueType::Vec2;
  if (eqCI(name, "colorRgba") || eqCI(name, "rgba") || eqCI(name, "color")) {
    return KeyframeValueType::ColorRgba;
  }
  if (eqCI(name, "colorHsla") || eqCI(name, "hsla")) return KeyframeValueType::ColorHsla;
  if (eqCI(name, "bool")) return KeyframeValueType::Bool;
  if (eqCI(name, "string") || eqCI(name, "str")) return KeyframeValueType::String;
  return KeyframeValueType::Float;
}

float solveCubicBezierParamU(float t, float cp1x, float cp2x) noexcept {
  const float tc = std::clamp(t, 0.0f, 1.0f);
  if (tc <= 0.0f) return 0.0f;
  if (tc >= 1.0f) return 1.0f;

  const float x1 = std::clamp(cp1x, 0.0f, 1.0f);
  const float x2 = std::clamp(cp2x, 0.0f, 1.0f);

  float lo = 0.0f;
  float hi = 1.0f;
  float u = tc;
  for (int iter = 0; iter < 8; ++iter) {
    const float x = evalCubic1D(u, 0.0f, x1, x2, 1.0f);
    const float err = x - tc;
    if (std::abs(err) < 1e-5f) {
      return u;
    }
    if (err < 0.0f) {
      lo = std::max(lo, u);
    } else {
      hi = std::min(hi, u);
    }
    const float dx = evalCubic1DDeriv(u, 0.0f, x1, x2, 1.0f);
    if (std::abs(dx) > 1e-5f) {
      const float cand = u - err / dx;
      if (cand > lo && cand < hi) {
        u = cand;
        continue;
      }
    }
    u = 0.5f * (lo + hi);
  }
  for (int iter = 0; iter < 12; ++iter) {
    const float x = evalCubic1D(u, 0.0f, x1, x2, 1.0f);
    if (std::abs(x - tc) < 1e-5f) break;
    if (x < tc) lo = u;
    else hi = u;
    u = 0.5f * (lo + hi);
  }
  return u;
}

float evalCubicBezierEasing(
    float t, float cp1x, float cp1y, float cp2x, float cp2y) noexcept {
  const float tc = std::clamp(t, 0.0f, 1.0f);
  if (tc <= 0.0f) return 0.0f;
  if (tc >= 1.0f) return 1.0f;
  const float u = solveCubicBezierParamU(tc, cp1x, cp2x);
  return evalCubic1D(u, 0.0f, cp1y, cp2y, 1.0f);
}

float evalEasingFactor(
    float t, KeyframeEasing easing, float cp1x, float cp1y, float cp2x, float cp2y) noexcept {
  const float u = std::clamp(t, 0.0f, 1.0f);
  switch (easing) {
    case KeyframeEasing::Hold:
      return (u >= 1.0f) ? 1.0f : 0.0f;
    case KeyframeEasing::EaseIn:
      return evalCubicBezierEasing(u, 0.42f, 0.0f, 1.0f, 1.0f);
    case KeyframeEasing::EaseOut:
      return evalCubicBezierEasing(u, 0.0f, 0.0f, 0.58f, 1.0f);
    case KeyframeEasing::EaseInOut:
      return evalCubicBezierEasing(u, 0.42f, 0.0f, 0.58f, 1.0f);
    case KeyframeEasing::CubicBezier:
      return evalCubicBezierEasing(u, cp1x, cp1y, cp2x, cp2y);
    case KeyframeEasing::Linear:
    default:
      return u;
  }
}

bool getSegmentCubicBezier(
    const KeyframeTrack& track,
    int segIdx,
    KeyframeSegmentBezier& out,
    int componentIdx) noexcept {
  const int n = static_cast<int>(track.keyframes.size());
  if (segIdx < 0 || segIdx + 1 >= n) {
    return false;
  }
  const auto& k0 = track.keyframes[static_cast<size_t>(segIdx)];
  const auto& k1 = track.keyframes[static_cast<size_t>(segIdx + 1)];
  const double dt = k1.timeSec - k0.timeSec;
  out.t0 = k0.timeSec;
  out.t1 = k1.timeSec;

  if (componentIdx < 0) {
    out.v0 = 0.0f;
    out.v1 = segmentDistance(track, segIdx);
  } else {
    out.v0 = keyframeScalarOrComponent(track, segIdx, componentIdx);
    out.v1 = keyframeScalarOrComponent(track, segIdx + 1, componentIdx);
  }

  if (dt <= 1e-9 || k0.easing == KeyframeEasing::Hold) {
    out.isHold = true;
    out.x1 = 1.0f / 3.0f;
    out.p1v = out.v0;
    out.x2 = 2.0f / 3.0f;
    out.p2v = out.v0;
    return true;
  }

  out.isHold = false;
  float lx1 = 0.0f, ly1 = 0.0f, lx2 = 1.0f, ly2 = 1.0f;
  legacyEasingControlPoints(k0, lx1, ly1, lx2, ly2);

  if (k0.hasTangents) {
    out.x1 = std::clamp(k0.outInfluence, 0.01f, 1.0f);
    out.p1v = out.v0 + k0.outSpeed * static_cast<float>(dt) * out.x1;
  } else {
    out.x1 = lx1;
    out.p1v = out.v0 + (out.v1 - out.v0) * ly1;
  }

  if (k1.hasTangents) {
    const float inInf = std::clamp(k1.inInfluence, 0.01f, 1.0f);
    out.x2 = 1.0f - inInf;
    out.p2v = out.v1 - k1.inSpeed * static_cast<float>(dt) * inInf;
  } else {
    out.x2 = lx2;
    out.p2v = out.v0 + (out.v1 - out.v0) * ly2;
  }
  return true;
}

KeyframeValue evaluateKeyframeTrack(const KeyframeTrack& track, double timeSec) noexcept {
  const auto& kfs = track.keyframes;
  if (kfs.empty()) {
    switch (track.valueType) {
      case KeyframeValueType::Int: return int64_t{0};
      case KeyframeValueType::Vec2: return iota::core::Vec2{};
      case KeyframeValueType::ColorRgba: return iota::core::ColorRgba{};
      case KeyframeValueType::ColorHsla: return iota::core::ColorHslaNorm{};
      case KeyframeValueType::Bool: return false;
      case KeyframeValueType::String: return std::string{};
      case KeyframeValueType::Float:
      default:
        return 0.0f;
    }
  }
  if (timeSec <= kfs.front().timeSec) {
    return kfs.front().value;
  }
  if (timeSec >= kfs.back().timeSec) {
    return kfs.back().value;
  }

  auto it = std::upper_bound(kfs.begin(), kfs.end(), timeSec,
                             [](double t, const Keyframe& k) { return t < k.timeSec; });
  if (it == kfs.begin()) return kfs.front().value;
  if (it == kfs.end()) return kfs.back().value;

  const int segIdx = static_cast<int>(it - kfs.begin()) - 1;
  const auto& k0 = kfs[static_cast<size_t>(segIdx)];
  const auto& k1 = kfs[static_cast<size_t>(segIdx + 1)];
  const double dt = k1.timeSec - k0.timeSec;
  if (dt <= 1e-9 || k0.easing == KeyframeEasing::Hold ||
      track.valueType == KeyframeValueType::Bool || track.valueType == KeyframeValueType::String) {
    return k0.value;
  }

  const float rawT = static_cast<float>((timeSec - k0.timeSec) / dt);

  if (k0.hasTangents || k1.hasTangents) {
    if (track.valueType == KeyframeValueType::Float || track.valueType == KeyframeValueType::Int) {
      KeyframeSegmentBezier seg;
      if (getSegmentCubicBezier(track, segIdx, seg, 0)) {
        const float u = solveCubicBezierParamU(rawT, seg.x1, seg.x2);
        const float val = evalCubic1D(u, seg.v0, seg.p1v, seg.p2v, seg.v1);
        if (track.valueType == KeyframeValueType::Int) {
          return static_cast<int64_t>(std::llround(static_cast<double>(val)));
        }
        return val;
      }
    } else {
      KeyframeSegmentBezier seg;
      if (getSegmentCubicBezier(track, segIdx, seg, -1)) {
        const float dist = seg.v1;
        const float u = solveCubicBezierParamU(rawT, seg.x1, seg.x2);
        const float s = evalCubic1D(u, seg.v0, seg.p1v, seg.p2v, seg.v1);
        const float e = (dist > 1e-6f) ? (s / dist) : evalEasingFactor(rawT, k0.easing, k0.cp1x, k0.cp1y, k0.cp2x, k0.cp2y);
        if (track.valueType == KeyframeValueType::Vec2) {
          const auto v0 = keyframeAsVec2(k0.value);
          const auto v1 = keyframeAsVec2(k1.value);
          return iota::core::Vec2{v0.x + (v1.x - v0.x) * e, v0.y + (v1.y - v0.y) * e};
        }
        if (track.valueType == KeyframeValueType::ColorRgba) {
          return iota::core::ColorRgba::lerp(keyframeAsColorRgba(k0.value), keyframeAsColorRgba(k1.value), e);
        }
        if (track.valueType == KeyframeValueType::ColorHsla) {
          return iota::core::ColorHslaNorm::lerp(keyframeAsColorHsla(k0.value), keyframeAsColorHsla(k1.value), e);
        }
      }
    }
  }

  const float e = evalEasingFactor(rawT, k0.easing, k0.cp1x, k0.cp1y, k0.cp2x, k0.cp2y);

  switch (track.valueType) {
    case KeyframeValueType::Int: {
      const double v0 = static_cast<double>(keyframeAsInt(k0.value));
      const double v1 = static_cast<double>(keyframeAsInt(k1.value));
      return static_cast<int64_t>(std::llround(v0 + (v1 - v0) * static_cast<double>(e)));
    }
    case KeyframeValueType::Vec2: {
      const auto v0 = keyframeAsVec2(k0.value);
      const auto v1 = keyframeAsVec2(k1.value);
      return iota::core::Vec2{v0.x + (v1.x - v0.x) * e, v0.y + (v1.y - v0.y) * e};
    }
    case KeyframeValueType::ColorRgba: {
      return iota::core::ColorRgba::lerp(keyframeAsColorRgba(k0.value), keyframeAsColorRgba(k1.value), e);
    }
    case KeyframeValueType::ColorHsla: {
      return iota::core::ColorHslaNorm::lerp(keyframeAsColorHsla(k0.value), keyframeAsColorHsla(k1.value), e);
    }
    case KeyframeValueType::Float:
    default: {
      const float v0 = keyframeAsFloat(k0.value);
      const float v1 = keyframeAsFloat(k1.value);
      return v0 + (v1 - v0) * e;
    }
  }
}

float evaluateKeyframeTrackSpeed(const KeyframeTrack& track, double timeSec) noexcept {
  const auto& kfs = track.keyframes;
  const int n = static_cast<int>(kfs.size());
  if (n < 2 || timeSec < kfs.front().timeSec || timeSec > kfs.back().timeSec) {
    return 0.0f;
  }
  if (track.valueType == KeyframeValueType::Bool || track.valueType == KeyframeValueType::String) {
    return 0.0f;
  }

  int segIdx = 0;
  if (timeSec >= kfs.back().timeSec) {
    segIdx = n - 2;
  } else {
    auto it = std::upper_bound(kfs.begin(), kfs.end(), timeSec,
                               [](double t, const Keyframe& k) { return t < k.timeSec; });
    segIdx = std::clamp(static_cast<int>(it - kfs.begin()) - 1, 0, n - 2);
  }

  const auto& k0 = kfs[static_cast<size_t>(segIdx)];
  const auto& k1 = kfs[static_cast<size_t>(segIdx + 1)];
  const double dt = k1.timeSec - k0.timeSec;
  if (dt <= 1e-9 || k0.easing == KeyframeEasing::Hold) {
    return 0.0f;
  }

  const int compIdx =
      (track.valueType == KeyframeValueType::Float || track.valueType == KeyframeValueType::Int) ? 0 : -1;
  KeyframeSegmentBezier seg;
  if (!getSegmentCubicBezier(track, segIdx, seg, compIdx) || seg.isHold) {
    return 0.0f;
  }

  const float rawT = static_cast<float>(std::clamp((timeSec - k0.timeSec) / dt, 0.0, 1.0));
  const float u = solveCubicBezierParamU(rawT, seg.x1, seg.x2);
  const float dx_du = evalCubic1DDeriv(u, 0.0f, seg.x1, seg.x2, 1.0f);
  const float dv_du = evalCubic1DDeriv(u, seg.v0, seg.p1v, seg.p2v, seg.v1);
  if (std::abs(dx_du) > 1e-4f) {
    return dv_du / (static_cast<float>(dt) * dx_du);
  }
  const float epsT = 2e-4f;
  const float tA = std::max(0.0f, rawT - epsT);
  const float tB = std::min(1.0f, rawT + epsT);
  const float spanT = tB - tA;
  if (spanT <= 1e-6f) return 0.0f;
  const float vA = evalCubic1D(solveCubicBezierParamU(tA, seg.x1, seg.x2), seg.v0, seg.p1v, seg.p2v, seg.v1);
  const float vB = evalCubic1D(solveCubicBezierParamU(tB, seg.x1, seg.x2), seg.v0, seg.p1v, seg.p2v, seg.v1);
  return (vB - vA) / (static_cast<float>(dt) * spanT);
}

void recomputeAutoTangents(KeyframeTrack& track) noexcept {
  const int n = static_cast<int>(track.keyframes.size());
  if (n == 0) return;
  const bool is1D =
      (track.valueType == KeyframeValueType::Float || track.valueType == KeyframeValueType::Int);

  for (int i = 0; i < n; ++i) {
    auto& kf = track.keyframes[static_cast<size_t>(i)];
    if (!kf.hasTangents || kf.tangentMode != KeyframeTangentMode::Auto) continue;
    kf.inInfluence = 1.0f / 3.0f;
    kf.outInfluence = 1.0f / 3.0f;
    if (i == 0 || i == n - 1) {
      kf.inSpeed = 0.0f;
      kf.outSpeed = 0.0f;
      continue;
    }

    const double tPrev = track.keyframes[static_cast<size_t>(i - 1)].timeSec;
    const double tCur = kf.timeSec;
    const double tNext = track.keyframes[static_cast<size_t>(i + 1)].timeSec;
    const double dtPrev = std::max(1e-5, tCur - tPrev);
    const double dtNext = std::max(1e-5, tNext - tCur);

    if (is1D) {
      const float vPrev = keyframeScalarOrComponent(track, i - 1, 0);
      const float vCur = keyframeScalarOrComponent(track, i, 0);
      const float vNext = keyframeScalarOrComponent(track, i + 1, 0);
      const float d1 = vCur - vPrev;
      const float d2 = vNext - vCur;
      if (d1 * d2 <= 0.0f) {
        kf.inSpeed = 0.0f;
        kf.outSpeed = 0.0f;
      } else {
        const float slope = (vNext - vPrev) / static_cast<float>(dtPrev + dtNext);
        kf.inSpeed = slope;
        kf.outSpeed = slope;
      }
    } else {
      const float sPrev = segmentDistance(track, i - 1) / static_cast<float>(dtPrev);
      const float sNext = segmentDistance(track, i) / static_cast<float>(dtNext);
      const float avg = 0.5f * (sPrev + sNext);
      kf.inSpeed = avg;
      kf.outSpeed = avg;
    }
  }
}

void applyKeyframeEasingPreset(KeyframeTrack& track, int keyIdx, KeyframeEasing preset) noexcept {
  const int n = static_cast<int>(track.keyframes.size());
  if (keyIdx < 0 || keyIdx >= n) return;
  auto& kf = track.keyframes[static_cast<size_t>(keyIdx)];
  const bool is1D =
      (track.valueType == KeyframeValueType::Float || track.valueType == KeyframeValueType::Int);

  auto linearSpeedToPrev = [&]() noexcept -> float {
    if (keyIdx <= 0) return 0.0f;
    const double dt = std::max(1e-5, kf.timeSec - track.keyframes[static_cast<size_t>(keyIdx - 1)].timeSec);
    if (is1D) {
      return (keyframeScalarOrComponent(track, keyIdx, 0) -
              keyframeScalarOrComponent(track, keyIdx - 1, 0)) / static_cast<float>(dt);
    }
    return segmentDistance(track, keyIdx - 1) / static_cast<float>(dt);
  };
  auto linearSpeedToNext = [&]() noexcept -> float {
    if (keyIdx + 1 >= n) return 0.0f;
    const double dt = std::max(1e-5, track.keyframes[static_cast<size_t>(keyIdx + 1)].timeSec - kf.timeSec);
    if (is1D) {
      return (keyframeScalarOrComponent(track, keyIdx + 1, 0) -
              keyframeScalarOrComponent(track, keyIdx, 0)) / static_cast<float>(dt);
    }
    return segmentDistance(track, keyIdx) / static_cast<float>(dt);
  };

  kf.easing = preset;
  switch (preset) {
    case KeyframeEasing::Linear:
      kf.hasTangents = false;
      kf.tangentMode = KeyframeTangentMode::Continuous;
      break;
    case KeyframeEasing::Hold:
      kf.hasTangents = false;
      kf.tangentMode = KeyframeTangentMode::Broken;
      break;
    case KeyframeEasing::EaseInOut:
      kf.hasTangents = true;
      kf.tangentMode = KeyframeTangentMode::Continuous;
      kf.inInfluence = 1.0f / 3.0f;
      kf.inSpeed = 0.0f;
      kf.outInfluence = 1.0f / 3.0f;
      kf.outSpeed = 0.0f;
      kf.cp1x = 0.42f; kf.cp1y = 0.0f; kf.cp2x = 0.58f; kf.cp2y = 1.0f;
      break;
    case KeyframeEasing::EaseIn:
      if (!kf.hasTangents) {
        kf.outInfluence = 1.0f / 3.0f;
        kf.outSpeed = linearSpeedToNext();
      }
      kf.hasTangents = true;
      kf.tangentMode = KeyframeTangentMode::Broken;
      kf.inInfluence = 1.0f / 3.0f;
      kf.inSpeed = 0.0f;
      kf.cp1x = 0.42f; kf.cp1y = 0.0f; kf.cp2x = 1.0f; kf.cp2y = 1.0f;
      break;
    case KeyframeEasing::EaseOut:
      if (!kf.hasTangents) {
        kf.inInfluence = 1.0f / 3.0f;
        kf.inSpeed = linearSpeedToPrev();
      }
      kf.hasTangents = true;
      kf.tangentMode = KeyframeTangentMode::Broken;
      kf.outInfluence = 1.0f / 3.0f;
      kf.outSpeed = 0.0f;
      kf.cp1x = 0.0f; kf.cp1y = 0.0f; kf.cp2x = 0.58f; kf.cp2y = 1.0f;
      break;
    case KeyframeEasing::CubicBezier:
    default:
      if (!kf.hasTangents) {
        kf.inInfluence = 1.0f / 3.0f;
        kf.outInfluence = 1.0f / 3.0f;
        const float sAvg = 0.5f * (linearSpeedToPrev() + linearSpeedToNext());
        kf.inSpeed = sAvg;
        kf.outSpeed = sAvg;
      }
      kf.hasTangents = true;
      if (kf.tangentMode == KeyframeTangentMode::Auto) {
        kf.tangentMode = KeyframeTangentMode::Continuous;
      }
      break;
  }
}

KeyframeValueType inferKeyframeValueType(
    const PropertyBag& bag, std::string_view propPath) noexcept {
  const size_t dot = propPath.find('.');
  if (dot != std::string_view::npos) {
    const std::string_view prefix = propPath.substr(0, dot);
    const std::string_view suffix = propPath.substr(dot + 1);
    if (const auto* parent = findEntryCI(bag, prefix)) {
      if (const auto* child = findChildCI(*parent, suffix)) {
        return inferTypeFromEntry(*child);
      }
      if (eqCI(suffix, "x") || eqCI(suffix, "y")) {
        const auto pType = inferTypeFromEntry(*parent);
        if (pType == KeyframeValueType::Vec2) {
          return KeyframeValueType::Float;
        }
      }
    }
    return KeyframeValueType::Float;
  }

  if (const auto* entry = findEntryCI(bag, propPath)) {
    return inferTypeFromEntry(*entry);
  }
  return KeyframeValueType::Float;
}

KeyframeValue readPropertyAsKeyframeValue(
    const PropertyBag& bag,
    std::string_view propPath,
    KeyframeValueType* outType) {
  const size_t dot = propPath.find('.');
  if (dot != std::string_view::npos) {
    const std::string_view prefix = propPath.substr(0, dot);
    const std::string_view suffix = propPath.substr(dot + 1);
    if (const auto* parent = findEntryCI(bag, prefix)) {
      if (const auto* child = findChildCI(*parent, suffix)) {
        const auto t = inferTypeFromEntry(*child);
        if (outType) *outType = t;
        return readValueFromEntry(*child, t);
      }
      if (eqCI(suffix, "x") || eqCI(suffix, "y")) {
        const auto v2 = keyframeAsVec2(readValueFromEntry(*parent, KeyframeValueType::Vec2));
        if (outType) *outType = KeyframeValueType::Float;
        return eqCI(suffix, "x") ? v2.x : v2.y;
      }
    }
    if (outType) *outType = KeyframeValueType::Float;
    return 0.0f;
  }

  if (const auto* entry = findEntryCI(bag, propPath)) {
    const auto t = inferTypeFromEntry(*entry);
    if (outType) *outType = t;
    return readValueFromEntry(*entry, t);
  }
  if (outType) *outType = KeyframeValueType::Float;
  return 0.0f;
}

bool applyKeyframeValueToPropertyBag(
    PropertyBag& bag,
    std::string_view propPath,
    const KeyframeValue& val) {
  const size_t dot = propPath.find('.');
  if (dot != std::string_view::npos) {
    const std::string_view prefix = propPath.substr(0, dot);
    const std::string_view suffix = propPath.substr(dot + 1);
    auto* parent = findEntryMutCI(bag, prefix);
    if (!parent) {
      return false;
    }
    if (auto* child = findChildMutCI(*parent, suffix)) {
      writeEntryFromKeyframeValue(*child, val);
      return true;
    }
    if (eqCI(suffix, "x") || eqCI(suffix, "y")) {
      const float f = keyframeAsFloat(val);
      const auto pSpec = parseTypeTag(parent->typeTag);
      if (pSpec.tag == PropertyTypeTag::MVarVec2f) {
        auto v2 = keyframeAsVec2(readValueFromEntry(*parent, KeyframeValueType::Vec2));
        if (eqCI(suffix, "x")) v2.x = f;
        else v2.y = f;
        writeEntryFromKeyframeValue(*parent, v2);
        return true;
      }
      if (const auto* s = std::get_if<std::string>(&parent->value)) {
        if (auto v2 = iota::core::parseF2(*s)) {
          if (eqCI(suffix, "x")) v2->x = f;
          else v2->y = f;
          parent->value = iota::core::formatF2(*v2);
          return true;
        }
      }
      iota::core::Vec2 v2{};
      if (eqCI(suffix, "x")) v2.x = f;
      else v2.y = f;
      parent->value = iota::core::formatF2(v2);
      return true;
    }
    return false;
  }

  auto* entry = findEntryMutCI(bag, propPath);
  if (!entry) {
    return false;
  }
  writeEntryFromKeyframeValue(*entry, val);
  return true;
}

void upsertKeyframe(std::vector<KeyframeTrack>& tracks,
                    int compIdx,
                    int elemIdx,
                    std::string_view propPath,
                    KeyframeValueType valueType,
                    const Keyframe& kf) {
  KeyframeTrack* track = nullptr;
  for (auto& t : tracks) {
    if (t.compositionIndex == compIdx && t.elementIndex == elemIdx && eqCI(t.propertyPath, propPath)) {
      track = &t;
      break;
    }
  }
  if (!track) {
    KeyframeTrack created;
    created.compositionIndex = compIdx;
    created.elementIndex = elemIdx;
    created.propertyPath = std::string(propPath);
    created.valueType = valueType;
    tracks.push_back(std::move(created));
    track = &tracks.back();
  } else {
    track->valueType = valueType;
  }

  bool replaced = false;
  for (auto& existing : track->keyframes) {
    if (std::abs(existing.timeSec - kf.timeSec) < 1e-4) {
      existing = kf;
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    track->keyframes.push_back(kf);
  }
  std::sort(track->keyframes.begin(), track->keyframes.end(),
            [](const Keyframe& a, const Keyframe& b) { return a.timeSec < b.timeSec; });
}

bool removeKeyframeAtTime(std::vector<KeyframeTrack>& tracks,
                          int compIdx,
                          int elemIdx,
                          std::string_view propPath,
                          double timeSec,
                          double toleranceSec) {
  for (auto it = tracks.begin(); it != tracks.end(); ++it) {
    if (it->compositionIndex != compIdx || it->elementIndex != elemIdx || !eqCI(it->propertyPath, propPath)) {
      continue;
    }
    auto& kfs = it->keyframes;
    int bestIdx = -1;
    double bestDist = toleranceSec;
    for (int i = 0; i < static_cast<int>(kfs.size()); ++i) {
      const double d = std::abs(kfs[static_cast<size_t>(i)].timeSec - timeSec);
      if (d <= bestDist) {
        bestDist = d;
        bestIdx = i;
      }
    }
    if (bestIdx < 0) return false;
    kfs.erase(kfs.begin() + bestIdx);
    if (kfs.empty()) {
      tracks.erase(it);
    }
    return true;
  }
  return false;
}

const KeyframeTrack* findKeyframeTrack(
    const std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath) noexcept {
  for (const auto& t : tracks) {
    if (t.compositionIndex == compIdx && t.elementIndex == elemIdx && eqCI(t.propertyPath, propPath)) {
      return &t;
    }
  }
  return nullptr;
}

KeyframeTrack* findKeyframeTrackMut(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath) noexcept {
  for (auto& t : tracks) {
    if (t.compositionIndex == compIdx && t.elementIndex == elemIdx && eqCI(t.propertyPath, propPath)) {
      return &t;
    }
  }
  return nullptr;
}

double keyframeTimeToleranceForFps(double fps) noexcept {
  return std::min(0.008, 0.4 / std::max(1.0, fps));
}

int findKeyframeIndexAtTime(
    const KeyframeTrack& track,
    double timeSec,
    double toleranceSec) noexcept {
  int bestIdx = -1;
  double bestDist = std::max(0.0, toleranceSec);
  for (int i = 0; i < static_cast<int>(track.keyframes.size()); ++i) {
    const double d = std::abs(track.keyframes[static_cast<size_t>(i)].timeSec - timeSec);
    if (d <= bestDist) {
      bestDist = d;
      bestIdx = i;
    }
  }
  return bestIdx;
}

bool upsertKeyframePreservingEasing(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath,
    KeyframeValueType valueType,
    double timeSec,
    const KeyframeValue& value,
    double toleranceSec) {
  const double clampedTime = std::max(0.0, timeSec);
  KeyframeTrack* track = findKeyframeTrackMut(tracks, compIdx, elemIdx, propPath);
  if (!track) {
    KeyframeTrack created;
    created.compositionIndex = compIdx;
    created.elementIndex = elemIdx;
    created.propertyPath = std::string(propPath);
    created.valueType = valueType;
    Keyframe kf;
    kf.timeSec = clampedTime;
    kf.value = value;
    kf.easing = KeyframeEasing::Linear;
    created.keyframes.push_back(std::move(kf));
    tracks.push_back(std::move(created));
    return true;
  }

  track->valueType = valueType;
  const int existingIdx = findKeyframeIndexAtTime(*track, clampedTime, toleranceSec);
  if (existingIdx >= 0) {
    auto& existing = track->keyframes[static_cast<size_t>(existingIdx)];
    existing.value = value;
    return true;
  }

  Keyframe kf;
  kf.timeSec = clampedTime;
  kf.value = value;
  kf.easing = KeyframeEasing::Linear;
  track->keyframes.push_back(std::move(kf));
  std::sort(track->keyframes.begin(), track->keyframes.end(),
            [](const Keyframe& a, const Keyframe& b) { return a.timeSec < b.timeSec; });
  return true;
}

bool removeKeyframeTrack(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath) {
  const size_t before = tracks.size();
  tracks.erase(
      std::remove_if(tracks.begin(), tracks.end(),
                     [&](const KeyframeTrack& t) {
                       return t.compositionIndex == compIdx && t.elementIndex == elemIdx &&
                              eqCI(t.propertyPath, propPath);
                     }),
      tracks.end());
  return tracks.size() != before;
}

bool shiftLayerKeyframes(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    double deltaSec) {
  if (std::abs(deltaSec) <= 1e-9) return false;
  bool moved = false;
  for (auto& tr : tracks) {
    if (tr.compositionIndex != compIdx || tr.elementIndex != elemIdx) continue;
    if (tr.keyframes.empty()) continue;
    for (auto& kf : tr.keyframes) {
      const double nextTime = std::max(0.0, kf.timeSec + deltaSec);
      if (std::abs(nextTime - kf.timeSec) > 1e-9) {
        kf.timeSec = nextTime;
        moved = true;
      }
    }
    std::sort(tr.keyframes.begin(), tr.keyframes.end(),
              [](const Keyframe& a, const Keyframe& b) { return a.timeSec < b.timeSec; });
  }
  return moved;
}

bool reverseKeyframesInPlace(
    KeyframeTrack& track,
    const std::vector<int>& keyIndices) {
  const int nTotal = static_cast<int>(track.keyframes.size());
  std::vector<int> idx;
  idx.reserve(keyIndices.size());
  for (int i : keyIndices) {
    if (i >= 0 && i < nTotal) {
      idx.push_back(i);
    }
  }
  std::sort(idx.begin(), idx.end());
  idx.erase(std::unique(idx.begin(), idx.end()), idx.end());
  const int m = static_cast<int>(idx.size());
  if (m < 2) {
    return false;
  }

  std::vector<KeyframeValue> origValues;
  origValues.reserve(static_cast<size_t>(m));
  for (int k = 0; k < m; ++k) {
    origValues.push_back(track.keyframes[static_cast<size_t>(idx[static_cast<size_t>(k)])].value);
  }

  struct SegmentEase {
    KeyframeEasing easing = KeyframeEasing::Linear;
    float cp1x = 0.25f;
    float cp1y = 0.1f;
    float cp2x = 0.25f;
    float cp2y = 1.0f;
  };
  std::vector<SegmentEase> origSegs;
  origSegs.reserve(static_cast<size_t>(m - 1));
  for (int k = 0; k < m - 1; ++k) {
    const auto& src = track.keyframes[static_cast<size_t>(idx[static_cast<size_t>(k)])];
    SegmentEase se;
    se.easing = src.easing;
    se.cp1x = src.cp1x;
    se.cp1y = src.cp1y;
    se.cp2x = src.cp2x;
    se.cp2y = src.cp2y;
    origSegs.push_back(se);
  }

  struct KeyTanCopy {
    bool hasTangents = false;
    KeyframeTangentMode tangentMode = KeyframeTangentMode::Continuous;
    float inInfluence = 0.333333f;
    float inSpeed = 0.0f;
    float outInfluence = 0.333333f;
    float outSpeed = 0.0f;
  };
  std::vector<KeyTanCopy> origTans;
  origTans.reserve(static_cast<size_t>(m));
  for (int k = 0; k < m; ++k) {
    const auto& src = track.keyframes[static_cast<size_t>(idx[static_cast<size_t>(k)])];
    origTans.push_back({src.hasTangents, src.tangentMode, src.inInfluence, src.inSpeed, src.outInfluence, src.outSpeed});
  }

  const bool isSigned1D =
      (track.valueType == KeyframeValueType::Float || track.valueType == KeyframeValueType::Int);

  for (int k = 0; k < m; ++k) {
    auto& dst = track.keyframes[static_cast<size_t>(idx[static_cast<size_t>(k)])];
    dst.value = origValues[static_cast<size_t>(m - 1 - k)];
    const auto& srcT = origTans[static_cast<size_t>(m - 1 - k)];
    dst.hasTangents = srcT.hasTangents;
    dst.tangentMode = srcT.tangentMode;
    dst.inInfluence = srcT.outInfluence;
    dst.outInfluence = srcT.inInfluence;
    dst.inSpeed = isSigned1D ? -srcT.outSpeed : srcT.outSpeed;
    dst.outSpeed = isSigned1D ? -srcT.inSpeed : srcT.inSpeed;
  }

  for (int k = 0; k < m - 1; ++k) {
    const auto& srcEase = origSegs[static_cast<size_t>(m - 2 - k)];
    auto& dst = track.keyframes[static_cast<size_t>(idx[static_cast<size_t>(k)])];
    switch (srcEase.easing) {
      case KeyframeEasing::EaseIn:
        dst.easing = KeyframeEasing::EaseOut;
        dst.cp1x = 0.0f;
        dst.cp1y = 0.0f;
        dst.cp2x = 0.58f;
        dst.cp2y = 1.0f;
        break;
      case KeyframeEasing::EaseOut:
        dst.easing = KeyframeEasing::EaseIn;
        dst.cp1x = 0.42f;
        dst.cp1y = 0.0f;
        dst.cp2x = 1.0f;
        dst.cp2y = 1.0f;
        break;
      case KeyframeEasing::CubicBezier:
        dst.easing = KeyframeEasing::CubicBezier;
        dst.cp1x = std::clamp(1.0f - srcEase.cp2x, 0.0f, 1.0f);
        dst.cp1y = 1.0f - srcEase.cp2y;
        dst.cp2x = std::clamp(1.0f - srcEase.cp1x, 0.0f, 1.0f);
        dst.cp2y = 1.0f - srcEase.cp1y;
        break;
      case KeyframeEasing::Hold:
      case KeyframeEasing::EaseInOut:
      case KeyframeEasing::Linear:
      default:
        dst.easing = srcEase.easing;
        dst.cp1x = srcEase.cp1x;
        dst.cp1y = srcEase.cp1y;
        dst.cp2x = srcEase.cp2x;
        dst.cp2y = srcEase.cp2y;
        break;
    }
  }
  return true;
}

bool separateVec2TrackDimensions(
    std::vector<KeyframeTrack>& tracks,
    const PropertyBag& bag,
    int compIdx,
    int elemIdx,
    std::string_view propPath) {
  const auto* combined = findKeyframeTrack(tracks, compIdx, elemIdx, propPath);
  if (!combined || combined->keyframes.empty()) {
    return false;
  }

  const auto fallbackV2 = keyframeAsVec2(readPropertyAsKeyframeValue(bag, propPath));
  (void)fallbackV2;

  KeyframeTrack trackX;
  trackX.compositionIndex = compIdx;
  trackX.elementIndex = elemIdx;
  trackX.propertyPath = std::string(propPath) + ".x";
  trackX.valueType = KeyframeValueType::Float;

  KeyframeTrack trackY;
  trackY.compositionIndex = compIdx;
  trackY.elementIndex = elemIdx;
  trackY.propertyPath = std::string(propPath) + ".y";
  trackY.valueType = KeyframeValueType::Float;

  for (const auto& kf : combined->keyframes) {
    const auto v2 = keyframeAsVec2(kf.value);
    Keyframe kx = kf;
    kx.value = v2.x;
    kx.inSpeed = 0.0f;
    kx.outSpeed = 0.0f;
    trackX.keyframes.push_back(std::move(kx));

    Keyframe ky = kf;
    ky.value = v2.y;
    ky.inSpeed = 0.0f;
    ky.outSpeed = 0.0f;
    trackY.keyframes.push_back(std::move(ky));
  }

  removeKeyframeTrack(tracks, compIdx, elemIdx, trackX.propertyPath);
  removeKeyframeTrack(tracks, compIdx, elemIdx, trackY.propertyPath);
  removeKeyframeTrack(tracks, compIdx, elemIdx, propPath);
  tracks.push_back(std::move(trackX));
  tracks.push_back(std::move(trackY));
  return true;
}

bool combineVec2TrackDimensions(
    std::vector<KeyframeTrack>& tracks,
    const PropertyBag& bag,
    int compIdx,
    int elemIdx,
    std::string_view propPath) {
  const std::string pathX = std::string(propPath) + ".x";
  const std::string pathY = std::string(propPath) + ".y";
  const auto* trX = findKeyframeTrack(tracks, compIdx, elemIdx, pathX);
  const auto* trY = findKeyframeTrack(tracks, compIdx, elemIdx, pathY);
  if ((!trX || trX->keyframes.empty()) && (!trY || trY->keyframes.empty())) {
    return false;
  }

  std::vector<double> times;
  if (trX) {
    for (const auto& kf : trX->keyframes) times.push_back(kf.timeSec);
  }
  if (trY) {
    for (const auto& kf : trY->keyframes) times.push_back(kf.timeSec);
  }
  std::sort(times.begin(), times.end());
  std::vector<double> uniqueTimes;
  for (double t : times) {
    if (uniqueTimes.empty() || std::abs(t - uniqueTimes.back()) > 1e-4) {
      uniqueTimes.push_back(t);
    }
  }

  const auto staticV2 = keyframeAsVec2(readPropertyAsKeyframeValue(bag, propPath));

  KeyframeTrack combined;
  combined.compositionIndex = compIdx;
  combined.elementIndex = elemIdx;
  combined.propertyPath = std::string(propPath);
  combined.valueType = KeyframeValueType::Vec2;

  for (double t : uniqueTimes) {
    const float vx = (trX && !trX->keyframes.empty())
                         ? keyframeAsFloat(evaluateKeyframeTrack(*trX, t), staticV2.x)
                         : staticV2.x;
    const float vy = (trY && !trY->keyframes.empty())
                         ? keyframeAsFloat(evaluateKeyframeTrack(*trY, t), staticV2.y)
                         : staticV2.y;

    Keyframe kf;
    kf.timeSec = t;
    kf.value = iota::core::Vec2{vx, vy};

    int matchX = trX ? findKeyframeIndexAtTime(*trX, t, 1e-4) : -1;
    int matchY = trY ? findKeyframeIndexAtTime(*trY, t, 1e-4) : -1;
    const Keyframe* srcEase = nullptr;
    if (matchX >= 0) {
      srcEase = &trX->keyframes[static_cast<size_t>(matchX)];
    } else if (matchY >= 0) {
      srcEase = &trY->keyframes[static_cast<size_t>(matchY)];
    }
    if (srcEase) {
      kf.easing = srcEase->easing;
      kf.cp1x = srcEase->cp1x;
      kf.cp1y = srcEase->cp1y;
      kf.cp2x = srcEase->cp2x;
      kf.cp2y = srcEase->cp2y;
      kf.hasTangents = srcEase->hasTangents;
      kf.tangentMode = srcEase->tangentMode;
      kf.inInfluence = srcEase->inInfluence;
      kf.outInfluence = srcEase->outInfluence;
      kf.inSpeed = 0.0f;
      kf.outSpeed = 0.0f;
    }
    combined.keyframes.push_back(std::move(kf));
  }

  removeKeyframeTrack(tracks, compIdx, elemIdx, pathX);
  removeKeyframeTrack(tracks, compIdx, elemIdx, pathY);
  removeKeyframeTrack(tracks, compIdx, elemIdx, propPath);
  tracks.push_back(std::move(combined));
  return true;
}

std::optional<double> findPrevKeyframeTime(
    const std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath,
    double currentTimeSec,
    double eps) noexcept {
  std::optional<double> best;
  const double limit = currentTimeSec - eps;
  for (const auto& tr : tracks) {
    if (tr.compositionIndex != compIdx) continue;
    if (elemIdx != -2 && tr.elementIndex != elemIdx) continue;
    if (!propPath.empty() && !eqCI(tr.propertyPath, propPath)) continue;
    for (const auto& kf : tr.keyframes) {
      if (kf.timeSec < limit) {
        if (!best.has_value() || kf.timeSec > *best) {
          best = kf.timeSec;
        }
      }
    }
  }
  return best;
}

std::optional<double> findNextKeyframeTime(
    const std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath,
    double currentTimeSec,
    double eps) noexcept {
  std::optional<double> best;
  const double limit = currentTimeSec + eps;
  for (const auto& tr : tracks) {
    if (tr.compositionIndex != compIdx) continue;
    if (elemIdx != -2 && tr.elementIndex != elemIdx) continue;
    if (!propPath.empty() && !eqCI(tr.propertyPath, propPath)) continue;
    for (const auto& kf : tr.keyframes) {
      if (kf.timeSec > limit) {
        if (!best.has_value() || kf.timeSec < *best) {
          best = kf.timeSec;
        }
      }
    }
  }
  return best;
}

}  // namespace iota::model
