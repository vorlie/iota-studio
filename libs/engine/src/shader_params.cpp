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

#include "iota/engine/shader_params.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace iota::engine {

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

std::string_view trimSv(std::string_view sv) noexcept {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
    sv.remove_suffix(1);
  }
  return sv;
}

bool parseFloatToken(std::string_view tok, float& out) noexcept {
  if (tok.empty()) return false;
  std::string tmp(tok);
  char* endPtr = nullptr;
  const float val = std::strtof(tmp.c_str(), &endPtr);
  if (endPtr != tmp.c_str() + tmp.size() || !std::isfinite(val)) {
    return false;
  }
  out = val;
  return true;
}

bool parseHexColorToken(std::string_view tok, float out[4]) noexcept {
  if (tok.empty() || tok.front() != '#') return false;
  const std::string_view hex = tok.substr(1);
  if (hex.size() != 6 && hex.size() != 8) return false;

  auto hexByte = [&](size_t off, uint8_t& val) noexcept -> bool {
    unsigned int v = 0;
    const auto [ptr, ec] = std::from_chars(hex.data() + off, hex.data() + off + 2, v, 16);
    if (ec != std::errc{} || ptr != hex.data() + off + 2 || v > 255u) return false;
    val = static_cast<uint8_t>(v);
    return true;
  };
  uint8_t r = 255, g = 255, b = 255, a = 255;
  if (!hexByte(0, r) || !hexByte(2, g) || !hexByte(4, b)) return false;
  if (hex.size() == 8 && !hexByte(6, a)) return false;
  out[0] = static_cast<float>(r) / 255.0f;
  out[1] = static_cast<float>(g) / 255.0f;
  out[2] = static_cast<float>(b) / 255.0f;
  out[3] = static_cast<float>(a) / 255.0f;
  return true;
}

bool parseBoolToken(std::string_view tok, bool& out) noexcept {
  if (eqCI(tok, "true") || tok == "1") {
    out = true;
    return true;
  }
  if (eqCI(tok, "false") || tok == "0") {
    out = false;
    return true;
  }
  return false;
}

void tokenizeParamLine(std::string_view line,
                       std::vector<std::string_view>& tokens,
                       std::string& outQuotedLabel) {
  tokens.clear();
  outQuotedLabel.clear();

  size_t i = 0;
  const size_t n = line.size();
  while (i < n) {
    while (i < n && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
    if (i >= n) break;
    if (line[i] == '"') {
      ++i;
      const size_t start = i;
      while (i < n && line[i] != '"') ++i;
      outQuotedLabel = std::string(line.substr(start, i - start));
      if (i < n && line[i] == '"') ++i;
      break;
    }
    const size_t start = i;
    while (i < n && !std::isspace(static_cast<unsigned char>(line[i])) && line[i] != '"') ++i;
    tokens.push_back(line.substr(start, i - start));
  }
}

}  // namespace

std::vector<ShaderParamSpec> parseShaderParamAnnotations(std::string_view glslSource) {
  std::vector<ShaderParamSpec> out;
  std::vector<std::string_view> tokens;
  std::string label;

  size_t pos = 0;
  while (pos < glslSource.size()) {
    size_t nl = glslSource.find('\n', pos);
    if (nl == std::string_view::npos) nl = glslSource.size();
    std::string_view line = trimSv(glslSource.substr(pos, nl - pos));
    pos = (nl < glslSource.size()) ? (nl + 1) : nl;

    if (line.size() < 2 || line[0] != '/' || line[1] != '/') continue;
    line = trimSv(line.substr(2));
    if (line.size() < 6 || !eqCI(line.substr(0, 6), "@param")) continue;
    if (line.size() > 6 && !std::isspace(static_cast<unsigned char>(line[6]))) continue;
    line = trimSv(line.substr(6));

    tokenizeParamLine(line, tokens, label);
    if (tokens.size() < 2) continue;

    ShaderParamSpec spec;
    spec.name = std::string(tokens[0]);
    spec.label = label.empty() ? spec.name : label;
    const std::string_view kind = tokens[1];

    bool alreadyExists = false;
    for (const auto& existing : out) {
      if (existing.name == spec.name) {
        alreadyExists = true;
        break;
      }
    }
    if (alreadyExists) continue;

    if (eqCI(kind, "float")) {
      spec.type = ShaderParamType::Float;
      if (tokens.size() >= 3) parseFloatToken(tokens[2], spec.defVal[0]);
      if (tokens.size() >= 5 &&
          parseFloatToken(tokens[3], spec.minVal) &&
          parseFloatToken(tokens[4], spec.maxVal)) {
        spec.hasBounds = true;
      } else {
        spec.minVal = 0.0f;
        spec.maxVal = std::max(1.0f, std::abs(spec.defVal[0]) * 2.0f);
      }
      out.push_back(std::move(spec));
    } else if (eqCI(kind, "vec2")) {
      spec.type = ShaderParamType::Vec2;
      if (tokens.size() >= 4) {
        parseFloatToken(tokens[2], spec.defVal[0]);
        parseFloatToken(tokens[3], spec.defVal[1]);
      }
      if (tokens.size() >= 6 &&
          parseFloatToken(tokens[4], spec.minVal) &&
          parseFloatToken(tokens[5], spec.maxVal)) {
        spec.hasBounds = true;
      }
      out.push_back(std::move(spec));
    } else if (eqCI(kind, "color") || eqCI(kind, "vec4")) {
      spec.type = ShaderParamType::Color;
      spec.defVal[0] = 1.0f;
      spec.defVal[1] = 1.0f;
      spec.defVal[2] = 1.0f;
      spec.defVal[3] = 1.0f;
      if (tokens.size() >= 3 && !parseHexColorToken(tokens[2], spec.defVal)) {
        float c0 = 1.0f, c1 = 1.0f, c2 = 1.0f, c3 = 1.0f;
        if (tokens.size() >= 5 &&
            parseFloatToken(tokens[2], c0) &&
            parseFloatToken(tokens[3], c1) &&
            parseFloatToken(tokens[4], c2)) {
          if (tokens.size() >= 6) parseFloatToken(tokens[5], c3);
          const float norm = (c0 > 1.0f || c1 > 1.0f || c2 > 1.0f || c3 > 1.0f) ? (1.0f / 255.0f) : 1.0f;
          spec.defVal[0] = std::clamp(c0 * norm, 0.0f, 1.0f);
          spec.defVal[1] = std::clamp(c1 * norm, 0.0f, 1.0f);
          spec.defVal[2] = std::clamp(c2 * norm, 0.0f, 1.0f);
          spec.defVal[3] = std::clamp(c3 * norm, 0.0f, 1.0f);
        }
      }
      out.push_back(std::move(spec));
    } else if (eqCI(kind, "int")) {
      spec.type = ShaderParamType::Int;
      if (tokens.size() >= 3) {
        float f = 0.0f;
        if (parseFloatToken(tokens[2], f)) spec.defVal[0] = std::round(f);
      }
      if (tokens.size() >= 5 &&
          parseFloatToken(tokens[3], spec.minVal) &&
          parseFloatToken(tokens[4], spec.maxVal)) {
        spec.hasBounds = true;
      } else {
        spec.minVal = 0.0f;
        spec.maxVal = 100.0f;
      }
      out.push_back(std::move(spec));
    } else if (eqCI(kind, "bool")) {
      spec.type = ShaderParamType::Bool;
      bool b = false;
      if (tokens.size() >= 3) parseBoolToken(tokens[2], b);
      spec.defVal[0] = b ? 1.0f : 0.0f;
      out.push_back(std::move(spec));
    }
  }
  return out;
}

bool syncShaderParamsToElementProps(iota::model::Element& el,
                                     const std::vector<ShaderParamSpec>& params) {
  bool modified = false;
  for (const auto& sp : params) {
    if (el.props.contains(sp.name)) {
      auto* existing = el.props.find(sp.name);
      if (existing && !sp.label.empty() && (!existing->hint || existing->hint->empty())) {
        existing->hint = sp.label;
      }
      continue;
    }

    switch (sp.type) {
      case ShaderParamType::Float: {
        el.props.setFloat(sp.name, sp.defVal[0], sp.minVal, sp.maxVal, "2_shaderParams");
        if (!sp.hasBounds) {
          if (auto* e = el.props.find(sp.name)) {
            e->typeTag = "f";
          }
        }
        break;
      }
      case ShaderParamType::Vec2: {
        el.props.setVec2(sp.name,
                         {sp.defVal[0], sp.defVal[1]},
                         sp.hasBounds ? sp.minVal : -1.0f,
                         sp.hasBounds ? sp.maxVal : 1.0f,
                         "2_shaderParams");
        if (!sp.hasBounds) {
          if (auto* e = el.props.find(sp.name)) {
            e->typeTag = "f2";
          }
        }
        break;
      }
      case ShaderParamType::Color: {
        auto toU8 = [](float x) noexcept -> uint8_t {
          return static_cast<uint8_t>(std::clamp(std::lround(x * 255.0f), 0l, 255l));
        };
        const iota::core::ColorRgba rgba{
            toU8(sp.defVal[0]), toU8(sp.defVal[1]), toU8(sp.defVal[2]), toU8(sp.defVal[3])};
        el.props.setColorArgb(sp.name, rgba, "crgba", "2_shaderParams");
        break;
      }
      case ShaderParamType::Int: {
        const int defI = static_cast<int>(std::llround(sp.defVal[0]));
        const int minI = static_cast<int>(std::llround(sp.minVal));
        const int maxI = static_cast<int>(std::llround(sp.maxVal));
        el.props.setInt(sp.name, defI, minI, maxI, "2_shaderParams", "i");
        if (!sp.hasBounds) {
          if (auto* e = el.props.find(sp.name)) {
            e->typeTag = "i";
          }
        }
        break;
      }
      case ShaderParamType::Bool: {
        el.props.setBool(sp.name, sp.defVal[0] >= 0.5f, "2_shaderParams", "b");
        break;
      }
    }
    if (auto* e = el.props.find(sp.name)) {
      if (!sp.label.empty() && sp.label != sp.name) {
        e->hint = sp.label;
      }
    }
    modified = true;
  }
  return modified;
}

}  // namespace iota::engine
