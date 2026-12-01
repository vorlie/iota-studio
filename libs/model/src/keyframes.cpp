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

float evalCubicBezierEasing(
    float t, float cp1x, float cp1y, float cp2x, float cp2y) noexcept {
  const float tc = std::clamp(t, 0.0f, 1.0f);
  if (tc <= 0.0f) return 0.0f;
  if (tc >= 1.0f) return 1.0f;

  const float x1 = std::clamp(cp1x, 0.0f, 1.0f);
  const float x2 = std::clamp(cp2x, 0.0f, 1.0f);

  auto evalCoord = [](float u, float p1, float p2) noexcept -> float {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u;
  };
  auto evalDeriv = [](float u, float p1, float p2) noexcept -> float {
    const float inv = 1.0f - u;
    return 3.0f * inv * inv * p1 + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
  };

  float lo = 0.0f;
  float hi = 1.0f;
  float u = tc;
  for (int iter = 0; iter < 8; ++iter) {
    const float x = evalCoord(u, x1, x2);
    const float err = x - tc;
    if (std::abs(err) < 1e-5f) {
      return evalCoord(u, cp1y, cp2y);
    }
    if (err < 0.0f) {
      lo = std::max(lo, u);
    } else {
      hi = std::min(hi, u);
    }
    const float dx = evalDeriv(u, x1, x2);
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
    const float x = evalCoord(u, x1, x2);
    if (std::abs(x - tc) < 1e-5f) break;
    if (x < tc) lo = u;
    else hi = u;
    u = 0.5f * (lo + hi);
  }
  return evalCoord(u, cp1y, cp2y);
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

  const auto& k0 = *(it - 1);
  const auto& k1 = *it;
  const double dt = k1.timeSec - k0.timeSec;
  if (dt <= 1e-9 || k0.easing == KeyframeEasing::Hold) {
    return k0.value;
  }

  const float rawT = static_cast<float>((timeSec - k0.timeSec) / dt);
  const float e = evalEasingFactor(rawT, k0.easing, k0.cp1x, k0.cp1y, k0.cp2x, k0.cp2y);

  switch (track.valueType) {
    case KeyframeValueType::Bool:
    case KeyframeValueType::String:
      return k0.value;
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

}  // namespace iota::model
