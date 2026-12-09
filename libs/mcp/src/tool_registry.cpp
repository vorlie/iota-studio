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

#include "tool_registry.hpp"

#include "iota/audio/audio_decoder.hpp"
#include "iota/core/types.hpp"
#include "iota/core/utf8_path.hpp"
#include "iota/engine/shader_params.hpp"
#include "iota/export/video_exporter.hpp"
#include "iota/mcp/png_encode.hpp"
#include "iota/mcp/working_copy.hpp"
#include "iota/model/hierarchy_ops.hpp"
#include "iota/model/keyframes.hpp"
#include "iota/model/measured_var.hpp"
#include "iota/model/property_docs.hpp"
#include "iota/preset_io/project_manager.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace iota::mcp::detail {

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

nlohmann::json makeToolOk(const nlohmann::json& payload) {
  return {
      {"content",
       nlohmann::json::array({
           {{"type", "text"},
            {"text", payload.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)}},
       })},
      {"isError", false},
  };
}

nlohmann::json makeToolErr(const std::string& msg) {
  return {
      {"content", nlohmann::json::array({{{"type", "text"}, {"text", msg}}})},
      {"isError", true},
  };
}

std::string formatArgbHex(iota::core::ColorRgba c) {
  char buf[16]{};
  std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", c.a, c.r, c.g, c.b);
  return buf;
}

bool parseHexColorString(std::string_view text, iota::core::ColorRgba& out) noexcept {
  if (text.empty()) return false;
  if (text.front() == '#') text.remove_prefix(1);
  else if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text.remove_prefix(2);
  if (text.size() != 6 && text.size() != 8) return false;

  uint32_t val = 0;
  for (char ch : text) {
    const unsigned char uc = static_cast<unsigned char>(ch);
    uint32_t nibble = 0;
    if (uc >= '0' && uc <= '9') nibble = static_cast<uint32_t>(uc - '0');
    else if (uc >= 'a' && uc <= 'f') nibble = static_cast<uint32_t>(10 + (uc - 'a'));
    else if (uc >= 'A' && uc <= 'F') nibble = static_cast<uint32_t>(10 + (uc - 'A'));
    else return false;
    val = (val << 4) | nibble;
  }
  if (text.size() == 6) {
    out.r = static_cast<uint8_t>((val >> 16) & 0xFFu);
    out.g = static_cast<uint8_t>((val >> 8) & 0xFFu);
    out.b = static_cast<uint8_t>(val & 0xFFu);
    out.a = 255;
  } else {
    out.a = static_cast<uint8_t>((val >> 24) & 0xFFu);
    out.r = static_cast<uint8_t>((val >> 16) & 0xFFu);
    out.g = static_cast<uint8_t>((val >> 8) & 0xFFu);
    out.b = static_cast<uint8_t>(val & 0xFFu);
  }
  return true;
}

bool parseColorRgbaJson(const nlohmann::json& v, iota::core::ColorRgba& out) noexcept {
  if (v.is_number_integer()) {
    out = iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(v.get<int64_t>()));
    return true;
  }
  if (v.is_string()) {
    return parseHexColorString(v.get<std::string>(), out);
  }
  auto clampByte = [](double d) {
    return static_cast<uint8_t>(std::clamp(std::llround(d), 0LL, 255LL));
  };
  if (v.is_array() && (v.size() == 3 || v.size() == 4)) {
    for (const auto& item : v) {
      if (!item.is_number()) return false;
    }
    out.r = clampByte(v[0].get<double>());
    out.g = clampByte(v[1].get<double>());
    out.b = clampByte(v[2].get<double>());
    out.a = (v.size() == 4) ? clampByte(v[3].get<double>()) : 255;
    return true;
  }
  if (v.is_object() && v.contains("r") && v.contains("g") && v.contains("b")) {
    out.r = v["r"].is_number() ? clampByte(v["r"].get<double>()) : 255;
    out.g = v["g"].is_number() ? clampByte(v["g"].get<double>()) : 255;
    out.b = v["b"].is_number() ? clampByte(v["b"].get<double>()) : 255;
    out.a = (v.contains("a") && v["a"].is_number()) ? clampByte(v["a"].get<double>()) : 255;
    return true;
  }
  return false;
}

bool parseColorHslaJson(const nlohmann::json& v, iota::core::ColorHslaNorm& out) noexcept {
  if (v.is_string()) {
    const std::string s = v.get<std::string>();
    if (auto parsed = iota::core::parseHsla4f(s)) {
      out = *parsed;
      return true;
    }
    iota::core::ColorRgba rgba;
    if (parseHexColorString(s, rgba)) {
      out = iota::core::ColorHslaNorm::fromRgba(rgba);
      return true;
    }
    return false;
  }
  if (v.is_array() && (v.size() == 3 || v.size() == 4)) {
    for (const auto& item : v) {
      if (!item.is_number()) return false;
    }
    out.h = std::clamp(static_cast<float>(v[0].get<double>()), 0.0f, 1.0f);
    out.s = std::clamp(static_cast<float>(v[1].get<double>()), 0.0f, 1.0f);
    out.l = std::clamp(static_cast<float>(v[2].get<double>()), 0.0f, 1.0f);
    out.a = (v.size() == 4) ? std::clamp(static_cast<float>(v[3].get<double>()), 0.0f, 1.0f) : 1.0f;
    return true;
  }
  if (v.is_object() && v.contains("h") && v.contains("s") && v.contains("l")) {
    out.h = std::clamp(static_cast<float>(v.value("h", 0.0)), 0.0f, 1.0f);
    out.s = std::clamp(static_cast<float>(v.value("s", 0.0)), 0.0f, 1.0f);
    out.l = std::clamp(static_cast<float>(v.value("l", 1.0)), 0.0f, 1.0f);
    out.a = std::clamp(static_cast<float>(v.value("a", 1.0)), 0.0f, 1.0f);
    return true;
  }
  return false;
}

bool parseVec2Json(const nlohmann::json& v, iota::core::Vec2& out) noexcept {
  if (v.is_string()) {
    if (auto p = iota::core::parseF2(v.get<std::string>())) {
      out = *p;
      return true;
    }
    return false;
  }
  if (v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number()) {
    out = {static_cast<float>(v[0].get<double>()), static_cast<float>(v[1].get<double>())};
    return true;
  }
  if (v.is_object() && v.contains("x") && v.contains("y") && v["x"].is_number() && v["y"].is_number()) {
    out = {static_cast<float>(v["x"].get<double>()), static_cast<float>(v["y"].get<double>())};
    return true;
  }
  return false;
}

bool parseMVarJson(const nlohmann::json& v, std::string& outFormatted, std::string& outErr) {
  if (v.is_string()) {
    const std::string s = v.get<std::string>();
    const auto parsed = iota::model::parseMVarString(s);
    outFormatted = iota::model::formatMVarString(parsed);
    return true;
  }
  auto parseSlot = [](const nlohmann::json& obj, iota::model::MeasuredVar& slot) -> bool {
    if (!obj.is_object()) return false;
    std::string mode;
    if (obj.contains("measureWhat") && obj["measureWhat"].is_string()) {
      mode = obj["measureWhat"].get<std::string>();
    } else if (obj.contains("mode") && obj["mode"].is_string()) {
      mode = obj["mode"].get<std::string>();
    } else {
      return false;
    }
    slot.measureWhat = mode;
    slot.a = static_cast<float>(obj.value("a", 0.5));
    slot.b = static_cast<float>(obj.value("b", obj.value("y", 0.5)));
    return true;
  };

  iota::model::MVariableFloat mv;
  if (v.is_object()) {
    if (v.contains("slots") && v["slots"].is_array()) {
      for (const auto& s : v["slots"]) {
        iota::model::MeasuredVar slot;
        if (!parseSlot(s, slot)) {
          outErr = "Invalid MVar slot object in 'slots' array.";
          return false;
        }
        mv.slots.push_back(std::move(slot));
      }
    } else {
      iota::model::MeasuredVar slot;
      if (!parseSlot(v, slot)) {
        outErr = "MVar object requires 'mode' (or 'measureWhat') string field.";
        return false;
      }
      mv.slots.push_back(std::move(slot));
    }
  } else if (v.is_array()) {
    for (const auto& s : v) {
      iota::model::MeasuredVar slot;
      if (!parseSlot(s, slot)) {
        outErr = "Each item in MVar array must be {mode, a, b}.";
        return false;
      }
      mv.slots.push_back(std::move(slot));
    }
  } else {
    outErr = "MVar value must be a string, {mode,a,b} object, or array of slot objects.";
    return false;
  }

  outFormatted = iota::model::formatMVarString(mv);
  return true;
}

std::optional<iota::model::ElementType> resolveElementTypeCI(std::string_view name) noexcept {
  for (auto t : iota::model::addableElementTypes()) {
    if (eqCI(iota::model::elementTypeToString(t), name)) {
      return t;
    }
  }
  const auto direct = iota::model::elementTypeFromString(name);
  if (direct != iota::model::ElementType::Unknown &&
      direct != iota::model::ElementType::Root &&
      direct != iota::model::ElementType::Composition) {
    return direct;
  }
  return std::nullopt;
}

std::optional<iota::model::ElementType> resolveElementOrCompTypeCI(std::string_view name) noexcept {
  if (eqCI(name, "Composition")) {
    return iota::model::ElementType::Composition;
  }
  return resolveElementTypeCI(name);
}

iota::model::Composition* getCompositionOrErr(iota::model::Project& proj,
                                              int compIdx,
                                              std::string& outErr) {
  if (compIdx < 0 || compIdx >= static_cast<int>(proj.compositions.size())) {
    outErr = "composition_index " + std::to_string(compIdx) + " out of bounds (count=" +
             std::to_string(proj.compositions.size()) + ").";
    return nullptr;
  }
  return &proj.compositions[static_cast<size_t>(compIdx)];
}

iota::model::Element* getElementOrErr(iota::model::Project& proj,
                                      int compIdx,
                                      int elemIdx,
                                      std::string& outErr) {
  auto* comp = getCompositionOrErr(proj, compIdx, outErr);
  if (!comp) return nullptr;
  if (elemIdx < 0 || elemIdx >= static_cast<int>(comp->elements.size())) {
    outErr = "element_index " + std::to_string(elemIdx) + " out of bounds in composition " +
             std::to_string(compIdx) + " (count=" + std::to_string(comp->elements.size()) + ").";
    return nullptr;
  }
  return &comp->elements[static_cast<size_t>(elemIdx)];
}

nlohmann::json serializePropertyValue(const iota::model::PropertyEntry& entry,
                                      const iota::model::ParsedTypeSpec& spec) {
  using iota::model::PropertyTypeTag;

  if (std::holds_alternative<bool>(entry.value)) {
    return std::get<bool>(entry.value);
  }
  if (std::holds_alternative<int64_t>(entry.value)) {
    const int64_t iv = std::get<int64_t>(entry.value);
    if (spec.tag == PropertyTypeTag::Bool || spec.tag == PropertyTypeTag::ProBool) {
      return (iv != 0);
    }
    return iv;
  }
  if (std::holds_alternative<double>(entry.value)) {
    return std::get<double>(entry.value);
  }
  if (std::holds_alternative<std::string>(entry.value)) {
    return std::get<std::string>(entry.value);
  }
  return nullptr;
}

nlohmann::json serializePropertyEntryJson(iota::model::ElementType ownerType,
                                          const std::string& key,
                                          const iota::model::PropertyEntry& entry,
                                          bool includeDocs,
                                          bool includeHidden) {
  const auto spec = iota::model::parseTypeTag(entry.typeTag);
  if (spec.tag == iota::model::PropertyTypeTag::HiddenInt && !includeHidden) {
    return nullptr;
  }

  nlohmann::json obj = {
      {"key", key},
      {"display_name", iota::model::formatPropertyDisplayName(ownerType, key)},
      {"group_tag", entry.groupTag},
      {"group", iota::model::formatGroupDisplayName(entry.groupTag.empty() ? "misc" : entry.groupTag)},
      {"type_tag", entry.typeTag},
      {"value", serializePropertyValue(entry, spec)},
  };

  if (spec.hasBounds) {
    obj["range"] = {spec.minVal, spec.maxVal};
  }
  if (!spec.choices.empty()) {
    obj["choices"] = spec.choices;
  }

  if (spec.tag == iota::model::PropertyTypeTag::ColorRgb ||
      spec.tag == iota::model::PropertyTypeTag::ColorRgba ||
      spec.tag == iota::model::PropertyTypeTag::ColorRgbHl) {
    if (const auto* iv = std::get_if<int64_t>(&entry.value)) {
      obj["hex"] = formatArgbHex(iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(*iv)));
    }
  } else if (spec.tag == iota::model::PropertyTypeTag::Vec2f) {
    if (const auto* s = std::get_if<std::string>(&entry.value)) {
      if (auto v2 = iota::core::parseF2(*s)) {
        obj["vec2"] = {v2->x, v2->y};
      }
    }
  } else if (spec.tag == iota::model::PropertyTypeTag::MVarFloat ||
             spec.tag == iota::model::PropertyTypeTag::MVarVec2f) {
    if (const auto* s = std::get_if<std::string>(&entry.value)) {
      const auto mv = iota::model::parseMVarString(*s);
      nlohmann::json slots = nlohmann::json::array();
      for (const auto& sl : mv.slots) {
        slots.push_back({{"mode", sl.measureWhat}, {"a", sl.a}, {"b", sl.b}});
      }
      obj["mvar_slots"] = std::move(slots);
    }
  }

  if (includeDocs) {
    if (const auto* doc = iota::model::findPropertyDoc(ownerType, key)) {
      obj["summary"] = doc->summary;
      if (!doc->usage.empty()) obj["usage"] = doc->usage;
      if (!doc->unit.empty()) obj["unit"] = doc->unit;
    }
  }

  if (!entry.children.empty()) {
    nlohmann::json kids = nlohmann::json::array();
    for (const auto& ch : entry.children) {
      nlohmann::json kj = serializePropertyEntryJson(ownerType, ch.key, ch.entry, includeDocs, includeHidden);
      if (!kj.is_null()) {
        kids.push_back(std::move(kj));
      }
    }
    obj["children"] = std::move(kids);
  }
  return obj;
}

bool parseValidEasingJson(const std::string& name, iota::model::KeyframeEasing& out) noexcept {
  if (eqCI(name, "linear")) { out = iota::model::KeyframeEasing::Linear; return true; }
  if (eqCI(name, "hold") || eqCI(name, "step")) { out = iota::model::KeyframeEasing::Hold; return true; }
  if (eqCI(name, "easeIn") || eqCI(name, "ease_in")) { out = iota::model::KeyframeEasing::EaseIn; return true; }
  if (eqCI(name, "easeOut") || eqCI(name, "ease_out")) { out = iota::model::KeyframeEasing::EaseOut; return true; }
  if (eqCI(name, "easeInOut") || eqCI(name, "ease_in_out")) { out = iota::model::KeyframeEasing::EaseInOut; return true; }
  if (eqCI(name, "bezier") || eqCI(name, "cubicBezier") || eqCI(name, "cubic_bezier")) {
    out = iota::model::KeyframeEasing::CubicBezier;
    return true;
  }
  return false;
}

bool parseKeyframeValueJson(const nlohmann::json& jv,
                            iota::model::KeyframeValueType valType,
                            iota::model::KeyframeValue& out,
                            std::string& outErr) {
  using iota::model::KeyframeValueType;
  switch (valType) {
    case KeyframeValueType::Float: {
      if (!jv.is_number() || !std::isfinite(jv.get<double>())) {
        outErr = "Float keyframe expects a finite number.";
        return false;
      }
      out = static_cast<float>(jv.get<double>());
      return true;
    }
    case KeyframeValueType::Int: {
      if (!jv.is_number() || !std::isfinite(jv.get<double>())) {
        outErr = "Int keyframe expects a finite number.";
        return false;
      }
      out = jv.is_number_integer() ? jv.get<int64_t>() : std::llround(jv.get<double>());
      return true;
    }
    case KeyframeValueType::Vec2: {
      iota::core::Vec2 vec;
      if (!parseVec2Json(jv, vec) || !std::isfinite(vec.x) || !std::isfinite(vec.y)) {
        outErr = "Vec2 keyframe expects [x, y], {x, y}, or \"x y\" with finite numbers.";
        return false;
      }
      out = vec;
      return true;
    }
    case KeyframeValueType::ColorRgba: {
      iota::core::ColorRgba col;
      if (!parseColorRgbaJson(jv, col)) {
        outErr = "ColorRgba keyframe expects #RRGGBB, #AARRGGBB, ARGB int, [r,g,b,a], or {r,g,b,a}.";
        return false;
      }
      out = col;
      return true;
    }
    case KeyframeValueType::ColorHsla: {
      iota::core::ColorHslaNorm hsla;
      if (!parseColorHslaJson(jv, hsla)) {
        outErr = "ColorHsla keyframe expects HSLA string, [h,s,l,a], {h,s,l,a}, or #hex color.";
        return false;
      }
      out = hsla;
      return true;
    }
    case KeyframeValueType::Bool: {
      if (jv.is_boolean()) {
        out = jv.get<bool>();
        return true;
      }
      if (jv.is_number_integer()) {
        out = (jv.get<int64_t>() != 0);
        return true;
      }
      outErr = "Bool keyframe expects a boolean or 0/1 integer.";
      return false;
    }
    case KeyframeValueType::String: {
      if (!jv.is_string()) {
        outErr = "String keyframe expects a string value.";
        return false;
      }
      out = jv.get<std::string>();
      return true;
    }
  }
  return false;
}

nlohmann::json serializeKeyframeValueJson(const iota::model::KeyframeValue& val) {
  if (const auto* f = std::get_if<float>(&val)) return *f;
  if (const auto* iv = std::get_if<int64_t>(&val)) return *iv;
  if (const auto* v2 = std::get_if<iota::core::Vec2>(&val)) return nlohmann::json::array({v2->x, v2->y});
  if (const auto* rgba = std::get_if<iota::core::ColorRgba>(&val)) return formatArgbHex(*rgba);
  if (const auto* hsla = std::get_if<iota::core::ColorHslaNorm>(&val)) {
    return nlohmann::json::array({hsla->h, hsla->s, hsla->l, hsla->a});
  }
  if (const auto* b = std::get_if<bool>(&val)) return *b;
  if (const auto* s = std::get_if<std::string>(&val)) return *s;
  return nullptr;
}

nlohmann::json serializeKeyframeTrackJson(const iota::model::KeyframeTrack& tr) {
  nlohmann::json kfs = nlohmann::json::array();
  for (const auto& kf : tr.keyframes) {
    nlohmann::json item = {
        {"time_sec", kf.timeSec},
        {"value", serializeKeyframeValueJson(kf.value)},
        {"easing", std::string(iota::model::keyframeEasingToString(kf.easing))},
    };
    if (kf.easing == iota::model::KeyframeEasing::CubicBezier) {
      item["bezier"] = nlohmann::json::array({kf.cp1x, kf.cp1y, kf.cp2x, kf.cp2y});
    }
    if (kf.hasTangents) {
      item["tangent_mode"] = std::string(iota::model::keyframeTangentModeToString(kf.tangentMode));
      item["in_influence"] = kf.inInfluence;
      item["in_speed"] = kf.inSpeed;
      item["out_influence"] = kf.outInfluence;
      item["out_speed"] = kf.outSpeed;
    }
    kfs.push_back(std::move(item));
  }
  return {
      {"property_path", tr.propertyPath},
      {"value_type", std::string(iota::model::keyframeValueTypeToString(tr.valueType))},
      {"keyframes", std::move(kfs)},
  };
}

bool parseKeyframeEntryJson(const nlohmann::json& obj,
                            iota::model::KeyframeValueType valType,
                            iota::model::Keyframe& out,
                            std::string& outErr) {
  if (!obj.is_object()) {
    outErr = "Keyframe entry must be a JSON object.";
    return false;
  }
  if (!obj.contains("time_sec") || !obj["time_sec"].is_number()) {
    outErr = "Keyframe requires numeric 'time_sec' >= 0.";
    return false;
  }
  const double timeSec = obj["time_sec"].get<double>();
  if (!std::isfinite(timeSec) || timeSec < 0.0) {
    outErr = "Keyframe 'time_sec' must be finite and >= 0.";
    return false;
  }
  if (!obj.contains("value")) {
    outErr = "Keyframe requires 'value'.";
    return false;
  }

  out = iota::model::Keyframe{};
  out.timeSec = timeSec;
  if (!parseKeyframeValueJson(obj["value"], valType, out.value, outErr)) {
    return false;
  }

  bool hasExplicitEasing = false;
  if (obj.contains("easing") && !obj["easing"].is_null()) {
    if (!obj["easing"].is_string() ||
        !parseValidEasingJson(obj["easing"].get<std::string>(), out.easing)) {
      outErr = "Invalid easing (expected linear, hold, easeIn, easeOut, easeInOut, or bezier).";
      return false;
    }
    hasExplicitEasing = true;
  }

  if (obj.contains("bezier") && !obj["bezier"].is_null()) {
    const auto& bz = obj["bezier"];
    if (!bz.is_array() || bz.size() != 4) {
      outErr = "Keyframe 'bezier' must be an array of 4 numbers [cp1x, cp1y, cp2x, cp2y].";
      return false;
    }
    float c[4]{};
    for (size_t i = 0; i < 4; ++i) {
      if (!bz[i].is_number() || !std::isfinite(bz[i].get<double>())) {
        outErr = "Keyframe 'bezier' control points must be finite numbers.";
        return false;
      }
      c[i] = static_cast<float>(bz[i].get<double>());
    }
    if (c[0] < 0.0f || c[0] > 1.0f || c[2] < 0.0f || c[2] > 1.0f) {
      outErr = "Keyframe 'bezier' cp1x and cp2x must be within [0, 1].";
      return false;
    }
    out.cp1x = c[0];
    out.cp1y = c[1];
    out.cp2x = c[2];
    out.cp2y = c[3];
    if (!hasExplicitEasing) {
      out.easing = iota::model::KeyframeEasing::CubicBezier;
    }
  }

  bool hasAnyTangentField = false;
  if (obj.contains("tangent_mode") && !obj["tangent_mode"].is_null()) {
    if (!obj["tangent_mode"].is_string()) {
      outErr = "Keyframe 'tangent_mode' must be 'auto', 'continuous', or 'broken'.";
      return false;
    }
    const std::string tm = obj["tangent_mode"].get<std::string>();
    if (!eqCI(tm, "auto") && !eqCI(tm, "continuous") && !eqCI(tm, "broken") && !eqCI(tm, "free")) {
      outErr = "Invalid 'tangent_mode' (expected auto, continuous, or broken).";
      return false;
    }
    out.tangentMode = iota::model::keyframeTangentModeFromString(tm);
    hasAnyTangentField = true;
  }

  auto parseInfluence = [&](const char* fieldName, float& dstInf) -> bool {
    if (!obj.contains(fieldName) || obj[fieldName].is_null()) return true;
    if (!obj[fieldName].is_number() || !std::isfinite(obj[fieldName].get<double>())) {
      outErr = std::string("Keyframe '") + fieldName + "' must be a finite number in (0, 1].";
      return false;
    }
    const double val = obj[fieldName].get<double>();
    if (val <= 0.0 || val > 1.0) {
      outErr = std::string("Keyframe '") + fieldName + "' must be in (0, 1].";
      return false;
    }
    dstInf = static_cast<float>(val);
    hasAnyTangentField = true;
    return true;
  };
  auto parseSpeed = [&](const char* fieldName, float& dstSpd) -> bool {
    if (!obj.contains(fieldName) || obj[fieldName].is_null()) return true;
    if (!obj[fieldName].is_number() || !std::isfinite(obj[fieldName].get<double>())) {
      outErr = std::string("Keyframe '") + fieldName + "' must be a finite number.";
      return false;
    }
    dstSpd = static_cast<float>(obj[fieldName].get<double>());
    hasAnyTangentField = true;
    return true;
  };

  if (!parseInfluence("in_influence", out.inInfluence) ||
      !parseInfluence("out_influence", out.outInfluence) ||
      !parseSpeed("in_speed", out.inSpeed) ||
      !parseSpeed("out_speed", out.outSpeed)) {
    return false;
  }
  if (hasAnyTangentField) {
    out.hasTangents = true;
    if (!hasExplicitEasing) {
      out.easing = iota::model::KeyframeEasing::CubicBezier;
    }
  }
  return true;
}

std::string resolveShaderSourceText(const iota::model::Project& proj, const std::string& rawSrc) {
  std::string_view sv = rawSrc;
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
  if (sv.rfind("local:", 0) == 0) {
    const auto it = proj.localAssets.find(std::string(sv.substr(6)));
    if (it != proj.localAssets.end()) {
      return std::string(reinterpret_cast<const char*>(it->second.data()), it->second.size());
    }
    return {};
  }
  return std::string(sv);
}

std::vector<iota::engine::ShaderParamSpec> extractCustomShaderParams(
    const iota::model::Project& proj,
    const iota::model::PropertyBag& bag) {
  auto merged = iota::engine::parseShaderParamAnnotations(
      resolveShaderSourceText(proj, bag.getString("shaderFragment")));
  for (auto& vp : iota::engine::parseShaderParamAnnotations(
           resolveShaderSourceText(proj, bag.getString("shaderVertex")))) {
    bool dup = false;
    for (const auto& fp : merged) {
      if (fp.name == vp.name) {
        dup = true;
        break;
      }
    }
    if (!dup) merged.push_back(std::move(vp));
  }
  return merged;
}

nlohmann::json serializeShaderParamSpecJson(const iota::engine::ShaderParamSpec& sp) {
  using iota::engine::ShaderParamType;
  std::string typeName = "float";
  nlohmann::json defJson = sp.defVal[0];
  switch (sp.type) {
    case ShaderParamType::Float:
      typeName = "float";
      defJson = sp.defVal[0];
      break;
    case ShaderParamType::Vec2:
      typeName = "vec2";
      defJson = nlohmann::json::array({sp.defVal[0], sp.defVal[1]});
      break;
    case ShaderParamType::Color:
      typeName = "color";
      defJson = nlohmann::json::array({sp.defVal[0], sp.defVal[1], sp.defVal[2], sp.defVal[3]});
      break;
    case ShaderParamType::Int:
      typeName = "int";
      defJson = static_cast<int>(std::llround(sp.defVal[0]));
      break;
    case ShaderParamType::Bool:
      typeName = "bool";
      defJson = (sp.defVal[0] >= 0.5f);
      break;
  }
  return {
      {"name", sp.name},
      {"label", sp.label},
      {"type", typeName},
      {"default", std::move(defJson)},
      {"has_bounds", sp.hasBounds},
      {"min", sp.minVal},
      {"max", sp.maxVal},
  };
}

void syncCustomShaderBagParams(const iota::model::Project& proj, iota::model::PropertyBag& bag) {
  const auto params = extractCustomShaderParams(proj, bag);
  if (params.empty()) return;
  iota::model::Element tmp;
  tmp.props = std::move(bag);
  iota::engine::syncShaderParamsToElementProps(tmp, params);
  bag = std::move(tmp.props);
}

bool applyPropertyValue(iota::model::ElementType /*ownerType*/,
                        const std::string& leafKey,
                        iota::model::PropertyEntry& entry,
                        const nlohmann::json& val,
                        std::string& outErr) {
  using iota::model::PropertyTypeTag;
  const auto spec = iota::model::parseTypeTag(entry.typeTag);

  switch (spec.tag) {
    case PropertyTypeTag::Bool:
    case PropertyTypeTag::ProBool: {
      bool bVal = false;
      if (val.is_boolean()) {
        bVal = val.get<bool>();
      } else if (val.is_number_integer()) {
        bVal = (val.get<int64_t>() != 0);
      } else {
        outErr = "Property '" + leafKey + "' expects a boolean.";
        return false;
      }
      if (std::holds_alternative<int64_t>(entry.value)) {
        entry.value = static_cast<int64_t>(bVal ? 1 : 0);
      } else {
        entry.value = bVal;
      }
      return true;
    }

    case PropertyTypeTag::Int:
    case PropertyTypeTag::HiddenInt: {
      if (!val.is_number()) {
        outErr = "Property '" + leafKey + "' expects an integer.";
        return false;
      }
      int64_t iv = val.is_number_integer() ? val.get<int64_t>() : std::llround(val.get<double>());
      if (spec.hasBounds) {
        iv = std::clamp<int64_t>(iv, std::llround(spec.minVal), std::llround(spec.maxVal));
      }
      entry.value = iv;
      return true;
    }

    case PropertyTypeTag::Float: {
      if (!val.is_number()) {
        outErr = "Property '" + leafKey + "' expects a number.";
        return false;
      }
      double dv = val.get<double>();
      if (!std::isfinite(dv)) {
        outErr = "Property '" + leafKey + "' must be finite.";
        return false;
      }
      if (spec.hasBounds) {
        dv = std::clamp<double>(dv, spec.minVal, spec.maxVal);
      }
      entry.value = dv;
      return true;
    }

    case PropertyTypeTag::Vec2f: {
      iota::core::Vec2 vec;
      if (!parseVec2Json(val, vec) || !std::isfinite(vec.x) || !std::isfinite(vec.y)) {
        outErr = "Property '" + leafKey + "' expects [x, y], {x, y}, or \"x y\" vec2.";
        return false;
      }
      if (spec.hasBounds) {
        vec.x = std::clamp(vec.x, spec.minVal, spec.maxVal);
        vec.y = std::clamp(vec.y, spec.minVal, spec.maxVal);
      }
      entry.value = iota::core::formatF2(vec);
      return true;
    }

    case PropertyTypeTag::MVarFloat:
    case PropertyTypeTag::MVarVec2f: {
      std::string formatted;
      if (!parseMVarJson(val, formatted, outErr)) {
        return false;
      }
      entry.value = std::move(formatted);
      return true;
    }

    case PropertyTypeTag::ColorRgb:
    case PropertyTypeTag::ColorRgba:
    case PropertyTypeTag::ColorRgbHl: {
      iota::core::ColorRgba col;
      if (!parseColorRgbaJson(val, col)) {
        outErr = "Property '" + leafKey + "' expects color (#RRGGBB, #AARRGGBB, ARGB int, or [r,g,b,a]).";
        return false;
      }
      if (spec.tag != PropertyTypeTag::ColorRgba) {
        col.a = 255;
      }
      entry.value = static_cast<int64_t>(col.toArgbInt32());
      return true;
    }

    case PropertyTypeTag::ColorHsla4f:
    case PropertyTypeTag::ColorHslaAlpha4f: {
      iota::core::ColorHslaNorm hsla;
      if (!parseColorHslaJson(val, hsla)) {
        outErr = "Property '" + leafKey + "' expects HSLA string, [h,s,l,a], {h,s,l,a}, or #hex color.";
        return false;
      }
      entry.value = iota::core::formatHsla4f(hsla);
      return true;
    }

    case PropertyTypeTag::Select: {
      if (!val.is_string()) {
        outErr = "Property '" + leafKey + "' expects a string option.";
        return false;
      }
      const std::string chosen = val.get<std::string>();
      if (leafKey == "measureWhat") {
        const auto& modes = iota::model::allMeasureWhatModes();
        for (std::string_view m : modes) {
          if (eqCI(m, chosen)) {
            entry.value = std::string(m);
            return true;
          }
        }
        outErr = "Invalid measureWhat mode '" + chosen + "'.";
        return false;
      }
      if (!spec.choices.empty()) {
        for (const auto& ch : spec.choices) {
          if (eqCI(ch, chosen)) {
            entry.value = ch;
            return true;
          }
        }
        std::string allowed;
        for (size_t i = 0; i < spec.choices.size(); ++i) {
          if (i > 0) allowed += ", ";
          allowed += spec.choices[i];
        }
        outErr = "Invalid choice '" + chosen + "' for '" + leafKey + "'. Allowed: " + allowed;
        return false;
      }
      entry.value = chosen;
      return true;
    }

    case PropertyTypeTag::Child:
    case PropertyTypeTag::DynamicGroup: {
      if (val.is_string()) {
        const std::string chosen = val.get<std::string>();
        std::string canonical = chosen;
        if (eqCI(leafKey, "measureWhat")) {
          const auto& modes = iota::model::allMeasureWhatModes();
          bool matched = false;
          for (std::string_view m : modes) {
            if (eqCI(m, chosen)) {
              canonical = std::string(m);
              matched = true;
              break;
            }
          }
          if (!matched) {
            outErr = "Invalid measureWhat mode '" + chosen + "'.";
            return false;
          }
        } else if (eqCI(leafKey, "blendMode")) {
          static constexpr const char* kAllBlendModes[] = {
              "Opaque", "Alpha", "PreMulAlpha", "Screen", "Add", "AddAlpha",
              "Multiply", "Overlay", "SoftLight", "HardLight", "ColorDodge",
              "Difference", "Exclusion", "Subtract", "Lighten", "Darken"};
          bool matched = false;
          for (const char* bm : kAllBlendModes) {
            if (eqCI(bm, chosen)) {
              canonical = bm;
              matched = true;
              break;
            }
          }
          if (!matched) {
            outErr = "Invalid blendMode '" + chosen + "'.";
            return false;
          }
        } else if (!spec.choices.empty()) {
          bool matched = false;
          for (const auto& ch : spec.choices) {
            if (eqCI(ch, chosen)) {
              canonical = ch;
              matched = true;
              break;
            }
          }
          if (!matched) {
            std::string allowed;
            for (size_t i = 0; i < spec.choices.size(); ++i) {
              if (i > 0) allowed += ", ";
              allowed += spec.choices[i];
            }
            outErr = "Invalid choice '" + chosen + "' for '" + leafKey + "'. Allowed: " + allowed;
            return false;
          }
        }
        entry.value = canonical;
        iota::model::seedVariantChildren(entry, leafKey, canonical);
        return true;
      }
      if (spec.tag == PropertyTypeTag::DynamicGroup && eqCI(leafKey, "displacementFields") && val.is_array()) {
        entry.children.clear();
        size_t idx = 0;
        for (const auto& item : val) {
          if (idx >= 8) break;
          if (!item.is_object()) {
            outErr = "Each entry in 'displacementFields' must be an object.";
            return false;
          }
          std::string ftype = "Noise";
          if (item.contains("type") && item["type"].is_string()) {
            ftype = item["type"].get<std::string>();
          }
          iota::model::PropertyEntry fieldEntry = iota::model::createDefaultDisplacementFieldEntry(ftype);
          for (auto it = item.begin(); it != item.end(); ++it) {
            if (eqCI(it.key(), "type")) continue;
            iota::model::PropertyEntry* child = fieldEntry.findChild(it.key());
            std::string childKey = it.key();
            if (!child) {
              for (auto& ch : fieldEntry.children) {
                if (eqCI(ch.key, it.key())) {
                  child = &ch.entry;
                  childKey = ch.key;
                  break;
                }
              }
            }
            if (!child) {
              outErr = "Unknown displacement field parameter '" + it.key() + "' on field type '" + ftype + "'.";
              return false;
            }
            if (!applyPropertyValue(iota::model::ElementType::Unknown, childKey, *child, it.value(), outErr)) {
              return false;
            }
          }
          entry.children.push_back({"field_" + std::to_string(idx++), std::move(fieldEntry)});
        }
        return true;
      }
      if (val.is_object()) {
        const std::string curVariant =
            std::holds_alternative<std::string>(entry.value) ? std::get<std::string>(entry.value) : std::string{};
        iota::model::seedVariantChildren(entry, leafKey, curVariant);
        for (auto it = val.begin(); it != val.end(); ++it) {
          iota::model::PropertyEntry* child = entry.findChild(it.key());
          std::string childKey = it.key();
          if (!child) {
            for (auto& ch : entry.children) {
              if (eqCI(ch.key, it.key())) {
                child = &ch.entry;
                childKey = ch.key;
                break;
              }
            }
          }
          if (!child && (eqCI(it.key(), "A") || eqCI(it.key(), "B")) && entry.findChild("measureWhat") != nullptr) {
            childKey = eqCI(it.key(), "A") ? "A" : "B";
            iota::model::seedVariantChildren(entry, leafKey, "Constant");
            child = entry.findChild(childKey);
          }
          if (!child) {
            outErr = "Unknown child key '" + it.key() + "' under '" + leafKey + "'.";
            return false;
          }
          if (!applyPropertyValue(iota::model::ElementType::Unknown, childKey, *child, it.value(), outErr)) {
            return false;
          }
        }
        return true;
      }
      outErr = "Group property '" + leafKey + "' expects a variant string or child object.";
      return false;
    }

    case PropertyTypeTag::Text:
    case PropertyTypeTag::ProText:
    case PropertyTypeTag::CodeText:
    case PropertyTypeTag::Image:
    case PropertyTypeTag::ParticleImage:
    case PropertyTypeTag::Asset:
    case PropertyTypeTag::ProAsset:
    default: {
      if (val.is_string()) {
        entry.value = val.get<std::string>();
        return true;
      }
      if (std::holds_alternative<double>(entry.value) && val.is_number()) {
        entry.value = val.get<double>();
        return true;
      }
      if (std::holds_alternative<int64_t>(entry.value) && val.is_number()) {
        entry.value = val.is_number_integer() ? val.get<int64_t>() : std::llround(val.get<double>());
        return true;
      }
      outErr = "Property '" + leafKey + "' expects a string value.";
      return false;
    }
  }
}

bool resolveOrSeedProperty(iota::model::PropertyBag& bag,
                           iota::model::ElementType ownerType,
                           int compIdx,
                           std::string_view propPath,
                           iota::model::PropertyEntry*& outEntry,
                           std::string& outLeafKey,
                           std::string& outErr) {
  std::vector<std::string> parts;
  size_t pos = 0;
  while (pos <= propPath.size()) {
    const size_t dot = propPath.find('.', pos);
    if (dot == std::string_view::npos) {
      parts.emplace_back(propPath.substr(pos));
      break;
    }
    parts.emplace_back(propPath.substr(pos, dot - pos));
    pos = dot + 1;
  }
  if (parts.empty() || parts[0].empty()) {
    outErr = "Property key cannot be empty.";
    return false;
  }

  iota::model::PropertyEntry* cur = bag.find(parts[0]);
  if (!cur) {
    for (auto& item : bag.items()) {
      if (eqCI(item.key, parts[0])) {
        cur = &item.entry;
        parts[0] = item.key;
        break;
      }
    }
  }
  if (!cur) {
    iota::model::PropertyBag defaults =
        (ownerType == iota::model::ElementType::Composition)
            ? iota::model::createDefaultComposition(std::max(0, compIdx)).props
            : iota::model::createDefaultElement(ownerType).props;
    const std::string* canonicalKey = nullptr;
    const iota::model::PropertyEntry* defEntry = defaults.find(parts[0]);
    if (defEntry) {
      canonicalKey = &parts[0];
    } else {
      for (const auto& item : defaults.items()) {
        if (eqCI(item.key, parts[0])) {
          defEntry = &item.entry;
          canonicalKey = &item.key;
          break;
        }
      }
    }
    if (defEntry && canonicalKey) {
      bag.getOrAdd(*canonicalKey) = *defEntry;
      cur = bag.find(*canonicalKey);
    } else if (ownerType != iota::model::ElementType::Composition) {
      if (eqCI(parts[0], "parentId")) {
        bag.setInt("parentId", -1, -1, 1000000, "0_general");
        cur = bag.find("parentId");
        parts[0] = "parentId";
      } else if (eqCI(parts[0], "trackMatteLayerId")) {
        bag.setInt("trackMatteLayerId", -1, -1, 1000000, "0_general");
        cur = bag.find("trackMatteLayerId");
        parts[0] = "trackMatteLayerId";
      } else if (eqCI(parts[0], "trackMatteMode")) {
        bag.setString("trackMatteMode", "None", "sel None Alpha AlphaInverted Luma LumaInverted", "0_general");
        cur = bag.find("trackMatteMode");
        parts[0] = "trackMatteMode";
      } else if (eqCI(parts[0], "locked")) {
        bag.setBool("locked", false, "0_general", "b");
        cur = bag.find("locked");
        parts[0] = "locked";
      } else if (eqCI(parts[0], "shy")) {
        bag.setBool("shy", false, "0_general", "b");
        cur = bag.find("shy");
        parts[0] = "shy";
      }
    }
  }
  if (!cur) {
    outErr = "Unknown property '" + parts[0] + "' on element type '" +
             std::string(ownerType == iota::model::ElementType::Composition
                             ? "Composition"
                             : iota::model::elementTypeToString(ownerType)) +
             "'.";
    return false;
  }

  std::string curKey = parts[0];
  for (size_t i = 1; i < parts.size(); ++i) {
    if (parts[i].empty()) {
      outErr = "Empty child segment in property path '" + std::string(propPath) + "'.";
      return false;
    }
    auto findChildCI = [&](std::string& keySeg) -> iota::model::PropertyEntry* {
      if (auto* direct = cur->findChild(keySeg)) return direct;
      for (auto& ch : cur->children) {
        if (eqCI(ch.key, keySeg)) {
          keySeg = ch.key;
          return &ch.entry;
        }
      }
      return nullptr;
    };
    auto* next = findChildCI(parts[i]);
    if (!next && std::holds_alternative<std::string>(cur->value)) {
      iota::model::seedVariantChildren(*cur, curKey, std::get<std::string>(cur->value));
      next = findChildCI(parts[i]);
    }
    if (!next && (eqCI(parts[i], "A") || eqCI(parts[i], "B")) && cur->findChild("measureWhat") != nullptr) {
      const std::string abKey = eqCI(parts[i], "A") ? "A" : "B";
      iota::model::seedVariantChildren(*cur, curKey, "Constant");
      next = cur->findChild(abKey);
      parts[i] = abKey;
    }
    if (!next) {
      outErr = "Unknown child property '" + parts[i] + "' in path '" + std::string(propPath) + "'.";
      return false;
    }
    curKey = parts[i];
    cur = next;
  }

  outEntry = cur;
  outLeafKey = parts.back();
  return true;
}

nlohmann::json summarizeProject(const IStudioBridgeTarget& target) {
  const auto& proj = target.project();
  nlohmann::json comps = nlohmann::json::array();
  for (size_t ci = 0; ci < proj.compositions.size(); ++ci) {
    const auto& comp = proj.compositions[ci];
    nlohmann::json elems = nlohmann::json::array();
    auto summarizeEffects = [](const std::vector<iota::model::Element>& fxList) {
      nlohmann::json arr = nlohmann::json::array();
      for (size_t fi = 0; fi < fxList.size(); ++fi) {
        const auto& fx = fxList[fi];
        arr.push_back({
            {"effect_index", static_cast<int>(fi)},
            {"runtime_id", fx.runtimeId()},
            {"type", fx.typeName},
            {"name", fx.displayName},
            {"visible", fx.props.getBool("visible", true)},
        });
      }
      return arr;
    };
    for (size_t ei = 0; ei < comp.elements.size(); ++ei) {
      const auto& el = comp.elements[ei];
      elems.push_back({
          {"element_index", static_cast<int>(ei)},
          {"runtime_id", el.runtimeId()},
          {"type", el.typeName},
          {"name", el.displayName},
          {"visible", el.props.getBool("visible", true)},
          {"soloed", iota::model::isElementSoloedInComposition(proj, static_cast<int>(ci), static_cast<int>(ei))},
          {"effects", summarizeEffects(el.effects)},
      });
    }
    const bool isMain = (!proj.metadata.mainCompositionId.empty() && comp.id == proj.metadata.mainCompositionId) ||
                        (proj.metadata.mainCompositionId.empty() && ci == 0);
    comps.push_back({
        {"composition_index", static_cast<int>(ci)},
        {"id", comp.id},
        {"name", comp.displayName},
        {"width", comp.width},
        {"height", comp.height},
        {"fps", comp.fps},
        {"environment_mode", comp.environmentMode},
        {"cubemap_face_size", comp.cubemapFaceSize},
        {"is_main", isMain},
        {"element_count", static_cast<int>(comp.elements.size())},
        {"elements", std::move(elems)},
        {"effects", summarizeEffects(comp.effects)},
    });
  }

  nlohmann::json assets = nlohmann::json::array();
  for (const auto& [name, bytes] : proj.localAssets) {
    const std::string uri = "local:" + name;
    auto folderIt = proj.metadata.assetFolders.find(name);
    assets.push_back({
        {"name", name},
        {"uri", uri},
        {"bytes", bytes.size()},
        {"reference_count", iota::model::countAssetReferences(proj, uri)},
        {"folder", folderIt != proj.metadata.assetFolders.end() ? folderIt->second : ""},
    });
  }

  const auto curPath = target.currentProjectPath();
  return {
      {"mode", target.isLiveStudio() ? "live_studio" : "headless"},
      {"current_project_path", iota::core::pathToUtf8(curPath)},
      {"is_mcp_working_copy", isMcpWorkingCopyPath(curPath)},
      {"metadata",
       {
           {"name", proj.metadata.name},
           {"notes", proj.metadata.notes},
           {"audio_path", proj.metadata.audioPath},
           {"preview_width", target.previewWidth()},
           {"preview_height", target.previewHeight()},
           {"target_fps", target.targetFps()},
           {"main_composition_id", proj.metadata.mainCompositionId},
           {"work_area_start_sec", proj.metadata.workAreaStartSec},
           {"work_area_end_sec", proj.metadata.workAreaEndSec},
           {"work_area_loop", proj.metadata.workAreaLoop},
           {"markers", [&]() {
              nlohmann::json mkArr = nlohmann::json::array();
              for (const auto& mk : proj.metadata.markers) {
                mkArr.push_back({
                    {"time_sec", mk.timeSec},
                    {"label", mk.label},
                    {"color_index", mk.colorIndex},
                });
              }
              return mkArr;
            }()},
       }},
      {"can_undo", target.canUndo()},
      {"can_redo", target.canRedo()},
      {"compositions", std::move(comps)},
      {"local_assets", std::move(assets)},
      {"desktop_keyframe_tracks", static_cast<int>(proj.desktopTracks.size())},
      {"keyframe_tracks", [&]() {
         nlohmann::json tracksArr = nlohmann::json::array();
         for (const auto& tr : proj.desktopTracks) {
           tracksArr.push_back({
               {"composition_index", tr.compositionIndex},
               {"element_index", tr.elementIndex},
               {"property_path", tr.propertyPath},
               {"value_type", std::string(iota::model::keyframeValueTypeToString(tr.valueType))},
               {"keyframe_count", static_cast<int>(tr.keyframes.size())},
           });
         }
         return tracksArr;
       }()},
  };
}

nlohmann::json buildElementSchemaJson(iota::model::ElementType type) {
  const auto& edoc = iota::model::getElementDoc(type);
  const iota::model::PropertyBag bag =
      (type == iota::model::ElementType::Composition)
          ? iota::model::createDefaultComposition(0).props
          : iota::model::createDefaultElement(type).props;

  nlohmann::json props = nlohmann::json::array();
  for (const auto& item : bag.items()) {
    nlohmann::json pj = serializePropertyEntryJson(type, item.key, item.entry, true, false);
    if (!pj.is_null()) {
      props.push_back(std::move(pj));
    }
  }

  return {
      {"type", type == iota::model::ElementType::Composition
                   ? "Composition"
                   : std::string(iota::model::elementTypeToString(type))},
      {"display_name", edoc.displayName},
      {"category", edoc.category},
      {"overview", edoc.overview},
      {"tips", edoc.tips},
      {"properties", std::move(props)},
  };
}

nlohmann::json buildAllDocsJson(std::string_view uri) {
  if (uri == "iota://docs/elements") {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& ed : iota::model::allElementDocs()) {
      arr.push_back({
          {"type", ed.type == iota::model::ElementType::Composition
                       ? "Composition"
                       : std::string(iota::model::elementTypeToString(ed.type))},
          {"display_name", ed.displayName},
          {"category", ed.category},
          {"overview", ed.overview},
          {"tips", ed.tips},
      });
    }
    return arr;
  }
  if (uri == "iota://docs/mvar-modes") {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& m : iota::model::allMVarModeDocs()) {
      arr.push_back({
          {"mode", m.mode},
          {"display_name", m.displayName},
          {"summary", m.summary},
          {"param_a", m.paramA},
          {"param_b", m.paramB},
      });
    }
    return arr;
  }
  if (uri == "iota://docs/text-tokens") {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& tk : iota::model::allTextTokenDocs()) {
      arr.push_back({{"token", tk.token}, {"summary", tk.summary}});
    }
    return arr;
  }
  return {};
}

nlohmann::json makeToolDef(const char* name,
                           const char* desc,
                           nlohmann::json props = nlohmann::json::object(),
                           std::vector<std::string> required = {}) {
  nlohmann::json schema = {
      {"type", "object"},
      {"properties", std::move(props)},
  };
  if (!required.empty()) {
    schema["required"] = std::move(required);
  }
  return {
      {"name", name},
      {"description", desc},
      {"inputSchema", std::move(schema)},
  };
}

}  // namespace

nlohmann::json listMcpToolDefinitions() {
  nlohmann::json tools = nlohmann::json::array();

  tools.push_back(makeToolDef(
      "project_new",
      "Create a new empty or template Iota Studio project (starter, minimal_circular, dual_comp_glow, horizontal_curve, blank).",
      {{"template", {{"type", "string"}, {"description", "Template name: starter, minimal_circular, dual_comp_glow, horizontal_curve, or blank"}}},
       {"name", {{"type", "string"}}},
       {"width", {{"type", "integer"}}},
       {"height", {{"type", "integer"}}},
       {"fps", {{"type", "integer"}}}}));

  tools.push_back(makeToolDef(
      "project_open",
      "Load an .iota, .viz, or .json visualizer file. When Studio Live Bridge is active, automatically creates and switches onto a sibling <name>.mcp.iota working copy.",
      {{"path", {{"type", "string"}}}},
      {"path"}));

  tools.push_back(makeToolDef(
      "project_save",
      "Save the current project (.iota or .json recommended). Existing .viz files are protected unless allow_viz_overwrite is true.",
      {{"path", {{"type", "string"}, {"description", "Target file path (optional when already associated with a .iota working copy)"}}},
       {"allow_viz_overwrite", {{"type", "boolean"}, {"description", "Must be true to overwrite an existing legacy .viz template"}}}}));

  tools.push_back(makeToolDef(
      "project_get_summary",
      "Return compositions, layers (indices, runtime IDs, visibility, solo), metadata, and embedded local assets."));

  tools.push_back(makeToolDef(
      "project_set_metadata",
      "Update project metadata: name, notes, preview width/height, target FPS, main_composition_id, work area, and timeline markers.",
      {{"name", {{"type", "string"}}},
       {"notes", {{"type", "string"}}},
       {"preview_width", {{"type", "integer"}}},
       {"preview_height", {{"type", "integer"}}},
       {"target_fps", {{"type", "integer"}}},
       {"main_composition_id", {{"type", "string"}}},
       {"work_area_start_sec", {{"type", "number"}}},
       {"work_area_end_sec", {{"type", "number"}}},
       {"work_area_loop", {{"type", "boolean"}}},
       {"markers", {{"type", "array"}, {"description", "Array of {time_sec, label, color_index} timeline markers"}}}}));

  tools.push_back(makeToolDef(
      "project_import_asset",
      "Import a local image or font file into project.localAssets and return its local:<name> URI.",
      {{"file_path", {{"type", "string"}}},
       {"asset_name", {{"type", "string"}}},
       {"folder", {{"type", "string"}}}},
      {"file_path"}));

  tools.push_back(makeToolDef(
      "composition_add",
      "Add a new composition with a stable ID and optional per-comp width, height, and fps.",
      {{"name", {{"type", "string"}}},
       {"width", {{"type", "integer"}, {"description", "0 = inherit project preview width"}}},
       {"height", {{"type", "integer"}, {"description", "0 = inherit project preview height"}}},
       {"fps", {{"type", "integer"}, {"description", "0 = inherit project target fps"}}},
       {"environment_mode", {{"type", "string"}, {"description", "'2D' (default) or 'Cubemap360'"}}},
       {"cubemap_face_size", {{"type", "integer"}, {"description", "Face resolution in px for Cubemap360 (128..2048, default 512)"}}}}));

  tools.push_back(makeToolDef(
      "composition_set_settings",
      "Update a composition's name, dimensions (width/height, 0=inherit), fps (0=inherit), or set it as the main output composition.",
      {{"composition_index", {{"type", "integer"}}},
       {"composition_id", {{"type", "string"}}},
       {"name", {{"type", "string"}}},
       {"width", {{"type", "integer"}}},
       {"height", {{"type", "integer"}}},
       {"fps", {{"type", "integer"}}},
       {"environment_mode", {{"type", "string"}, {"description", "'2D' or 'Cubemap360'"}}},
       {"cubemap_face_size", {{"type", "integer"}}},
       {"set_as_main", {{"type", "boolean"}}}}));

  tools.push_back(makeToolDef(
      "composition_rename",
      "Rename an existing composition.",
      {{"composition_index", {{"type", "integer"}}},
       {"name", {{"type", "string"}}}},
      {"composition_index", "name"}));

  tools.push_back(makeToolDef(
      "composition_duplicate",
      "Duplicate a composition cleanly with a fresh stable ID and fresh element IDs.",
      {{"composition_index", {{"type", "integer"}}}},
      {"composition_index"}));

  tools.push_back(makeToolDef(
      "composition_delete",
      "Safely delete a composition by composition_index or composition_id, clearing any nested references.",
      {{"composition_index", {{"type", "integer"}}},
       {"composition_id", {{"type", "string"}}}}));

  tools.push_back(makeToolDef(
      "composition_nest",
      "Nest a source composition inside a target composition as an Image layer referencing comp:<id>, with automatic cycle detection.",
      {{"source_composition_index", {{"type", "integer"}}},
       {"source_composition_id", {{"type", "string"}}},
       {"target_composition_index", {{"type", "integer"}}},
       {"target_composition_id", {{"type", "string"}}},
       {"name", {{"type", "string"}}},
       {"insert_index", {{"type", "integer"}}},
       {"blend_mode", {{"type", "string"}}}}));

  tools.push_back(makeToolDef(
      "effect_add",
      "Add an AE-style inline effect (BlurEffect, RgbSplitEffect, MotionBlurEffect, ShakeEffect, TwitchEffect, MirrorEffect, CustomShader) directly onto a composition (element_index=-1) or a layer (element_index>=0).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}, {"description", "-1 or omit for Composition Effects; >=0 for Layer Effect Controls"}}},
       {"effect_type", {{"type", "string"}}},
       {"name", {{"type", "string"}}},
       {"insert_index", {{"type", "integer"}}}},
      {"effect_type"}));

  tools.push_back(makeToolDef(
      "effect_remove",
      "Remove an inline effect from a composition (element_index=-1) or layer (element_index>=0).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"effect_index", {{"type", "integer"}}}},
      {"effect_index"}));

  tools.push_back(makeToolDef(
      "effect_move",
      "Reorder an inline effect in a composition or layer effect stack.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"from_index", {{"type", "integer"}}},
       {"to_index", {{"type", "integer"}}}},
      {"from_index", "to_index"}));

  tools.push_back(makeToolDef(
      "effect_get_properties",
      "Inspect properties of an inline effect on a composition (element_index=-1) or layer (element_index>=0).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"effect_index", {{"type", "integer"}}}},
      {"effect_index"}));

  tools.push_back(makeToolDef(
      "effect_set_properties",
      "Update properties on an inline effect attached to a composition (element_index=-1) or layer (element_index>=0).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"effect_index", {{"type", "integer"}}},
       {"properties", {{"type", "object"}}}},
      {"effect_index", "properties"}));

  tools.push_back(makeToolDef(
      "layer_add",
      "Add a layer/effect (AudioProvider, SoundKeys, Bars, Particles, ParticleForm, Image, Video, Shape, Text, StatText, BlurEffect, RgbSplitEffect, MotionBlurEffect, ShakeEffect, TwitchEffect, MirrorEffect, AppLogo, CustomShader).",
      {{"element_type", {{"type", "string"}}},
       {"composition_index", {{"type", "integer"}}},
       {"insert_index", {{"type", "integer"}}},
       {"name", {{"type", "string"}}}},
      {"element_type"}));

  tools.push_back(makeToolDef(
      "layer_remove",
      "Remove a layer from a composition.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}}},
      {"composition_index", "element_index"}));

  tools.push_back(makeToolDef(
      "layer_rename",
      "Rename a layer.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"name", {{"type", "string"}}}},
      {"composition_index", "element_index", "name"}));

  tools.push_back(makeToolDef(
      "layer_duplicate",
      "Duplicate a layer with fresh runtime IDs and synced keyframe tracks.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}}},
      {"composition_index", "element_index"}));

  tools.push_back(makeToolDef(
      "layer_move",
      "Move a layer within a composition or across compositions.",
      {{"src_composition_index", {{"type", "integer"}}},
       {"src_element_index", {{"type", "integer"}}},
       {"dst_composition_index", {{"type", "integer"}}},
       {"dst_insert_index", {{"type", "integer"}}}},
      {"src_composition_index", "src_element_index", "dst_composition_index"}));

  tools.push_back(makeToolDef(
      "layer_set_visible",
      "Show or hide a layer.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"visible", {{"type", "boolean"}}}},
      {"composition_index", "element_index", "visible"}));

  tools.push_back(makeToolDef(
      "layer_solo",
      "Toggle solo visibility on one or more layers inside a composition.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_indices", {{"type", "array"}, {"items", {{"type", "integer"}}}}}},
      {"composition_index", "element_indices"}));

  tools.push_back(makeToolDef(
      "layer_precompose",
      "Move selected layers into a new secondary composition and replace them with a composite Image host layer.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_indices", {{"type", "array"}, {"items", {{"type", "integer"}}}}},
       {"name", {{"type", "string"}}}},
      {"composition_index", "element_indices"}));

  tools.push_back(makeToolDef(
      "layer_get_properties",
      "Read properties, human-readable names, valid ranges/choices, nested children, and documentation for a layer (or element_index=-1 for composition HDR/bloom properties).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"include_docs", {{"type", "boolean"}}},
       {"include_hidden", {{"type", "boolean"}}}},
      {"composition_index"}));

  tools.push_back(makeToolDef(
      "layer_set_properties",
      "Batch-update properties on a layer (or element_index=-1 for composition properties). Supports scalar values, [x,y] vec2, #RRGGBB/#AARRGGBB hex colors, MVar expressions, CustomShader GLSL, and dotted paths like 'segment1.barWidth'.",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"properties", {{"type", "object"}}},
       {"undo_label", {{"type", "string"}}}},
      {"composition_index", "properties"}));

  tools.push_back(makeToolDef(
      "layer_set_keyframe",
      "Insert or update one or more typed/eased keyframes on any layer or composition property (use element_index=-1 for composition properties).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"property_path", {{"type", "string"}}},
       {"time_sec", {{"type", "number"}}},
       {"value", {{"description", "Typed value matching the property (number, [x,y], color hex/array, bool, or string)."}}},
       {"easing", {{"type", "string"}}},
       {"bezier", {{"type", "array"}, {"items", {{"type", "number"}}}}},
       {"tangent_mode", {{"type", "string"}}},
       {"in_influence", {{"type", "number"}}},
       {"in_speed", {{"type", "number"}}},
       {"out_influence", {{"type", "number"}}},
       {"out_speed", {{"type", "number"}}},
       {"keyframes", {{"type", "array"}, {"items", {{"type", "object"}}}}}},
      {"composition_index", "element_index", "property_path"}));

  tools.push_back(makeToolDef(
      "layer_clear_keyframes",
      "Clear keyframe(s) on a layer or composition (element_index=-1). Pass time_sec to remove a single keyframe, or omit time_sec (and optionally property_path) to clear track(s).",
      {{"composition_index", {{"type", "integer"}}},
       {"element_index", {{"type", "integer"}}},
       {"property_path", {{"type", "string"}}},
       {"time_sec", {{"type", "number"}}},
       {"tolerance_sec", {{"type", "number"}}}},
      {"composition_index", "element_index"}));

  tools.push_back(makeToolDef(
      "docs_list_elements",
      "List all documented Iota Studio layer types, effects, and Composition settings."));

  tools.push_back(makeToolDef(
      "docs_get_element_schema",
      "Get full property schema, units, numeric ranges, choices, and usage notes for an element type (or 'Composition').",
      {{"element_type", {{"type", "string"}}}},
      {"element_type"}));

  tools.push_back(makeToolDef(
      "docs_search",
      "Search across element properties, internal keys, all 26 MVar audio-reactive signal modes, and text tokens.",
      {{"query", {{"type", "string"}}}},
      {"query"}));

  tools.push_back(makeToolDef(
      "audio_load",
      "Load an audio file (MP3/FLAC/WAV/OGG) or generate a synthetic sine test tone for visual testing.",
      {{"file_path", {{"type", "string"}}},
       {"synthetic_freq_hz", {{"type", "number"}}},
       {"synthetic_duration_sec", {{"type", "number"}}}}));

  tools.push_back(makeToolDef(
      "render_preview_frame",
      "Render a frame of any composition with OpenGL 4.5 SceneRenderer, returning render telemetry and an inline PNG image.",
      {{"width", {{"type", "integer"}}},
       {"height", {{"type", "integer"}}},
       {"time_sec", {{"type", "number"}}},
       {"pre_roll_frames", {{"type", "integer"}}},
       {"fxaa", {{"type", "boolean"}}},
       {"return_image", {{"type", "boolean"}}},
       {"save_png_path", {{"type", "string"}}},
       {"composition_index", {{"type", "integer"}, {"description", "Optional composition index to render independently"}}},
       {"target_composition_id", {{"type", "string"}, {"description", "Optional stable composition ID to render independently"}}}}));

  tools.push_back(makeToolDef(
      "export_list_encoders",
      "Probe FFmpeg availability and GPU hardware video encoders (NVIDIA NVENC, Linux VA-API, AMD AMF, Intel Quick Sync) plus CPU software encoders."));

  tools.push_back(makeToolDef(
      "export_video",
      "Export MP4 video using hardware GPU (auto/nvenc/vaapi/amf/qsv) or CPU (x264/x265) encoding with automatic CPU fallback.",
      {{"output_path", {{"type", "string"}}},
       {"width", {{"type", "integer"}}},
       {"height", {{"type", "integer"}}},
       {"fps", {{"type", "integer"}}},
       {"bitrate_kbps", {{"type", "integer"}}},
       {"codec", {{"type", "string", }, {"description", "h264 or h265"}}},
       {"encoder_backend", {{"type", "string"}, {"description", "auto, nvenc, vaapi, amf, qsv, or cpu"}}},
       {"encoder_preset", {{"type", "string"}, {"description", "fast, balanced, or quality"}}},
       {"fallback_to_cpu", {{"type", "boolean"}}},
       {"start_sec", {{"type", "number"}}},
       {"end_sec", {{"type", "number"}}},
       {"pre_roll_frames", {{"type", "integer"}}},
       {"fxaa", {{"type", "boolean"}}},
       {"composition_index", {{"type", "integer"}, {"description", "Optional composition index to export"}}},
       {"target_composition_id", {{"type", "string"}, {"description", "Optional stable composition ID to export"}}}},
      {"output_path"}));

  tools.push_back(makeToolDef(
      "studio_status",
      "Return session mode (headless vs live_studio), current project path/working-copy status, audio playback state, and undo availability."));

  tools.push_back(makeToolDef(
      "studio_playback",
      "Control audio playback state (play, pause, stop, toggle, or seek).",
      {{"action", {{"type", "string"}}},
       {"seek_sec", {{"type", "number"}}}},
      {"action"}));

  tools.push_back(makeToolDef(
      "studio_undo",
      "Undo the last edit in the current session."));

  tools.push_back(makeToolDef(
      "studio_redo",
      "Redo a previously undone edit in the current session."));

  tools.push_back(makeToolDef(
      "studio_connect",
      "Connect iota_mcp to a running Iota Studio GUI window with MCP Live Bridge enabled.",
      {{"pipe_name", {{"type", "string"}}},
       {"timeout_ms", {{"type", "integer"}}}}));

  tools.push_back(makeToolDef(
      "studio_disconnect",
      "Disconnect from the live Studio GUI bridge and return to standalone headless mode."));

  return tools;
}

nlohmann::json listMcpResourceDefinitions() {
  return nlohmann::json::array({
      {{"uri", "iota://docs/elements"},
       {"name", "Element & Composition Documentation"},
       {"description", "Overview, category, and authoring tips for every built-in element and effect."},
       {"mimeType", "application/json"}},
      {{"uri", "iota://docs/mvar-modes"},
       {"name", "MVar Audio Reactivity Modes"},
       {"description", "All 26 MVar signal sources and parameter meanings."},
       {"mimeType", "application/json"}},
      {{"uri", "iota://docs/text-tokens"},
       {"name", "Dynamic Text Tokens"},
       {"description", "Supported {Token} placeholders for Text and StatText layers."},
       {"mimeType", "application/json"}},
      {{"uri", "iota://docs/custom-shader"},
       {"name", "CustomShader GLSL 450 Reference"},
       {"description", "Built-in shader uniforms, varyings, and starter GLSL snippet."},
       {"mimeType", "application/json"}},
      {{"uri", "iota://project/current"},
       {"name", "Current Project Summary"},
       {"description", "Live or headless project structure, layers, and assets."},
       {"mimeType", "application/json"}},
  });
}

nlohmann::json readMcpResource(IStudioBridgeTarget& target,
                                 std::string_view uri,
                                 bool& outFound,
                                 std::string& outError) {
  outFound = true;
  auto wrapJson = [&](const nlohmann::json& j) {
    return nlohmann::json::array({
        {{"uri", std::string(uri)},
         {"mimeType", "application/json"},
         {"text", j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)}},
    });
  };

  if (uri == "iota://docs/elements" || uri == "iota://docs/mvar-modes" || uri == "iota://docs/text-tokens") {
    return wrapJson(buildAllDocsJson(uri));
  }
  if (uri == "iota://docs/custom-shader") {
    const nlohmann::json j = {
        {"glsl_version", "#version 450 core"},
        {"output", "out vec4 iota_FragColor;"},
        {"inputs", nlohmann::json::array({"in vec2 v_uv;", "in vec4 v_color;"})},
        {"uniforms",
         nlohmann::json::array({
             {{"name", "u_texture"}, {"type", "sampler2D"}, {"description", "Input from Target Image (e.g. composition:0 or composition:1)"}},
             {{"name", "u_time"}, {"type", "float"}, {"description", "Timeline time in seconds"}},
             {{"name", "u_resolution"}, {"type", "vec2"}, {"description", "Canvas pixel size"}},
             {{"name", "u_beat"}, {"type", "float"}, {"description", "Normalized beat [0..1] from AudioProvider 1"}},
             {{"name", "u_soundKeys"}, {"type", "vec4"}, {"description", "(R1, R2, R3, beat)"}},
             {{"name", "u_projView"}, {"type", "mat4"}, {"description", "Orthographic projection-view matrix"}},
         })},
    };
    return wrapJson(j);
  }
  if (uri == "iota://project/current") {
    return wrapJson(summarizeProject(target));
  }

  outFound = false;
  outError = "Unknown resource URI: " + std::string(uri);
  return nlohmann::json::array();
}

nlohmann::json executeMcpTool(IStudioBridgeTarget& target,
                              std::string_view name,
                              const nlohmann::json& args,
                              uint64_t liveRequestsHandled,
                              bool& outFound) {
  outFound = true;
  auto& proj = target.project();

  if (name == "project_new") {
    const std::string tmpl = args.value("template", std::string("starter"));
    const std::string projName = args.value("name", std::string("Untitled Project"));
    const int w = std::clamp(args.value("width", 1280), 64, 4096);
    const int h = std::clamp(args.value("height", 720), 64, 4096);
    const int fps = std::clamp(args.value("fps", 60), 15, 120);

    iota::model::Project nextProj;
    if (eqCI(tmpl, "starter")) {
      nextProj = iota::model::createStarterProject();
      nextProj.metadata.name = projName;
      nextProj.metadata.previewWidth = w;
      nextProj.metadata.previewHeight = h;
      nextProj.metadata.targetFps = fps;
    } else if (eqCI(tmpl, "minimal_circular") || eqCI(tmpl, "MinimalCircular")) {
      nextProj = iota::preset_io::createProjectFromTemplate(
          iota::preset_io::ProjectTemplateKind::MinimalCircular, projName, w, h, fps);
    } else if (eqCI(tmpl, "dual_comp_glow") || eqCI(tmpl, "DualCompGlow")) {
      nextProj = iota::preset_io::createProjectFromTemplate(
          iota::preset_io::ProjectTemplateKind::DualCompGlow, projName, w, h, fps);
    } else if (eqCI(tmpl, "horizontal_curve") || eqCI(tmpl, "HorizontalCurve") || eqCI(tmpl, "HorizontalSpectrumBar")) {
      nextProj = iota::preset_io::createProjectFromTemplate(
          iota::preset_io::ProjectTemplateKind::HorizontalCurve, projName, w, h, fps);
    } else if (eqCI(tmpl, "blank")) {
      nextProj = iota::preset_io::createProjectFromTemplate(
          iota::preset_io::ProjectTemplateKind::Blank, projName, w, h, fps);
    } else {
      return makeToolErr("Unknown template '" + tmpl +
                         "'. Use starter, minimal_circular, dual_comp_glow, horizontal_curve, or blank.");
    }

    target.createNewProject(std::move(nextProj), "MCP New Project");
    return makeToolOk(summarizeProject(target));
  }

  if (name == "project_open") {
    if (!args.contains("path") || !args["path"].is_string()) {
      return makeToolErr("project_open requires a string 'path'.");
    }
    const auto p = iota::core::pathFromUtf8(args["path"].get<std::string>());
    std::string err;
    std::filesystem::path activePath;
    if (!target.loadProject(p, &err, &activePath)) {
      return makeToolErr(err.empty() ? ("Failed to open project: " + iota::core::pathToUtf8(p)) : err);
    }
    nlohmann::json res = summarizeProject(target);
    res["opened_source_path"] = iota::core::pathToUtf8(p);
    res["active_working_path"] = iota::core::pathToUtf8(activePath);
    return makeToolOk(res);
  }

  if (name == "project_save") {
    std::filesystem::path p;
    if (args.contains("path") && args["path"].is_string()) {
      p = iota::core::pathFromUtf8(args["path"].get<std::string>());
    }
    const bool allowVizOverwrite = args.value("allow_viz_overwrite", false);
    std::string err;
    std::filesystem::path savedPath;
    if (!target.saveProject(p, allowVizOverwrite, &err, &savedPath)) {
      return makeToolErr(err.empty() ? "Failed to save project." : err);
    }
    return makeToolOk({
        {"saved", true},
        {"path", iota::core::pathToUtf8(savedPath)},
        {"is_mcp_working_copy", isMcpWorkingCopyPath(savedPath)},
    });
  }

  if (name == "project_get_summary") {
    return makeToolOk(summarizeProject(target));
  }

  if (name == "project_set_metadata") {
    if (args.contains("name") && args["name"].is_string()) {
      proj.metadata.name = iota::core::sanitizeUtf8(args["name"].get<std::string>());
    }
    if (args.contains("notes") && args["notes"].is_string()) {
      proj.metadata.notes = iota::core::sanitizeUtf8(args["notes"].get<std::string>());
    }
    const int pw = args.value("preview_width", 0);
    const int ph = args.value("preview_height", 0);
    const int fps = args.value("target_fps", 0);
    if (pw > 0 || ph > 0 || fps > 0) {
      target.setPreviewMetrics(pw, ph, fps);
    }
    if (args.contains("main_composition_id") && args["main_composition_id"].is_string()) {
      const std::string mid = args["main_composition_id"].get<std::string>();
      if (!mid.empty() && iota::model::findCompositionIndexById(proj, mid) < 0) {
        return makeToolErr("Unknown main_composition_id: " + mid);
      }
      proj.metadata.mainCompositionId = mid;
    }
    if (args.contains("work_area_start_sec") && args["work_area_start_sec"].is_number()) {
      proj.metadata.workAreaStartSec = args["work_area_start_sec"].get<double>();
    }
    if (args.contains("work_area_end_sec") && args["work_area_end_sec"].is_number()) {
      proj.metadata.workAreaEndSec = args["work_area_end_sec"].get<double>();
    }
    if (args.contains("work_area_loop") && args["work_area_loop"].is_boolean()) {
      proj.metadata.workAreaLoop = args["work_area_loop"].get<bool>();
    }
    if (args.contains("markers") && args["markers"].is_array()) {
      proj.metadata.markers.clear();
      for (const auto& mj : args["markers"]) {
        if (!mj.is_object()) continue;
        iota::model::TimelineMarker mk;
        mk.timeSec = std::max(0.0, mj.value("time_sec", 0.0));
        mk.label = iota::core::sanitizeUtf8(mj.value("label", std::string{}));
        mk.colorIndex = std::clamp(mj.value("color_index", 0), 0, 4);
        proj.metadata.markers.push_back(std::move(mk));
      }
      std::sort(proj.metadata.markers.begin(), proj.metadata.markers.end(),
                [](const auto& a, const auto& b) { return a.timeSec < b.timeSec; });
    }
    target.commitEdit("MCP Update Project Metadata");
    return makeToolOk(summarizeProject(target));
  }

  if (name == "project_import_asset") {
    if (!args.contains("file_path") || !args["file_path"].is_string()) {
      return makeToolErr("project_import_asset requires a string 'file_path'.");
    }
    const auto diskPath = iota::core::pathFromUtf8(args["file_path"].get<std::string>());
    if (!iota::core::pathExistsNoThrow(diskPath)) {
      return makeToolErr("Asset file not found: " + iota::core::pathToUtf8(diskPath));
    }
    std::ifstream ifs(diskPath, std::ios::binary | std::ios::ate);
    if (!ifs) {
      return makeToolErr("Failed to open asset file for reading.");
    }
    const std::streamoff sz = ifs.tellg();
    constexpr std::streamoff kMaxAssetBytes = 64LL * 1024LL * 1024LL;
    if (sz <= 0 || sz > kMaxAssetBytes) {
      return makeToolErr("Asset file is empty or exceeds 64 MB limit.");
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
      return makeToolErr("Failed reading asset bytes.");
    }

    std::string assetName = args.value("asset_name", std::string{});
    if (assetName.empty()) {
      assetName = iota::core::pathFilenameUtf8(diskPath);
    } else {
      assetName = iota::core::baseNameFromSlashPath(assetName);
    }
    if (assetName.empty()) {
      assetName = "asset.bin";
    }

    proj.localAssets[assetName] = bytes;
    const std::string folder = args.value("folder", std::string{});
    if (!folder.empty()) {
      proj.metadata.assetFolders[assetName] = folder;
      if (std::find(proj.metadata.customFolders.begin(), proj.metadata.customFolders.end(), folder) ==
          proj.metadata.customFolders.end()) {
        proj.metadata.customFolders.push_back(folder);
      }
    }
    target.commitEdit("MCP Import Asset", true, false);
    return makeToolOk({
        {"asset_name", assetName},
        {"uri", "local:" + assetName},
        {"bytes", bytes.size()},
        {"folder", folder},
    });
  }

  auto resolveCompArg = [&](const char* idxKey, const char* idKey, int& outIdx, std::string& outErr) -> bool {
    if (args.contains(idKey) && args[idKey].is_string() && !args[idKey].get<std::string>().empty()) {
      const std::string cid = args[idKey].get<std::string>();
      const int found = iota::model::findCompositionIndexById(proj, cid);
      if (found < 0) {
        outErr = std::string("Unknown ") + idKey + ": " + cid;
        return false;
      }
      outIdx = found;
      return true;
    }
    const int idx = args.value(idxKey, -1);
    if (idx < 0 || idx >= static_cast<int>(proj.compositions.size())) {
      outErr = std::string("Invalid ") + idxKey + " (count=" + std::to_string(proj.compositions.size()) + ").";
      return false;
    }
    outIdx = idx;
    return true;
  };

  if (name == "composition_add") {
    const std::string compName = args.value("name", std::string{});
    const int newIdx = iota::model::addComposition(proj, compName);
    auto& nc = proj.compositions[static_cast<size_t>(newIdx)];
    if (args.contains("width") && args["width"].is_number_integer()) {
      const int w = args["width"].get<int>();
      nc.width = (w >= 16) ? std::clamp(w, 16, 7680) : 0;
    }
    if (args.contains("height") && args["height"].is_number_integer()) {
      const int h = args["height"].get<int>();
      nc.height = (h >= 16) ? std::clamp(h, 16, 7680) : 0;
    }
    if (args.contains("fps") && args["fps"].is_number_integer()) {
      const int f = args["fps"].get<int>();
      nc.fps = (f >= 1) ? std::clamp(f, 1, 240) : 0;
    }
    if (args.contains("environment_mode") && args["environment_mode"].is_string()) {
      nc.environmentMode = eqCI(args["environment_mode"].get<std::string>(), "Cubemap360") ? "Cubemap360" : "2D";
    }
    if (args.contains("cubemap_face_size") && args["cubemap_face_size"].is_number_integer()) {
      nc.cubemapFaceSize = std::clamp(args["cubemap_face_size"].get<int>(), 128, 2048);
    }
    target.commitEdit("MCP Add Composition");
    return makeToolOk({
        {"composition_index", newIdx},
        {"id", nc.id},
        {"name", nc.displayName},
        {"width", nc.width},
        {"height", nc.height},
        {"fps", nc.fps},
        {"environment_mode", nc.environmentMode},
        {"cubemap_face_size", nc.cubemapFaceSize},
    });
  }

  if (name == "composition_set_settings") {
    int compIdx = -1;
    std::string err;
    if (!resolveCompArg("composition_index", "composition_id", compIdx, err)) {
      return makeToolErr(err);
    }
    auto& c = proj.compositions[static_cast<size_t>(compIdx)];
    if (args.contains("name") && args["name"].is_string() && !args["name"].get<std::string>().empty()) {
      c.displayName = iota::core::sanitizeUtf8(args["name"].get<std::string>());
    }
    if (args.contains("width") && args["width"].is_number_integer()) {
      const int w = args["width"].get<int>();
      c.width = (w >= 16) ? std::clamp(w, 16, 7680) : 0;
    }
    if (args.contains("height") && args["height"].is_number_integer()) {
      const int h = args["height"].get<int>();
      c.height = (h >= 16) ? std::clamp(h, 16, 7680) : 0;
    }
    if (args.contains("fps") && args["fps"].is_number_integer()) {
      const int f = args["fps"].get<int>();
      c.fps = (f >= 1) ? std::clamp(f, 1, 240) : 0;
    }
    if (args.contains("environment_mode") && args["environment_mode"].is_string()) {
      c.environmentMode = eqCI(args["environment_mode"].get<std::string>(), "Cubemap360") ? "Cubemap360" : "2D";
    }
    if (args.contains("cubemap_face_size") && args["cubemap_face_size"].is_number_integer()) {
      c.cubemapFaceSize = std::clamp(args["cubemap_face_size"].get<int>(), 128, 2048);
    }
    if (args.value("set_as_main", false)) {
      proj.metadata.mainCompositionId = c.id;
    }
    target.commitEdit("MCP Composition Settings");
    return makeToolOk({
        {"composition_index", compIdx},
        {"id", c.id},
        {"name", c.displayName},
        {"width", c.width},
        {"height", c.height},
        {"fps", c.fps},
        {"environment_mode", c.environmentMode},
        {"cubemap_face_size", c.cubemapFaceSize},
        {"main_composition_id", proj.metadata.mainCompositionId},
    });
  }

  if (name == "composition_rename") {
    const int compIdx = args.value("composition_index", -1);
    const std::string newName = args.value("name", std::string{});
    if (newName.empty() || !iota::model::renameComposition(proj, compIdx, newName)) {
      return makeToolErr("Failed to rename composition (check composition_index and non-empty name).");
    }
    target.commitEdit("MCP Rename Composition");
    return makeToolOk({
        {"composition_index", compIdx},
        {"id", proj.compositions[static_cast<size_t>(compIdx)].id},
        {"name", newName},
    });
  }

  if (name == "composition_duplicate") {
    const int compIdx = args.value("composition_index", -1);
    const int copyIdx = iota::model::duplicateComposition(proj, compIdx);
    if (copyIdx < 0) {
      return makeToolErr("Invalid composition_index for duplication.");
    }
    const auto& copyComp = proj.compositions[static_cast<size_t>(copyIdx)];
    target.commitEdit("MCP Duplicate Composition");
    return makeToolOk({
        {"source_index", compIdx},
        {"new_composition_index", copyIdx},
        {"id", copyComp.id},
        {"name", copyComp.displayName},
        {"width", copyComp.width},
        {"height", copyComp.height},
        {"fps", copyComp.fps},
    });
  }

  if (name == "composition_delete") {
    int compIdx = -1;
    std::string err;
    if (!resolveCompArg("composition_index", "composition_id", compIdx, err)) {
      return makeToolErr(err);
    }
    if (proj.compositions.size() <= 1) {
      return makeToolErr("Cannot delete the last remaining composition in the project.");
    }
    const std::string delId = proj.compositions[static_cast<size_t>(compIdx)].id;
    const int refCount = iota::model::countCompositionReferences(proj, delId);
    if (!iota::model::deleteCompositionById(proj, delId)) {
      return makeToolErr("Failed to delete composition.");
    }
    target.commitEdit("MCP Delete Composition", false, true);
    return makeToolOk({
        {"deleted_index", compIdx},
        {"deleted_id", delId},
        {"cleared_references", refCount},
        {"composition_count", proj.compositions.size()},
    });
  }

  if (name == "composition_nest") {
    int srcIdx = -1;
    int dstIdx = -1;
    std::string err;
    if (!resolveCompArg("source_composition_index", "source_composition_id", srcIdx, err)) {
      return makeToolErr(err);
    }
    if (!resolveCompArg("target_composition_index", "target_composition_id", dstIdx, err)) {
      return makeToolErr(err);
    }
    if (iota::model::wouldCreateCompositionCycle(proj, dstIdx, srcIdx)) {
      return makeToolErr("Cannot nest composition: circular composition reference detected.");
    }
    const std::string srcId = proj.compositions[static_cast<size_t>(srcIdx)].id;
    const std::string srcName = proj.compositions[static_cast<size_t>(srcIdx)].displayName;
    auto& dstComp = proj.compositions[static_cast<size_t>(dstIdx)];

    auto el = iota::model::createDefaultElement(iota::model::ElementType::Image);
    iota::model::assignFreshElementId(proj, el);
    el.displayName = (args.contains("name") && args["name"].is_string() && !args["name"].get<std::string>().empty())
                         ? iota::core::sanitizeUtf8(args["name"].get<std::string>())
                         : srcName;
    el.props.setString("customImage", "comp:" + srcId, "img composition:0", "1_image");
    if (args.contains("blend_mode") && args["blend_mode"].is_string() && !args["blend_mode"].get<std::string>().empty()) {
      el.props.setString("blendMode", args["blend_mode"].get<std::string>(),
                         "_child Alpha PreMulAlpha Screen Add AddAlpha Multiply Overlay SoftLight HardLight ColorDodge Difference Exclusion Subtract Lighten Darken Opaque",
                         "0_general");
    }
    int insertIdx = args.value("insert_index", -1);
    if (insertIdx < 0 || insertIdx > static_cast<int>(dstComp.elements.size())) {
      insertIdx = static_cast<int>(dstComp.elements.size());
    }
    const int rid = el.runtimeId();
    const std::string elName = el.displayName;
    dstComp.elements.insert(dstComp.elements.begin() + insertIdx, std::move(el));
    target.commitEdit("MCP Nest Composition");
    return makeToolOk({
        {"target_composition_index", dstIdx},
        {"source_composition_index", srcIdx},
        {"source_composition_id", srcId},
        {"element_index", insertIdx},
        {"runtime_id", rid},
        {"name", elName},
        {"uri", "comp:" + srcId},
    });
  }

  auto resolveEffectStack = [&](int compIdx, int elemIdx, std::vector<iota::model::Element>*& outStack, std::string& outErr) -> bool {
    auto* comp = getCompositionOrErr(proj, compIdx, outErr);
    if (!comp) return false;
    if (elemIdx < 0) {
      outStack = &comp->effects;
      return true;
    }
    auto* el = getElementOrErr(proj, compIdx, elemIdx, outErr);
    if (!el) return false;
    outStack = &el->effects;
    return true;
  };

  if (name == "effect_add") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    const std::string fxTypeStr = args.value("effect_type", std::string{});
    const auto resolved = resolveElementTypeCI(fxTypeStr);
    if (!resolved) {
      return makeToolErr("Unknown effect_type '" + fxTypeStr + "'.");
    }
    const auto& allowedFx = iota::model::addableEffectTypes();
    if (std::find(allowedFx.begin(), allowedFx.end(), *resolved) == allowedFx.end()) {
      return makeToolErr("Element type '" + fxTypeStr + "' is not an inline effect type.");
    }
    std::vector<iota::model::Element>* fxStack = nullptr;
    std::string err;
    if (!resolveEffectStack(compIdx, elemIdx, fxStack, err)) return makeToolErr(err);

    auto fx = iota::model::createDefaultElement(*resolved);
    iota::model::assignFreshElementId(proj, fx);
    if (args.contains("name") && args["name"].is_string() && !args["name"].get<std::string>().empty()) {
      fx.displayName = iota::core::sanitizeUtf8(args["name"].get<std::string>());
    }
    if (*resolved == iota::model::ElementType::BlurEffect) {
      fx.props.setInt("sourceCompositionIndex", 0, 0, 16, "1_appearance");
    } else {
      fx.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
      if (fx.props.contains("targetImage")) {
        fx.props.setString("targetImage", "composition:0", "img composition:0", "1_appearance");
      }
      if (*resolved == iota::model::ElementType::MirrorEffect) {
        fx.props.setString("blendMode", "Opaque", "_child Alpha PreMulAlpha Screen Add AddAlpha Opaque", "1_appearance");
      }
    }
    int insertIdx = args.value("insert_index", -1);
    if (insertIdx < 0 || insertIdx > static_cast<int>(fxStack->size())) {
      insertIdx = static_cast<int>(fxStack->size());
    }
    const int rid = fx.runtimeId();
    const std::string fxName = fx.displayName;
    const std::string fxTypeName = fx.typeName;
    fxStack->insert(fxStack->begin() + insertIdx, std::move(fx));
    target.commitEdit("MCP Add Inline Effect: " + fxTypeName);
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"effect_index", insertIdx},
        {"runtime_id", rid},
        {"type", fxTypeName},
        {"name", fxName},
    });
  }

  if (name == "effect_remove") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    const int fxIdx = args.value("effect_index", -1);
    std::vector<iota::model::Element>* fxStack = nullptr;
    std::string err;
    if (!resolveEffectStack(compIdx, elemIdx, fxStack, err)) return makeToolErr(err);
    if (fxIdx < 0 || fxIdx >= static_cast<int>(fxStack->size())) {
      return makeToolErr("effect_index out of bounds.");
    }
    fxStack->erase(fxStack->begin() + fxIdx);
    target.commitEdit("MCP Remove Inline Effect");
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"removed_effect_index", fxIdx},
        {"remaining_effects", fxStack->size()},
    });
  }

  if (name == "effect_move") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    const int fromIdx = args.value("from_index", -1);
    const int toIdx = args.value("to_index", -1);
    std::vector<iota::model::Element>* fxStack = nullptr;
    std::string err;
    if (!resolveEffectStack(compIdx, elemIdx, fxStack, err)) return makeToolErr(err);
    const int n = static_cast<int>(fxStack->size());
    if (fromIdx < 0 || fromIdx >= n || toIdx < 0 || toIdx >= n) {
      return makeToolErr("from_index or to_index out of bounds.");
    }
    if (fromIdx != toIdx) {
      auto moved = std::move((*fxStack)[static_cast<size_t>(fromIdx)]);
      fxStack->erase(fxStack->begin() + fromIdx);
      fxStack->insert(fxStack->begin() + toIdx, std::move(moved));
    }
    target.commitEdit("MCP Reorder Inline Effect");
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"from_index", fromIdx},
        {"to_index", toIdx},
    });
  }

  if (name == "effect_get_properties") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    const int fxIdx = args.value("effect_index", -1);
    std::vector<iota::model::Element>* fxStack = nullptr;
    std::string err;
    if (!resolveEffectStack(compIdx, elemIdx, fxStack, err)) return makeToolErr(err);
    if (fxIdx < 0 || fxIdx >= static_cast<int>(fxStack->size())) {
      return makeToolErr("effect_index out of bounds.");
    }
    const auto& fx = (*fxStack)[static_cast<size_t>(fxIdx)];
    const bool includeDocs = args.value("include_docs", true);
    const bool includeHidden = args.value("include_hidden", false);
    nlohmann::json propsArr = nlohmann::json::array();
    nlohmann::json valuesObj = nlohmann::json::object();
    for (const auto& item : fx.props.items()) {
      nlohmann::json pj = serializePropertyEntryJson(fx.type, item.key, item.entry, includeDocs, includeHidden);
      if (!pj.is_null()) {
        if (pj.contains("value")) {
          valuesObj[item.key] = pj["value"];
        }
        propsArr.push_back(std::move(pj));
      }
    }
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"effect_index", fxIdx},
        {"runtime_id", fx.runtimeId()},
        {"type", fx.typeName},
        {"name", fx.displayName},
        {"properties", std::move(propsArr)},
        {"values", std::move(valuesObj)},
    });
  }

  if (name == "effect_set_properties") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    const int fxIdx = args.value("effect_index", -1);
    if (!args.contains("properties") || !args["properties"].is_object()) {
      return makeToolErr("effect_set_properties requires a 'properties' JSON object.");
    }
    std::vector<iota::model::Element>* fxStack = nullptr;
    std::string err;
    if (!resolveEffectStack(compIdx, elemIdx, fxStack, err)) return makeToolErr(err);
    if (fxIdx < 0 || fxIdx >= static_cast<int>(fxStack->size())) {
      return makeToolErr("effect_index out of bounds.");
    }
    auto& fx = (*fxStack)[static_cast<size_t>(fxIdx)];
    iota::model::PropertyBag stagedBag = fx.props;
    if (fx.type == iota::model::ElementType::CustomShader) {
      syncCustomShaderBagParams(proj, stagedBag);
    }
    std::vector<std::string> updatedKeys;
    for (auto it = args["properties"].begin(); it != args["properties"].end(); ++it) {
      iota::model::PropertyEntry* entry = nullptr;
      std::string leafKey;
      if (!resolveOrSeedProperty(stagedBag, fx.type, compIdx, it.key(), entry, leafKey, err)) {
        return makeToolErr(err);
      }
      if (!applyPropertyValue(fx.type, leafKey, *entry, it.value(), err)) {
        return makeToolErr(err);
      }
      if (fx.type == iota::model::ElementType::CustomShader &&
          (eqCI(leafKey, "shaderFragment") || eqCI(leafKey, "shaderVertex"))) {
        syncCustomShaderBagParams(proj, stagedBag);
      }
      updatedKeys.push_back(it.key());
    }
    fx.props = std::move(stagedBag);
    target.commitEdit("MCP Set Inline Effect Properties");
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"effect_index", fxIdx},
        {"updated_keys", updatedKeys},
    });
  }

  if (name == "layer_add") {
    const std::string typeStr = args.value("element_type", std::string{});
    const auto resolved = resolveElementTypeCI(typeStr);
    if (!resolved) {
      return makeToolErr("Unknown or non-addable element_type '" + typeStr + "'. Call docs_list_elements first.");
    }
    const int compIdx = args.value("composition_index", 0);
    std::string err;
    auto* comp = getCompositionOrErr(proj, compIdx, err);
    if (!comp) return makeToolErr(err);

    iota::model::Element el = iota::model::createDefaultElement(*resolved);
    if (args.contains("name") && args["name"].is_string() && !args["name"].get<std::string>().empty()) {
      el.displayName = iota::core::sanitizeUtf8(args["name"].get<std::string>());
    }
    iota::model::assignFreshElementId(proj, el);

    int insertIdx = args.value("insert_index", -1);
    if (insertIdx < 0 || insertIdx > static_cast<int>(comp->elements.size())) {
      insertIdx = static_cast<int>(comp->elements.size());
    }
    const int rid = el.runtimeId();
    const std::string elTypeName = el.typeName;
    const std::string elDispName = el.displayName;
    comp->elements.insert(comp->elements.begin() + insertIdx, std::move(el));

    target.commitEdit("MCP Add " + elTypeName);
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", insertIdx},
        {"runtime_id", rid},
        {"type", elTypeName},
        {"name", elDispName},
    });
  }

  if (name == "layer_remove") {
    const int compIdx = args.value("composition_index", -1);
    const int elemIdx = args.value("element_index", -1);
    std::string err;
    if (!getElementOrErr(proj, compIdx, elemIdx, err)) {
      return makeToolErr(err);
    }
    iota::model::deleteElements(proj, {{compIdx, elemIdx}});
    target.commitEdit("MCP Remove Layer");
    return makeToolOk({{"removed", true}, {"composition_index", compIdx}, {"element_index", elemIdx}});
  }

  if (name == "layer_rename") {
    const int compIdx = args.value("composition_index", -1);
    const int elemIdx = args.value("element_index", -1);
    const std::string newName = args.value("name", std::string{});
    if (newName.empty() || !iota::model::renameElement(proj, {compIdx, elemIdx}, newName)) {
      return makeToolErr("Failed to rename layer (invalid indices or empty name).");
    }
    target.commitEdit("MCP Rename Layer");
    return makeToolOk({{"composition_index", compIdx}, {"element_index", elemIdx}, {"name", newName}});
  }

  if (name == "layer_duplicate") {
    const int compIdx = args.value("composition_index", -1);
    const int elemIdx = args.value("element_index", -1);
    std::string err;
    if (!getElementOrErr(proj, compIdx, elemIdx, err)) {
      return makeToolErr(err);
    }
    const auto dup = iota::model::duplicateElements(proj, {{compIdx, elemIdx}});
    if (dup.empty()) {
      return makeToolErr("Failed to duplicate layer.");
    }
    target.commitEdit("MCP Duplicate Layer");
    return makeToolOk({
        {"composition_index", dup.front().compIdx},
        {"element_index", dup.front().elemIdx},
    });
  }

  if (name == "layer_move") {
    const int srcComp = args.value("src_composition_index", -1);
    const int srcElem = args.value("src_element_index", -1);
    const int dstComp = args.value("dst_composition_index", -1);
    const int dstInsert = args.value("dst_insert_index", -1);
    std::string err;
    if (!getElementOrErr(proj, srcComp, srcElem, err) || !getCompositionOrErr(proj, dstComp, err)) {
      return makeToolErr(err);
    }
    const auto moved = iota::model::moveElements(proj, {{srcComp, srcElem}}, dstComp, dstInsert);
    if (moved.empty()) {
      return makeToolErr("Failed to move layer.");
    }
    target.commitEdit("MCP Move Layer");
    return makeToolOk({
        {"composition_index", moved.front().compIdx},
        {"element_index", moved.front().elemIdx},
    });
  }

  if (name == "layer_set_visible") {
    const int compIdx = args.value("composition_index", -1);
    const int elemIdx = args.value("element_index", -1);
    if (!args.contains("visible") || !args["visible"].is_boolean()) {
      return makeToolErr("layer_set_visible requires boolean 'visible'.");
    }
    const bool vis = args["visible"].get<bool>();
    if (!iota::model::setElementsVisible(proj, {{compIdx, elemIdx}}, vis)) {
      return makeToolErr("Invalid layer indices for layer_set_visible.");
    }
    target.commitEdit(vis ? "MCP Show Layer" : "MCP Hide Layer");
    return makeToolOk({{"composition_index", compIdx}, {"element_index", elemIdx}, {"visible", vis}});
  }

  if (name == "layer_solo") {
    const int compIdx = args.value("composition_index", -1);
    std::string err;
    if (!getCompositionOrErr(proj, compIdx, err)) {
      return makeToolErr(err);
    }
    std::vector<int> indices;
    if (args.contains("element_indices") && args["element_indices"].is_array()) {
      for (const auto& idx : args["element_indices"]) {
        if (idx.is_number_integer()) indices.push_back(idx.get<int>());
      }
    }
    if (indices.empty() || !iota::model::soloElementsInComposition(proj, compIdx, indices)) {
      return makeToolErr("Failed to solo specified element_indices.");
    }
    target.commitEdit("MCP Solo Layer");
    return makeToolOk({{"composition_index", compIdx}, {"soloed_indices", indices}});
  }

  if (name == "layer_precompose") {
    const int compIdx = args.value("composition_index", -1);
    std::vector<int> indices;
    if (args.contains("element_indices") && args["element_indices"].is_array()) {
      for (const auto& idx : args["element_indices"]) {
        if (idx.is_number_integer()) indices.push_back(idx.get<int>());
      }
    }
    const std::string newName = args.value("name", std::string{});
    const auto res = iota::model::precomposeElements(proj, compIdx, indices, newName);
    if (res.newCompIdx < 0) {
      return makeToolErr("Failed to pre-compose selected element_indices.");
    }
    target.commitEdit("MCP Pre-Compose Layers");
    return makeToolOk({
        {"new_composition_index", res.newCompIdx},
        {"host_composition_index", res.hostLayerRef.compIdx},
        {"host_element_index", res.hostLayerRef.elemIdx},
    });
  }

  if (name == "layer_get_properties") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    const bool includeDocs = args.value("include_docs", true);
    const bool includeHidden = args.value("include_hidden", false);

    std::string err;
    auto* comp = getCompositionOrErr(proj, compIdx, err);
    if (!comp) return makeToolErr(err);

    iota::model::ElementType ownerType = iota::model::ElementType::Composition;
    std::string dispName = comp->displayName;
    const iota::model::PropertyBag* bag = &comp->props;
    if (elemIdx >= 0) {
      auto* el = getElementOrErr(proj, compIdx, elemIdx, err);
      if (!el) return makeToolErr(err);
      ownerType = el->type;
      dispName = el->displayName;
      bag = &el->props;
    }

    nlohmann::json propsArr = nlohmann::json::array();
    iota::model::Element tempElCopy;
    if (elemIdx >= 0 && iota::model::elementSupportsTimelineTrim(ownerType) && !bag->contains("opacity")) {
      tempElCopy.type = ownerType;
      tempElCopy.props = *bag;
      iota::model::ensureLayerOpacityProperty(tempElCopy);
      bag = &tempElCopy.props;
    }
    for (const auto& item : bag->items()) {
      nlohmann::json pj = serializePropertyEntryJson(ownerType, item.key, item.entry, includeDocs, includeHidden);
      if (!pj.is_null()) {
        propsArr.push_back(std::move(pj));
      }
    }
    nlohmann::json tracksArr = nlohmann::json::array();
    for (const auto& tr : proj.desktopTracks) {
      if (tr.compositionIndex == compIdx && tr.elementIndex == elemIdx) {
        tracksArr.push_back(serializeKeyframeTrackJson(tr));
      }
    }
    nlohmann::json result = {
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"type", ownerType == iota::model::ElementType::Composition ? "Composition"
                                                                   : std::string(iota::model::elementTypeToString(ownerType))},
        {"name", dispName},
        {"properties", std::move(propsArr)},
        {"keyframe_tracks", std::move(tracksArr)},
    };
    if (elemIdx >= 0 && ownerType == iota::model::ElementType::CustomShader) {
      nlohmann::json paramsArr = nlohmann::json::array();
      for (const auto& sp : extractCustomShaderParams(proj, *bag)) {
        paramsArr.push_back(serializeShaderParamSpecJson(sp));
      }
      result["shader_params"] = std::move(paramsArr);
    }
    return makeToolOk(result);
  }

  if (name == "layer_set_properties") {
    const int compIdx = args.value("composition_index", 0);
    const int elemIdx = args.value("element_index", -1);
    if (!args.contains("properties") || !args["properties"].is_object()) {
      return makeToolErr("layer_set_properties requires a 'properties' JSON object.");
    }
    std::string err;
    auto* comp = getCompositionOrErr(proj, compIdx, err);
    if (!comp) return makeToolErr(err);

    iota::model::ElementType ownerType = iota::model::ElementType::Composition;
    iota::model::PropertyBag* bag = &comp->props;
    if (elemIdx >= 0) {
      auto* el = getElementOrErr(proj, compIdx, elemIdx, err);
      if (!el) return makeToolErr(err);
      ownerType = el->type;
      bag = &el->props;
    }

    // Apply parent variant switches (and shader sources on CustomShader) before child/param keys
    std::vector<std::pair<std::string, const nlohmann::json*>> orderedProps;
    orderedProps.reserve(args["properties"].size());
    for (auto it = args["properties"].begin(); it != args["properties"].end(); ++it) {
      orderedProps.emplace_back(it.key(), &it.value());
    }
    auto dotDepth = [](std::string_view key) -> size_t {
      return static_cast<size_t>(std::count(key.begin(), key.end(), '.'));
    };
    auto isMeasureWhatSuffix = [](std::string_view key) -> bool {
      constexpr std::string_view kSuffix = ".measureWhat";
      return key.size() >= kSuffix.size() && eqCI(key.substr(key.size() - kSuffix.size()), kSuffix);
    };
    auto isShaderSourceKey = [](std::string_view key) -> bool {
      return eqCI(key, "shaderFragment") || eqCI(key, "shaderVertex");
    };
    std::stable_sort(orderedProps.begin(), orderedProps.end(), [&](const auto& a, const auto& b) {
      const bool sa = isShaderSourceKey(a.first);
      const bool sb = isShaderSourceKey(b.first);
      if (sa != sb) return sa && !sb;
      const size_t da = dotDepth(a.first);
      const size_t db = dotDepth(b.first);
      if (da != db) return da < db;
      return isMeasureWhatSuffix(a.first) && !isMeasureWhatSuffix(b.first);
    });

    // Apply onto a temporary clone first so an error leaves the project atomically untouched
    iota::model::PropertyBag stagedBag = *bag;
    if (ownerType == iota::model::ElementType::CustomShader) {
      syncCustomShaderBagParams(proj, stagedBag);
    }
    std::vector<std::string> updatedKeys;
    bool mayInvalidateAssets = false;
    for (const auto& [propKey, propVal] : orderedProps) {
      iota::model::PropertyEntry* entry = nullptr;
      std::string leafKey;
      if (!resolveOrSeedProperty(stagedBag, ownerType, compIdx, propKey, entry, leafKey, err)) {
        return makeToolErr(err);
      }
      if (!applyPropertyValue(ownerType, leafKey, *entry, *propVal, err)) {
        return makeToolErr(err);
      }
      if (ownerType == iota::model::ElementType::CustomShader &&
          (eqCI(leafKey, "shaderFragment") || eqCI(leafKey, "shaderVertex"))) {
        syncCustomShaderBagParams(proj, stagedBag);
      }
      if (leafKey == "customImage" || leafKey == "TargetImage" || leafKey == "targetImage" ||
          leafKey == "TargetImage1" || leafKey == "TargetImage2" || leafKey == "TargetImage3" ||
          leafKey == "MaskImage") {
        if (propVal->is_string()) {
          const int refCompIdx = iota::model::resolveCompositionRefIndex(proj, propVal->get<std::string>());
          if (refCompIdx >= 0 && iota::model::wouldCreateCompositionCycle(proj, compIdx, refCompIdx)) {
            return makeToolErr("Setting '" + leafKey + "' to '" + propVal->get<std::string>() +
                               "' would create a circular composition reference.");
          }
        }
        mayInvalidateAssets = true;
      } else if (leafKey == "typeFace" || leafKey == "emitterLayer" || leafKey == "videoPath") {
        mayInvalidateAssets = true;
      }
      updatedKeys.push_back(propKey);
    }

    *bag = std::move(stagedBag);
    const std::string undoLabel = args.value("undo_label", std::string("MCP Edit Properties"));
    target.commitEdit(undoLabel, mayInvalidateAssets, false);
    return makeToolOk({
        {"updated", true},
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"updated_keys", std::move(updatedKeys)},
    });
  }

  if (name == "layer_set_keyframe") {
    const int compIdx = args.value("composition_index", -1);
    const int elemIdx = args.value("element_index", -1);
    const std::string propPath = args.value("property_path", std::string{});
    if (propPath.empty()) {
      return makeToolErr("layer_set_keyframe requires a non-empty 'property_path'.");
    }

    std::string err;
    auto* comp = getCompositionOrErr(proj, compIdx, err);
    if (!comp) return makeToolErr(err);

    iota::model::ElementType ownerType = iota::model::ElementType::Composition;
    iota::model::PropertyBag* bag = &comp->props;
    if (elemIdx >= 0) {
      auto* el = getElementOrErr(proj, compIdx, elemIdx, err);
      if (!el) return makeToolErr(err);
      ownerType = el->type;
      bag = &el->props;
      if (ownerType == iota::model::ElementType::CustomShader && !bag->contains(propPath)) {
        syncCustomShaderBagParams(proj, *bag);
      }
    } else if (elemIdx != -1) {
      return makeToolErr("element_index must be -1 (composition) or >= 0 (layer).");
    }

    // Resolve (or seed) the target property / parent so typos fail clearly and valueType is inferred accurately.
    std::string validatePath = propPath;
    if (const size_t dot = propPath.find('.'); dot != std::string::npos) {
      const std::string suffix = propPath.substr(dot + 1);
      if (eqCI(suffix, "x") || eqCI(suffix, "y")) {
        validatePath = propPath.substr(0, dot);
      }
    }
    iota::model::PropertyEntry* dummyEntry = nullptr;
    std::string dummyLeaf;
    if (!resolveOrSeedProperty(*bag, ownerType, compIdx, validatePath, dummyEntry, dummyLeaf, err)) {
      return makeToolErr(err);
    }

    const auto valType = iota::model::inferKeyframeValueType(*bag, propPath);
    std::vector<iota::model::Keyframe> stagedKeyframes;
    if (args.contains("keyframes")) {
      if (!args["keyframes"].is_array() || args["keyframes"].empty()) {
        return makeToolErr("'keyframes' must be a non-empty array of {time_sec, value, easing?, bezier?} objects.");
      }
      for (const auto& item : args["keyframes"]) {
        iota::model::Keyframe kf;
        if (!parseKeyframeEntryJson(item, valType, kf, err)) {
          return makeToolErr(err);
        }
        stagedKeyframes.push_back(std::move(kf));
      }
    } else {
      iota::model::Keyframe kf;
      if (!parseKeyframeEntryJson(args, valType, kf, err)) {
        return makeToolErr(err);
      }
      stagedKeyframes.push_back(std::move(kf));
    }

    for (const auto& kf : stagedKeyframes) {
      iota::model::upsertKeyframe(proj.desktopTracks, compIdx, elemIdx, propPath, valType, kf);
    }
    if (auto* mutTrack = iota::model::findKeyframeTrackMut(proj.desktopTracks, compIdx, elemIdx, propPath)) {
      iota::model::recomputeAutoTangents(*mutTrack);
    }
    const auto* track = iota::model::findKeyframeTrack(proj.desktopTracks, compIdx, elemIdx, propPath);
    target.commitEdit("MCP Set Keyframe");
    return makeToolOk({
        {"composition_index", compIdx},
        {"element_index", elemIdx},
        {"property_path", propPath},
        {"value_type", std::string(iota::model::keyframeValueTypeToString(valType))},
        {"keyframe_count", track ? track->keyframes.size() : 0u},
    });
  }

  if (name == "layer_clear_keyframes") {
    const int compIdx = args.value("composition_index", -1);
    const int elemIdx = args.value("element_index", -1);
    const std::string propPath = args.value("property_path", std::string{});

    std::string err;
    if (!getCompositionOrErr(proj, compIdx, err)) {
      return makeToolErr(err);
    }
    if (elemIdx >= 0) {
      if (!getElementOrErr(proj, compIdx, elemIdx, err)) {
        return makeToolErr(err);
      }
    } else if (elemIdx != -1) {
      return makeToolErr("element_index must be -1 (composition) or >= 0 (layer).");
    }

    size_t removedCount = 0;
    if (args.contains("time_sec") && !args["time_sec"].is_null()) {
      if (!args["time_sec"].is_number() || !std::isfinite(args["time_sec"].get<double>()) || propPath.empty()) {
        return makeToolErr("Removing a single keyframe requires numeric 'time_sec' and non-empty 'property_path'.");
      }
      const double timeSec = args["time_sec"].get<double>();
      const double tol = std::max(1e-4, args.value("tolerance_sec", 0.02));
      if (iota::model::removeKeyframeAtTime(proj.desktopTracks, compIdx, elemIdx, propPath, timeSec, tol)) {
        removedCount = 1;
      }
    } else {
      const size_t before = proj.desktopTracks.size();
      proj.desktopTracks.erase(
          std::remove_if(proj.desktopTracks.begin(), proj.desktopTracks.end(),
                         [&](const iota::model::KeyframeTrack& t) {
                           if (t.compositionIndex != compIdx || t.elementIndex != elemIdx) {
                             return false;
                           }
                           return propPath.empty() || eqCI(t.propertyPath, propPath);
                         }),
          proj.desktopTracks.end());
      removedCount = before - proj.desktopTracks.size();
    }

    if (removedCount > 0) {
      target.commitEdit("MCP Clear Keyframes");
    }
    return makeToolOk({
        {"cleared", removedCount > 0},
        {"removed_count", removedCount},
    });
  }

  if (name == "docs_list_elements") {
    return makeToolOk({{"elements", buildAllDocsJson("iota://docs/elements")}});
  }

  if (name == "docs_get_element_schema") {
    const std::string typeStr = args.value("element_type", std::string{});
    const auto resolved = resolveElementOrCompTypeCI(typeStr);
    if (!resolved) {
      return makeToolErr("Unknown element_type '" + typeStr + "'.");
    }
    return makeToolOk(buildElementSchemaJson(*resolved));
  }

  if (name == "docs_search") {
    const std::string query = args.value("query", std::string{});
    if (query.empty()) {
      return makeToolErr("docs_search requires non-empty 'query'.");
    }

    nlohmann::json elemHits = nlohmann::json::array();
    nlohmann::json propHits = nlohmann::json::array();
    for (const auto& ed : iota::model::allElementDocs()) {
      const std::string typeName =
          (ed.type == iota::model::ElementType::Composition)
              ? "Composition"
              : std::string(iota::model::elementTypeToString(ed.type));
      if (containsCI(ed.displayName, query) || containsCI(ed.category, query) ||
          containsCI(ed.overview, query) || containsCI(ed.tips, query)) {
        elemHits.push_back({{"type", typeName}, {"display_name", ed.displayName}, {"category", ed.category}});
      }
      const iota::model::PropertyBag bag =
          (ed.type == iota::model::ElementType::Composition)
              ? iota::model::createDefaultComposition(0).props
              : iota::model::createDefaultElement(ed.type).props;
      for (const auto& item : bag.items()) {
        const auto* pdoc = iota::model::findPropertyDoc(ed.type, item.key);
        const std::string dname = iota::model::formatPropertyDisplayName(ed.type, item.key);
        const bool match = containsCI(item.key, query) || containsCI(dname, query) ||
                           (pdoc && (containsCI(pdoc->summary, query) || containsCI(pdoc->usage, query)));
        if (match && propHits.size() < 80) {
          propHits.push_back({
              {"element_type", typeName},
              {"key", item.key},
              {"display_name", dname},
              {"summary", pdoc ? std::string(pdoc->summary) : ""},
              {"usage", pdoc ? std::string(pdoc->usage) : ""},
          });
        }
      }
    }

    nlohmann::json mvarHits = nlohmann::json::array();
    for (const auto& m : iota::model::allMVarModeDocs()) {
      if (containsCI(m.mode, query) || containsCI(m.displayName, query) || containsCI(m.summary, query)) {
        mvarHits.push_back({{"mode", m.mode}, {"display_name", m.displayName}, {"summary", m.summary}});
      }
    }

    nlohmann::json tokenHits = nlohmann::json::array();
    for (const auto& tk : iota::model::allTextTokenDocs()) {
      if (containsCI(tk.token, query) || containsCI(tk.summary, query)) {
        tokenHits.push_back({{"token", tk.token}, {"summary", tk.summary}});
      }
    }

    return makeToolOk({
        {"query", query},
        {"elements", std::move(elemHits)},
        {"properties", std::move(propHits)},
        {"mvar_modes", std::move(mvarHits)},
        {"text_tokens", std::move(tokenHits)},
    });
  }

  if (name == "audio_load") {
    if (args.contains("file_path") && args["file_path"].is_string() &&
        !args["file_path"].get<std::string>().empty()) {
      const auto p = iota::core::pathFromUtf8(args["file_path"].get<std::string>());
      std::string err;
      if (!target.audio().loadFile(p, &err)) {
        return makeToolErr(err.empty() ? ("Failed to load audio: " + iota::core::pathToUtf8(p)) : err);
      }
      target.audio().pause();
      proj.metadata.audioPath = iota::core::pathToUtf8(p);
      return makeToolOk({
          {"loaded", true},
          {"source", "file"},
          {"path", proj.metadata.audioPath},
          {"duration_sec", target.audio().durationSeconds()},
          {"sample_rate", target.audio().sampleRate()},
          {"title", target.audio().currentTitle()},
          {"artist", target.audio().currentArtist()},
      });
    }

    const float freq = std::clamp(args.value("synthetic_freq_hz", 110.0f), 20.0f, 12000.0f);
    const double dur = std::clamp(args.value("synthetic_duration_sec", 6.0), 0.5, 120.0);
    std::string err;
    if (!target.audio().loadTrack(
            iota::audio::createSyntheticSineTrack(freq, dur, 44100, 0.5f, "MCP Synthetic Tone"),
            &err)) {
      return makeToolErr(err.empty() ? "Failed loading synthetic audio tone." : err);
    }
    target.audio().pause();
    return makeToolOk({
        {"loaded", true},
        {"source", "synthetic_tone"},
        {"freq_hz", freq},
        {"duration_sec", target.audio().durationSeconds()},
    });
  }

  if (name == "render_preview_frame") {
    const int w = std::clamp(args.value("width", target.previewWidth()), 64, 4096);
    const int h = std::clamp(args.value("height", target.previewHeight()), 64, 4096);
    const double tSec = std::max(0.0, args.value("time_sec", 0.5));
    const int preRoll = std::clamp(args.value("pre_roll_frames", 15), 0, 120);
    const bool fxaa = args.value("fxaa", true);
    const bool returnImage = args.value("return_image", true);
    const std::string savePngPath = args.value("save_png_path", std::string{});
    std::string targetCompId = args.value("target_composition_id", std::string{});
    if (targetCompId.empty() && args.contains("composition_index") && args["composition_index"].is_number_integer()) {
      const int ci = args["composition_index"].get<int>();
      if (ci < 0 || ci >= static_cast<int>(proj.compositions.size())) {
        return makeToolErr("render_preview_frame: composition_index out of bounds.");
      }
      targetCompId = proj.compositions[static_cast<size_t>(ci)].id;
    } else if (!targetCompId.empty() && iota::model::findCompositionIndexById(proj, targetCompId) < 0) {
      return makeToolErr("render_preview_frame: unknown target_composition_id: " + targetCompId);
    }

    std::vector<uint8_t> pngBytes;
    iota::engine::RenderFrameStats stats;
    std::string err;
    if (!target.renderPreviewPng(w, h, tSec, preRoll, fxaa, pngBytes, stats, &err, targetCompId)) {
      return makeToolErr(err.empty() ? "Failed to render preview frame." : err);
    }

    if (!savePngPath.empty()) {
      const auto outPath = iota::core::pathFromUtf8(savePngPath);
      if (outPath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(outPath.parent_path(), ec);
      }
      std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
      if (!ofs || !ofs.write(reinterpret_cast<const char*>(pngBytes.data()),
                             static_cast<std::streamsize>(pngBytes.size()))) {
        return makeToolErr("Rendered frame successfully, but failed writing PNG to: " + savePngPath);
      }
    }

    const nlohmann::json summary = {
        {"width", w},
        {"height", h},
        {"time_sec", tSec},
        {"png_bytes", pngBytes.size()},
        {"saved_png_path", savePngPath},
        {"draw_calls", stats.drawCalls},
        {"compositions_rendered", stats.compositionsRendered},
        {"beat", stats.beat},
        {"peak_bar_index", stats.peakBarIndex},
        {"sound_keys", stats.soundKeysOutputs},
        {"active_particles", stats.activeParticles},
        {"hdr_active", stats.hdrPipelineActive},
        {"bloom_active", stats.bloomActive},
        {"last_error", stats.lastError},
    };

    nlohmann::json content = nlohmann::json::array({
        {{"type", "text"},
         {"text", summary.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)}},
    });
    if (returnImage) {
      content.push_back({
          {"type", "image"},
          {"data", base64Encode(pngBytes)},
          {"mimeType", "image/png"},
      });
    }
    return {{"content", std::move(content)}, {"isError", false}};
  }

  if (name == "export_list_encoders") {
    const auto caps = iota::export_video::probeHardwareEncodersSync();
    return makeToolOk({
        {"ffmpeg_available", caps.ffmpegAvailable},
        {"has_any_hardware", caps.hasAnyHardware()},
        {"summary", caps.summaryText()},
        {"encoders",
         {
             {"cpu_h264", caps.cpuH264},
             {"cpu_h265", caps.cpuH265},
             {"cpu_av1", caps.cpuAv1},
             {"nvenc_h264", caps.nvencH264},
             {"nvenc_h265", caps.nvencH265},
             {"nvenc_av1", caps.nvencAv1},
             {"vaapi_h264", caps.vaapiH264},
             {"vaapi_h265", caps.vaapiH265},
             {"vaapi_av1", caps.vaapiAv1},
             {"amf_h264", caps.amfH264},
             {"amf_h265", caps.amfH265},
             {"amf_av1", caps.amfAv1},
             {"qsv_h264", caps.qsvH264},
             {"qsv_h265", caps.qsvH265},
             {"qsv_av1", caps.qsvAv1},
         }},
    });
  }

  if (name == "export_video") {
    if (!args.contains("output_path") || !args["output_path"].is_string() ||
        args["output_path"].get<std::string>().empty()) {
      return makeToolErr("export_video requires a non-empty 'output_path'.");
    }

    iota::export_video::ExportSettings cfg;
    cfg.outputPath = iota::core::pathFromUtf8(args["output_path"].get<std::string>());
    if (isVizExtension(cfg.outputPath)) {
      return makeToolErr("output_path for export_video must be a video container such as .mp4, not .viz.");
    }
    cfg.width = std::clamp(args.value("width", target.previewWidth()), 64, 7680);
    cfg.height = std::clamp(args.value("height", target.previewHeight()), 64, 7680);
    cfg.fps = std::clamp(args.value("fps", target.targetFps()), 1, 120);
    cfg.videoBitrateKbps = std::clamp(args.value("bitrate_kbps", 12000), 500, 100000);
    cfg.fallbackToCpuOnError = args.value("fallback_to_cpu", true);
    cfg.startSec = std::max(0.0, args.value("start_sec", 0.0));
    cfg.endSec = std::max(0.0, args.value("end_sec", 0.0));
    cfg.preRollFrames = std::clamp(args.value("pre_roll_frames", 30), 0, 240);
    cfg.fxaa = args.value("fxaa", true);
    if (args.contains("target_composition_id") && args["target_composition_id"].is_string() &&
        !args["target_composition_id"].get<std::string>().empty()) {
      const std::string cid = args["target_composition_id"].get<std::string>();
      if (iota::model::findCompositionIndexById(proj, cid) < 0) {
        return makeToolErr("export_video: unknown target_composition_id: " + cid);
      }
      cfg.targetCompositionId = cid;
    } else if (args.contains("composition_index") && args["composition_index"].is_number_integer()) {
      const int ci = args["composition_index"].get<int>();
      if (ci < 0 || ci >= static_cast<int>(proj.compositions.size())) {
        return makeToolErr("export_video: composition_index out of bounds.");
      }
      cfg.targetCompositionId = proj.compositions[static_cast<size_t>(ci)].id;
    }

    const std::string codecStr = args.value("codec", std::string("h264"));
    if (eqCI(codecStr, "av1")) {
      cfg.codec = iota::export_video::VideoCodec::AV1;
    } else if (eqCI(codecStr, "h265") || eqCI(codecStr, "hevc")) {
      cfg.codec = iota::export_video::VideoCodec::H265;
    } else if (eqCI(codecStr, "h264") || eqCI(codecStr, "avc")) {
      cfg.codec = iota::export_video::VideoCodec::H264;
    } else {
      return makeToolErr("Invalid codec '" + codecStr + "'. Use 'h264', 'h265', or 'av1'.");
    }

    const std::string backendStr = args.value("encoder_backend", std::string("auto"));
    if (eqCI(backendStr, "auto")) {
      cfg.encoderBackend = iota::export_video::VideoEncoderBackend::Auto;
    } else if (eqCI(backendStr, "nvenc") || eqCI(backendStr, "nvidia")) {
      cfg.encoderBackend = iota::export_video::VideoEncoderBackend::NvidiaNvenc;
    } else if (eqCI(backendStr, "vaapi") || eqCI(backendStr, "linux_vaapi")) {
      cfg.encoderBackend = iota::export_video::VideoEncoderBackend::LinuxVaApi;
    } else if (eqCI(backendStr, "amf") || eqCI(backendStr, "amd")) {
      cfg.encoderBackend = iota::export_video::VideoEncoderBackend::AmdAmf;
    } else if (eqCI(backendStr, "qsv") || eqCI(backendStr, "intel")) {
      cfg.encoderBackend = iota::export_video::VideoEncoderBackend::IntelQsv;
    } else if (eqCI(backendStr, "cpu") || eqCI(backendStr, "software") || eqCI(backendStr, "x264") || eqCI(backendStr, "x265")) {
      cfg.encoderBackend = iota::export_video::VideoEncoderBackend::CpuSoftware;
    } else {
      return makeToolErr("Invalid encoder_backend '" + backendStr + "'. Use auto, nvenc, vaapi, amf, qsv, or cpu.");
    }

    const std::string presetStr = args.value("encoder_preset", std::string("balanced"));
    if (eqCI(presetStr, "fast")) {
      cfg.encoderPreset = iota::export_video::EncoderPreset::Fast;
    } else if (eqCI(presetStr, "balanced")) {
      cfg.encoderPreset = iota::export_video::EncoderPreset::Balanced;
    } else if (eqCI(presetStr, "quality")) {
      cfg.encoderPreset = iota::export_video::EncoderPreset::Quality;
    } else {
      return makeToolErr("Invalid encoder_preset '" + presetStr + "'. Use fast, balanced, or quality.");
    }

    std::string err;
    std::string encUsed;
    bool usedFallback = false;
    std::string fallbackNotice;
    if (!target.exportVideo(cfg, &err, &encUsed, &usedFallback, &fallbackNotice)) {
      return makeToolErr(err.empty() ? "Video export failed." : err);
    }

    std::error_code ec;
    const uint64_t outBytes = std::filesystem::exists(cfg.outputPath, ec)
                                  ? std::filesystem::file_size(cfg.outputPath, ec)
                                  : 0;
    return makeToolOk({
        {"exported", true},
        {"output_path", iota::core::pathToUtf8(cfg.outputPath)},
        {"bytes", outBytes},
        {"encoder_used", encUsed},
        {"used_cpu_fallback", usedFallback},
        {"fallback_notice", fallbackNotice},
    });
  }

  if (name == "studio_status") {
    const auto curPath = target.currentProjectPath();
    return makeToolOk({
        {"mode", target.isLiveStudio() ? "live_studio" : "headless"},
        {"live_bridge_connected", target.isLiveStudio()},
        {"requests_handled", liveRequestsHandled},
        {"current_project_path", iota::core::pathToUtf8(curPath)},
        {"is_mcp_working_copy", isMcpWorkingCopyPath(curPath)},
        {"preview_width", target.previewWidth()},
        {"preview_height", target.previewHeight()},
        {"target_fps", target.targetFps()},
        {"can_undo", target.canUndo()},
        {"can_redo", target.canRedo()},
        {"audio_loaded", target.audio().hasTrack()},
        {"audio_playing", target.audio().isPlaying()},
        {"audio_time_sec", target.audio().currentTimeSeconds()},
        {"audio_duration_sec", target.audio().durationSeconds()},
        {"audio_title", target.audio().currentTitle()},
        {"audio_path", target.audio().currentFilePath()},
        {"composition_count", proj.compositions.size()},
        {"local_asset_count", proj.localAssets.size()},
    });
  }

  if (name == "studio_playback") {
    const std::string action = args.value("action", std::string{});
    std::optional<double> seekSec;
    if (args.contains("seek_sec") && args["seek_sec"].is_number()) {
      seekSec = args["seek_sec"].get<double>();
    }
    std::string err;
    if (!target.controlPlayback(action, seekSec, &err)) {
      return makeToolErr(err);
    }
    return makeToolOk({
        {"playing", target.audio().isPlaying()},
        {"time_sec", target.audio().currentTimeSeconds()},
        {"duration_sec", target.audio().durationSeconds()},
    });
  }

  if (name == "studio_undo") {
    std::string label;
    if (!target.undo(&label)) {
      return makeToolErr("Nothing to undo.");
    }
    return makeToolOk({{"undone", true}, {"label", label}, {"can_undo", target.canUndo()}, {"can_redo", target.canRedo()}});
  }

  if (name == "studio_redo") {
    std::string label;
    if (!target.redo(&label)) {
      return makeToolErr("Nothing to redo.");
    }
    return makeToolOk({{"redone", true}, {"label", label}, {"can_undo", target.canUndo()}, {"can_redo", target.canRedo()}});
  }

  outFound = false;
  return nullptr;
}

}  // namespace iota::mcp::detail
