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
#include "iota/rhi/rhi.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace iota::engine {

enum class ParticleFormDistribution : int {
  Grid = 0,
  Sphere = 1,
  Box = 2,
  Torus = 3,
  ImagePlane = 4,
  Mesh = 5,
  SphereGrid = 6,
};

[[nodiscard]] ParticleFormDistribution particleFormDistributionFromString(std::string_view s) noexcept;

/// Layout-defining parameters for a persistent 3D ParticleForm base structure.
/// Changes to any field in this struct trigger a deterministic CPU layout rebuild.
/// Displacement, animation time, particle size, and camera orbit are evaluated on the GPU
/// and intentionally excluded so animated frames perform zero CPU rebuilds.
struct ParticleFormLayoutConfig {
  ParticleFormDistribution distribution = ParticleFormDistribution::Grid;
  int gridX = 32;
  int gridY = 1;
  int gridZ = 32;
  int particleCount = 4096;
  float sizeX = 520.0f;
  float sizeY = 260.0f;
  float sizeZ = 520.0f;
  float spacing = 1.0f;
  float torusMinorRadius = 0.35f;
  bool boxSurfaceOnly = false;
  bool meshVerticesOnly = false;
  uint64_t meshContentHash = 0;
  float randomness = 0.0f;
  int seed = 1337;
  iota::core::ColorRgba color{115, 215, 255, 255};
  float opacity = 0.90f;
};

[[nodiscard]] uint64_t hashBytesFnv1a(std::span<const uint8_t> bytes) noexcept;

inline constexpr uint32_t kMaxParticleFormCount = 100000u;
inline constexpr int kMaxDisplacementFields = 8;

enum class DisplacementFieldType : int {
  None = 0,
  Noise = 1,
  RadialWave = 2,
  Attractor = 3,
};

[[nodiscard]] DisplacementFieldType displacementFieldTypeFromString(std::string_view s) noexcept;

/// GPU-ready packed uniform payload for a single displacement field (3 x vec4).
/// Shared across procedural generators using the GPU displacement-field stack.
struct DisplacementFieldGpuData {
  float a[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  float b[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

/// Extracts up to kMaxDisplacementFields enabled fields in deterministic order
/// from a "_dyn" PropertyEntry without heap allocations. Returns active count.
[[nodiscard]] int extractDisplacementFields(
    const iota::model::PropertyEntry* fieldsEntry,
    std::array<DisplacementFieldGpuData, kMaxDisplacementFields>& outFields,
    std::array<std::string_view, kMaxDisplacementFields>* outKeys = nullptr,
    std::array<const iota::model::PropertyEntry*, kMaxDisplacementFields>* outEntries = nullptr) noexcept;

/// Persistent cached GPU-ready instance buffer for a ParticleForm element.
/// QuadInstance packing convention for kParticleFormVert:
///   cx, cy, halfW       -> base 3D world position (x, y, z)
///   halfH               -> per-particle deterministic size multiplier
///   angle, coc, extraHalf -> normalized distribution coordinates (u, v, w) in [0..1]
///   abgr                -> packed RGBA color (opacity pre-applied in alpha)
class ParticleFormCache {
 public:
  /// Computes a deterministic 64-bit hash of the layout parameters.
  [[nodiscard]] static uint64_t hashLayout(const ParticleFormLayoutConfig& cfg) noexcept;

  /// Rebuilds the persistent 3D base particle buffer only if the layout hash changed.
  /// Optional meshBytes supplies Wavefront .obj content when distribution == Mesh.
  /// Returns true if a rebuild occurred, false if the existing buffer was reused as-is.
  bool rebuildIfNeeded(const ParticleFormLayoutConfig& cfg,
                       std::span<const uint8_t> meshBytes = {});

  [[nodiscard]] const std::vector<iota::rhi::QuadInstance>& instances() const noexcept { return instances_; }
  [[nodiscard]] uint32_t particleCount() const noexcept { return static_cast<uint32_t>(instances_.size()); }
  [[nodiscard]] uint64_t rebuildCount() const noexcept { return rebuildCount_; }
  [[nodiscard]] uint64_t lastHash() const noexcept { return lastHash_; }

  void clear() noexcept {
    instances_.clear();
    lastHash_ = 0;
    hasBuilt_ = false;
  }

 private:
  std::vector<iota::rhi::QuadInstance> instances_;
  uint64_t lastHash_ = 0;
  uint64_t rebuildCount_ = 0;
  bool hasBuilt_ = false;
};

}  // namespace iota::engine
