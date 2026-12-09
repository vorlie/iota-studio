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

#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "iota/model/keyframes.hpp"
#include "iota/model/property.hpp"

namespace iota::model {

// Complete 14 element types from MF.java
enum class ElementType {
  Unknown = 0,
  Root,
  Composition,
  AudioProvider,
  Bars,
  Particles,
  Image,
  Text,
  BlurEffect,
  RgbSplitEffect,
  MotionBlurEffect,
  MirrorEffect,
  AppLogo,
  StatText,
  CustomShader,
  SoundKeys,
  ShakeEffect,
  TwitchEffect,
  Video,
  Shape,
  Null,
  ParticleForm
};

ElementType elementTypeFromString(std::string_view name) noexcept;
std::string_view elementTypeToString(ElementType type) noexcept;
const std::vector<ElementType>& addableElementTypes() noexcept;
const std::vector<ElementType>& addableEffectTypes() noexcept;

[[nodiscard]] constexpr bool elementSupportsTimelineTrim(ElementType type) noexcept {
  return type != ElementType::Unknown &&
         type != ElementType::Root &&
         type != ElementType::Composition &&
         type != ElementType::AudioProvider &&
         type != ElementType::SoundKeys;
}

struct Element {
  ElementType type = ElementType::Unknown;
  std::string typeName;
  std::string version = "10";
  std::string displayName;
  PropertyBag props;
  std::vector<Element> effects;  // AE-style per-layer inline effect stack

  int runtimeId() const noexcept { return props.getInt("_id", -1); }
};

struct Composition {
  std::string id;  // Stable unique identifier independent of displayName or index
  std::string version = "10";
  std::string displayName = "Composition";
  int width = 0;   // 0 = inherit ProjectMetadata::previewWidth
  int height = 0;  // 0 = inherit ProjectMetadata::previewHeight
  int fps = 0;     // 0 = inherit ProjectMetadata::targetFps
  std::string environmentMode = "2D";  // "2D" (standard framebuffer) or "Cubemap360" (6-face hardware cubemap)
  int cubemapFaceSize = 512;           // Face resolution when environmentMode == "Cubemap360" (128..2048)
  PropertyBag props;
  std::vector<Element> elements;
  std::vector<Element> effects;  // AE-style inline effect stack applied directly to this composition's output
};

struct TimelineMarker {
  double timeSec = 0.0;
  std::string label;
  int colorIndex = 0;  // 0=Cyan, 1=Amber, 2=Green, 3=Rose, 4=Violet
};

struct ProjectMetadata {
  std::string name = "Untitled Project";
  std::string notes;
  std::string audioPath;
  int previewWidth = 1280;
  int previewHeight = 720;
  int targetFps = 60;
  std::string mainCompositionId;                    // Default output/main composition stable ID
  std::map<std::string, std::string> assetFolders;  // localAsset filename -> virtual folder
  std::vector<std::string> customFolders;           // user-created empty/active bins
  std::map<std::string, std::string> audioAssets;   // audio asset label -> file path
  double workAreaStartSec = -1.0;                   // < 0 = unset (0.0)
  double workAreaEndSec = -1.0;                     // < 0 = unset (full comp/audio duration)
  bool workAreaLoop = true;                         // loop playback inside active work area
  std::vector<TimelineMarker> markers;              // timeline beat/section markers
};

// Immutable copy-on-write byte buffer so Project snapshots in CommandStack share unchanged assets in O(1).
class SharedBytes {
public:
  SharedBytes() = default;

  SharedBytes(std::vector<uint8_t> bytes) {
    if (!bytes.empty()) {
      buf_ = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
    }
  }

  SharedBytes(std::initializer_list<uint8_t> init)
      : SharedBytes(std::vector<uint8_t>(init)) {}

  template <typename InputIt>
  SharedBytes(InputIt first, InputIt last)
      : SharedBytes(std::vector<uint8_t>(first, last)) {}

  [[nodiscard]] const std::vector<uint8_t>& vec() const noexcept {
    static const std::vector<uint8_t> kEmpty;
    return buf_ ? *buf_ : kEmpty;
  }

  [[nodiscard]] const uint8_t* data() const noexcept { return buf_ ? buf_->data() : nullptr; }
  [[nodiscard]] size_t size() const noexcept { return buf_ ? buf_->size() : 0; }
  [[nodiscard]] bool empty() const noexcept { return !buf_ || buf_->empty(); }
  [[nodiscard]] const uint8_t* begin() const noexcept { return data(); }
  [[nodiscard]] const uint8_t* end() const noexcept { return data() + size(); }
  [[nodiscard]] const uint8_t& operator[](size_t i) const noexcept { return (*buf_)[i]; }
  [[nodiscard]] std::span<const uint8_t> span() const noexcept { return {data(), size()}; }
  operator std::span<const uint8_t>() const noexcept { return span(); }
  [[nodiscard]] const void* sharedId() const noexcept { return buf_.get(); }

  bool operator==(const SharedBytes& o) const noexcept {
    if (buf_ == o.buf_) return true;
    const size_t n = size();
    if (n != o.size()) return false;
    return n == 0 || std::memcmp(data(), o.data(), n) == 0;
  }

  bool operator!=(const SharedBytes& o) const noexcept { return !(*this == o); }

  bool operator==(const std::vector<uint8_t>& o) const noexcept {
    const size_t n = size();
    if (n != o.size()) return false;
    return n == 0 || std::memcmp(data(), o.data(), n) == 0;
  }

  bool operator!=(const std::vector<uint8_t>& o) const noexcept { return !(*this == o); }

  friend bool operator==(const std::vector<uint8_t>& a, const SharedBytes& b) noexcept {
    return b == a;
  }

  friend bool operator!=(const std::vector<uint8_t>& a, const SharedBytes& b) noexcept {
    return !(b == a);
  }

private:
  std::shared_ptr<const std::vector<uint8_t>> buf_;
};

using LocalAssetMap = std::map<std::string, SharedBytes>;

[[nodiscard]] inline bool localAssetsEqual(const LocalAssetMap& a, const LocalAssetMap& b) noexcept {
  return a == b;
}

struct Project {
  std::string version = "10";
  int templateId = 0;
  ProjectMetadata metadata;
  std::vector<Composition> compositions;

  // Bundled local assets inside .viz / .iota archives (keyed by filename for "local:<filename>")
  LocalAssetMap localAssets;

  // Optional desktop timeline extension
  std::vector<KeyframeTrack> desktopTracks;
};

Element createDefaultElement(ElementType type);
PropertyEntry createDefaultDisplacementFieldEntry(std::string_view fieldType);
void seedDisplacementFieldChildren(PropertyEntry& entry, std::string_view fieldType);
Composition createDefaultComposition(int index);
Project createStarterProject();

// Stable composition ID & nested reference helpers
[[nodiscard]] std::string allocateFreshCompositionId(const Project& project);
void ensureCompositionIds(Project& project);
[[nodiscard]] std::string formatCompIdUri(std::string_view compId);
[[nodiscard]] std::optional<std::string_view> parseCompIdUri(std::string_view uri) noexcept;
[[nodiscard]] int findCompositionIndexById(const Project& project, std::string_view compId) noexcept;
/// Resolves both stable "comp:<id>" and legacy "composition:<N>" (N > 0) URIs to a composition index,
/// returning -1 for "composition:0" (canvas-below capture) or missing/invalid references.
[[nodiscard]] int resolveCompositionRefIndex(const Project& project, std::string_view uri) noexcept;
[[nodiscard]] int resolveMainCompositionIndex(const Project& project) noexcept;
[[nodiscard]] int effectiveCompositionWidth(const Project& project, int compIdx) noexcept;
[[nodiscard]] int effectiveCompositionHeight(const Project& project, int compIdx) noexcept;
[[nodiscard]] int effectiveCompositionFps(const Project& project, int compIdx) noexcept;

// UI-independent project asset inspection & management helpers
int countAssetReferences(const Project& project, std::string_view assetUri) noexcept;
bool renameLocalAsset(Project& project, std::string_view oldName, std::string_view newName);
int removeUnusedLocalAssets(Project& project);
bool assignAssetToElement(Element& el, std::string_view uri, bool asMask = false);
[[nodiscard]] bool isVideoAssetUri(std::string_view uriOrPath) noexcept;
[[nodiscard]] bool isMeshAssetUri(std::string_view uriOrPath) noexcept;

// Helpers to ensure Base transform props exist cleanly on newly created Elements
void addBaseElementProperties(PropertyBag& props, int id, iota::core::BlendMode defaultBlend);
bool ensureLayerOpacityProperty(Element& el);

// Ensures default child properties exist for the active `_child` variant without overwriting existing children.
void seedVariantChildren(PropertyEntry& entry, std::string_view propKey, std::string_view variant);

} // namespace iota::model
