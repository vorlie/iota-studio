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

#include "iota/core/types.hpp"
#include "iota/model/property.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace iota::model {

enum class KeyframeValueType : uint8_t {
  Float = 0,
  Int = 1,
  Vec2 = 2,
  ColorRgba = 3,
  ColorHsla = 4,
  Bool = 5,
  String = 6,
};

enum class KeyframeEasing : uint8_t {
  Linear = 0,
  Hold = 1,
  EaseIn = 2,
  EaseOut = 3,
  EaseInOut = 4,
  CubicBezier = 5,
};

enum class KeyframeTangentMode : uint8_t {
  Auto = 0,
  Continuous = 1,
  Broken = 2,
};

using KeyframeValue = std::variant<
    float,
    int64_t,
    iota::core::Vec2,
    iota::core::ColorRgba,
    iota::core::ColorHslaNorm,
    bool,
    std::string>;

struct Keyframe {
  double timeSec = 0.0;
  KeyframeValue value = 0.0f;
  KeyframeEasing easing = KeyframeEasing::Linear;
  float cp1x = 0.25f;
  float cp1y = 0.1f;
  float cp2x = 0.25f;
  float cp2y = 1.0f;

  // Phase 2: Explicit per-keyframe incoming & outgoing AE/Premiere tangents
  bool hasTangents = false;
  KeyframeTangentMode tangentMode = KeyframeTangentMode::Continuous;
  float inInfluence = 0.333333f;   // [0.01 .. 1.0] fraction of previous segment duration
  float inSpeed = 0.0f;            // value-units / sec (scalar slope or Vec2/Color speed magnitude)
  float outInfluence = 0.333333f;  // [0.01 .. 1.0] fraction of next segment duration
  float outSpeed = 0.0f;           // value-units / sec
};

struct KeyframeSegmentBezier {
  double t0 = 0.0;
  double t1 = 0.0;
  float v0 = 0.0f;
  float v1 = 0.0f;
  float x1 = 0.333333f;  // normalized time [0..1] of P1
  float p1v = 0.0f;      // value at P1
  float x2 = 0.666667f;  // normalized time [0..1] of P2
  float p2v = 0.0f;      // value at P2
  bool isHold = false;
};

struct KeyframeTrack {
  int compositionIndex = 0;
  int elementIndex = 0;  // -1 = Composition properties
  std::string propertyPath;
  std::vector<Keyframe> keyframes;
  KeyframeValueType valueType = KeyframeValueType::Float;
};

[[nodiscard]] std::string_view keyframeEasingToString(KeyframeEasing easing) noexcept;
[[nodiscard]] KeyframeEasing keyframeEasingFromString(std::string_view name) noexcept;

[[nodiscard]] std::string_view keyframeTangentModeToString(KeyframeTangentMode mode) noexcept;
[[nodiscard]] KeyframeTangentMode keyframeTangentModeFromString(std::string_view name) noexcept;

[[nodiscard]] std::string_view keyframeValueTypeToString(KeyframeValueType type) noexcept;
[[nodiscard]] KeyframeValueType keyframeValueTypeFromString(std::string_view name) noexcept;

[[nodiscard]] float solveCubicBezierParamU(float t, float x1, float x2) noexcept;

[[nodiscard]] float evalCubicBezierEasing(
    float t, float cp1x, float cp1y, float cp2x, float cp2y) noexcept;

[[nodiscard]] float evalEasingFactor(
    float t, KeyframeEasing easing, float cp1x, float cp1y, float cp2x, float cp2y) noexcept;

[[nodiscard]] bool getSegmentCubicBezier(
    const KeyframeTrack& track,
    int segIdx,
    KeyframeSegmentBezier& out,
    int componentIdx = 0) noexcept;

[[nodiscard]] KeyframeValue evaluateKeyframeTrack(
    const KeyframeTrack& track, double timeSec) noexcept;

[[nodiscard]] float evaluateKeyframeTrackSpeed(
    const KeyframeTrack& track, double timeSec) noexcept;

void recomputeAutoTangents(KeyframeTrack& track) noexcept;
void applyKeyframeEasingPreset(KeyframeTrack& track, int keyIdx, KeyframeEasing preset) noexcept;

[[nodiscard]] KeyframeValueType inferKeyframeValueType(
    const PropertyBag& bag, std::string_view propPath) noexcept;

[[nodiscard]] KeyframeValue readPropertyAsKeyframeValue(
    const PropertyBag& bag,
    std::string_view propPath,
    KeyframeValueType* outType = nullptr);

bool applyKeyframeValueToPropertyBag(
    PropertyBag& bag,
    std::string_view propPath,
    const KeyframeValue& val);

void upsertKeyframe(std::vector<KeyframeTrack>& tracks,
                    int compIdx,
                    int elemIdx,
                    std::string_view propPath,
                    KeyframeValueType valueType,
                    const Keyframe& kf);

bool removeKeyframeAtTime(std::vector<KeyframeTrack>& tracks,
                          int compIdx,
                          int elemIdx,
                          std::string_view propPath,
                          double timeSec,
                          double toleranceSec = 0.02);

[[nodiscard]] const KeyframeTrack* findKeyframeTrack(
    const std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath) noexcept;

[[nodiscard]] KeyframeTrack* findKeyframeTrackMut(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath) noexcept;

[[nodiscard]] double keyframeTimeToleranceForFps(double fps) noexcept;

[[nodiscard]] int findKeyframeIndexAtTime(
    const KeyframeTrack& track,
    double timeSec,
    double toleranceSec = 0.008) noexcept;

bool upsertKeyframePreservingEasing(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath,
    KeyframeValueType valueType,
    double timeSec,
    const KeyframeValue& value,
    double toleranceSec = 0.008);

bool removeKeyframeTrack(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath);

bool shiftLayerKeyframes(
    std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    double deltaSec);

bool reverseKeyframesInPlace(
    KeyframeTrack& track,
    const std::vector<int>& keyIndices);

bool separateVec2TrackDimensions(
    std::vector<KeyframeTrack>& tracks,
    const PropertyBag& bag,
    int compIdx,
    int elemIdx,
    std::string_view propPath);

bool combineVec2TrackDimensions(
    std::vector<KeyframeTrack>& tracks,
    const PropertyBag& bag,
    int compIdx,
    int elemIdx,
    std::string_view propPath);

[[nodiscard]] std::optional<double> findPrevKeyframeTime(
    const std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath,
    double currentTimeSec,
    double eps = 0.004) noexcept;

[[nodiscard]] std::optional<double> findNextKeyframeTime(
    const std::vector<KeyframeTrack>& tracks,
    int compIdx,
    int elemIdx,
    std::string_view propPath,
    double currentTimeSec,
    double eps = 0.004) noexcept;

}  // namespace iota::model
