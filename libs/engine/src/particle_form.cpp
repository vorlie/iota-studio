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

#include "iota/engine/particle_form.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>

namespace iota::engine {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kGoldenAngle = 2.39996322972865332f;  // pi * (3 - sqrt(5))

bool iequals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

uint32_t splitMix32(uint32_t x) noexcept {
  x += 0x9E3779B9u;
  x = (x ^ (x >> 16)) * 0x85EBCA6Bu;
  x = (x ^ (x >> 13)) * 0xC2B2AE35u;
  return x ^ (x >> 16);
}

float rand01(uint32_t seed, uint32_t index, uint32_t channel) noexcept {
  const uint32_t h = splitMix32(seed ^ (index * 0x27D4EB2Du) ^ (channel * 0x165667B1u));
  return static_cast<float>(h & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

float randSigned(uint32_t seed, uint32_t index, uint32_t channel) noexcept {
  return rand01(seed, index, channel) * 2.0f - 1.0f;
}

void hashMix(uint64_t& h, uint64_t v) noexcept {
  h ^= v;
  h *= 1099511628211ull;
}

void hashMixFloat(uint64_t& h, float f) noexcept {
  uint32_t bits = 0;
  // Normalize -0.0f to +0.0f for deterministic hashing
  if (f == 0.0f) f = 0.0f;
  std::memcpy(&bits, &f, sizeof(bits));
  hashMix(h, bits);
}

float childFloat(const iota::model::PropertyEntry& parent, std::string_view key, float fallback) noexcept {
  if (const auto* c = parent.findChild(key)) {
    if (const auto* d = std::get_if<double>(&c->value)) return static_cast<float>(*d);
    if (const auto* iv = std::get_if<int64_t>(&c->value)) return static_cast<float>(*iv);
  }
  return fallback;
}

bool childBool(const iota::model::PropertyEntry& parent, std::string_view key, bool fallback) noexcept {
  if (const auto* c = parent.findChild(key)) {
    if (const auto* b = std::get_if<bool>(&c->value)) return *b;
    if (const auto* iv = std::get_if<int64_t>(&c->value)) return *iv != 0;
  }
  return fallback;
}

std::string_view childString(const iota::model::PropertyEntry& parent,
                             std::string_view key,
                             std::string_view fallback) noexcept {
  if (const auto* c = parent.findChild(key)) {
    if (const auto* s = std::get_if<std::string>(&c->value)) return *s;
  }
  return fallback;
}

}  // namespace

ParticleFormDistribution particleFormDistributionFromString(std::string_view s) noexcept {
  if (iequals(s, "SphereGrid")) return ParticleFormDistribution::SphereGrid;
  if (iequals(s, "Sphere")) return ParticleFormDistribution::Sphere;
  if (iequals(s, "Box")) return ParticleFormDistribution::Box;
  if (iequals(s, "Torus")) return ParticleFormDistribution::Torus;
  if (iequals(s, "ImagePlane")) return ParticleFormDistribution::ImagePlane;
  if (iequals(s, "Mesh")) return ParticleFormDistribution::Mesh;
  return ParticleFormDistribution::Grid;
}

uint64_t hashBytesFnv1a(std::span<const uint8_t> bytes) noexcept {
  uint64_t h = 14695981039346656037ull;
  for (uint8_t b : bytes) {
    h ^= static_cast<uint64_t>(b);
    h *= 1099511628211ull;
  }
  return h;
}

DisplacementFieldType displacementFieldTypeFromString(std::string_view s) noexcept {
  if (iequals(s, "RadialWave")) return DisplacementFieldType::RadialWave;
  if (iequals(s, "Attractor") || iequals(s, "Repulsor")) return DisplacementFieldType::Attractor;
  if (iequals(s, "Noise") || iequals(s, "Turbulence")) return DisplacementFieldType::Noise;
  return DisplacementFieldType::None;
}

int extractDisplacementFields(
    const iota::model::PropertyEntry* fieldsEntry,
    std::array<DisplacementFieldGpuData, kMaxDisplacementFields>& outFields,
    std::array<std::string_view, kMaxDisplacementFields>* outKeys,
    std::array<const iota::model::PropertyEntry*, kMaxDisplacementFields>* outEntries) noexcept {
  if (!fieldsEntry) return 0;
  int count = 0;
  for (const auto& item : fieldsEntry->children) {
    if (count >= kMaxDisplacementFields) break;
    const auto& f = item.entry;
    if (!childBool(f, "enabled", true)) continue;

    std::string_view typeStr = "Noise";
    if (const auto* s = std::get_if<std::string>(&f.value)) {
      typeStr = *s;
    }
    const DisplacementFieldType ftype = displacementFieldTypeFromString(typeStr);
    if (ftype == DisplacementFieldType::None) continue;

    DisplacementFieldGpuData d{};
    if (ftype == DisplacementFieldType::Noise) {
      d.a[0] = 1.0f;
      d.a[1] = std::clamp(childFloat(f, "strength", 55.0f), 0.0f, 500.0f);
      d.a[2] = std::clamp(childFloat(f, "scale", 0.008f), 0.0005f, 0.08f);
      d.a[3] = std::clamp(childFloat(f, "animSpeed", 0.65f), 0.0f, 5.0f);
      d.b[0] = std::clamp(childFloat(f, "axisWeightX", 1.0f), 0.0f, 2.0f);
      d.b[1] = std::clamp(childFloat(f, "axisWeightY", 1.0f), 0.0f, 2.0f);
      d.b[2] = std::clamp(childFloat(f, "axisWeightZ", 1.0f), 0.0f, 2.0f);
      d.b[3] = childFloat(f, "timeOffset", 0.0f);
    } else if (ftype == DisplacementFieldType::RadialWave) {
      d.a[0] = 2.0f;
      d.a[1] = std::clamp(childFloat(f, "amplitude", 65.0f), -500.0f, 500.0f);
      d.a[2] = std::clamp(childFloat(f, "wavelength", 140.0f), 10.0f, 1000.0f);
      d.a[3] = std::clamp(childFloat(f, "animSpeed", 1.2f), -5.0f, 5.0f);
      d.b[0] = std::clamp(childFloat(f, "centerX", 0.0f), -1000.0f, 1000.0f);
      d.b[1] = std::clamp(childFloat(f, "centerY", 0.0f), -1000.0f, 1000.0f);
      d.b[2] = std::clamp(childFloat(f, "centerZ", 0.0f), -1000.0f, 1000.0f);
      d.b[3] = std::clamp(childFloat(f, "falloff", 0.35f), 0.0f, 5.0f);
      d.c[0] = std::clamp(childFloat(f, "frequency", 1.0f), 0.05f, 10.0f);
    } else if (ftype == DisplacementFieldType::Attractor) {
      const bool isRepel = iequals(childString(f, "mode", "Attract"), "Repel");
      d.a[0] = 3.0f;
      d.a[1] = std::clamp(childFloat(f, "strength", 140.0f), 0.0f, 500.0f);
      d.a[2] = std::clamp(childFloat(f, "radius", 320.0f), 10.0f, 2000.0f);
      d.a[3] = isRepel ? 1.0f : -1.0f;
      d.b[0] = std::clamp(childFloat(f, "centerX", 0.0f), -1000.0f, 1000.0f);
      d.b[1] = std::clamp(childFloat(f, "centerY", 0.0f), -1000.0f, 1000.0f);
      d.b[2] = std::clamp(childFloat(f, "centerZ", 0.0f), -1000.0f, 1000.0f);
      d.b[3] = std::clamp(childFloat(f, "falloff", 1.5f), 0.25f, 4.0f);
    }
    const size_t slot = static_cast<size_t>(count++);
    outFields[slot] = d;
    if (outKeys) (*outKeys)[slot] = item.key;
    if (outEntries) (*outEntries)[slot] = &f;
  }
  return count;
}

uint64_t ParticleFormCache::hashLayout(const ParticleFormLayoutConfig& cfg) noexcept {
  uint64_t h = 14695981039346656037ull;
  hashMix(h, static_cast<uint64_t>(cfg.distribution));
  hashMix(h, static_cast<uint64_t>(cfg.gridX));
  hashMix(h, static_cast<uint64_t>(cfg.gridY));
  hashMix(h, static_cast<uint64_t>(cfg.gridZ));
  hashMix(h, static_cast<uint64_t>(cfg.particleCount));
  hashMixFloat(h, cfg.sizeX);
  hashMixFloat(h, cfg.sizeY);
  hashMixFloat(h, cfg.sizeZ);
  hashMixFloat(h, cfg.spacing);
  hashMixFloat(h, cfg.torusMinorRadius);
  hashMix(h, cfg.boxSurfaceOnly ? 1ull : 0ull);
  hashMix(h, cfg.meshVerticesOnly ? 1ull : 0ull);
  hashMix(h, cfg.meshContentHash);
  hashMixFloat(h, cfg.randomness);
  hashMix(h, static_cast<uint64_t>(cfg.seed));
  // Color and opacity are applied on the GPU via u_particleColor so audio modulation
  // and color/opacity edits never trigger a CPU layout rebuild.
  return h;
}

bool ParticleFormCache::rebuildIfNeeded(const ParticleFormLayoutConfig& cfg,
                                        std::span<const uint8_t> meshBytes) {
  const uint64_t h = hashLayout(cfg);
  if (hasBuilt_ && h == lastHash_) {
    return false;
  }

  const float sp = std::clamp(cfg.spacing, 0.05f, 10.0f);
  const float sx = std::max(1.0f, cfg.sizeX) * sp;
  const float sy = std::max(1.0f, cfg.sizeY) * sp;
  const float sz = std::max(1.0f, cfg.sizeZ) * sp;
  const float randAmt = std::clamp(cfg.randomness, 0.0f, 1.0f);
  const uint32_t seed = static_cast<uint32_t>(std::max(0, cfg.seed));
  const uint32_t abgr = 0xFFFFFFFFu;

  // Jitter amplitude proportional to characteristic dimension
  const float jitterScaleX = sx * 0.18f * randAmt;
  const float jitterScaleY = sy * 0.18f * randAmt;
  const float jitterScaleZ = sz * 0.18f * randAmt;

  instances_.clear();

  auto pushParticle = [&](uint32_t idx, float x, float y, float z, float u, float v, float w) {
    if (randAmt > 1e-5f) {
      x += randSigned(seed, idx, 1u) * jitterScaleX;
      y += randSigned(seed, idx, 2u) * jitterScaleY;
      z += randSigned(seed, idx, 3u) * jitterScaleZ;
    }
    // Slight deterministic per-particle size variation when randomness > 0
    const float sizeScale = 1.0f + randSigned(seed, idx, 4u) * (0.35f * randAmt);
    iota::rhi::QuadInstance inst{};
    inst.cx = x;
    inst.cy = y;
    inst.halfW = z;
    inst.halfH = std::max(0.25f, sizeScale);
    inst.angle = u;
    inst.coc = v;
    inst.extraHalf = w;
    inst.abgr = abgr;
    instances_.push_back(inst);
  };

  if (cfg.distribution == ParticleFormDistribution::Grid) {
    int gx = std::clamp(cfg.gridX, 1, 256);
    int gy = std::clamp(cfg.gridY, 1, 256);
    int gz = std::clamp(cfg.gridZ, 1, 256);
    // Clamp total grid count deterministically to kMaxParticleFormCount
    uint64_t total = static_cast<uint64_t>(gx) * static_cast<uint64_t>(gy) * static_cast<uint64_t>(gz);
    if (total > kMaxParticleFormCount) {
      const double scale = std::cbrt(static_cast<double>(kMaxParticleFormCount) / static_cast<double>(total));
      gx = std::max(1, static_cast<int>(std::floor(gx * scale)));
      gy = std::max(1, static_cast<int>(std::floor(gy * scale)));
      gz = std::max(1, static_cast<int>(std::floor(gz * scale)));
      while (static_cast<uint64_t>(gx) * gy * gz > kMaxParticleFormCount) {
        if (gx >= gy && gx >= gz && gx > 1) --gx;
        else if (gz >= gy && gz > 1) --gz;
        else if (gy > 1) --gy;
        else break;
      }
      total = static_cast<uint64_t>(gx) * gy * gz;
    }
    instances_.reserve(static_cast<size_t>(total));

    uint32_t idx = 0;
    for (int iy = 0; iy < gy; ++iy) {
      const float v = (gy > 1) ? (static_cast<float>(iy) / static_cast<float>(gy - 1)) : 0.5f;
      const float y = (v - 0.5f) * sy;
      for (int iz = 0; iz < gz; ++iz) {
        const float w = (gz > 1) ? (static_cast<float>(iz) / static_cast<float>(gz - 1)) : 0.5f;
        const float z = (w - 0.5f) * sz;
        for (int ix = 0; ix < gx; ++ix) {
          const float u = (gx > 1) ? (static_cast<float>(ix) / static_cast<float>(gx - 1)) : 0.5f;
          const float x = (u - 0.5f) * sx;
          pushParticle(idx++, x, y, z, u, (gy > 1) ? v : w, w);
        }
      }
    }
  } else if (cfg.distribution == ParticleFormDistribution::ImagePlane) {
    // 2D XY image-sampling plane facing the camera (v=0 at top, v=1 at bottom)
    int nx = std::clamp(cfg.gridX, 1, 512);
    int ny = std::clamp((cfg.gridY > 1) ? cfg.gridY : cfg.gridZ, 1, 512);
    uint64_t total = static_cast<uint64_t>(nx) * static_cast<uint64_t>(ny);
    if (total > kMaxParticleFormCount) {
      const double scale = std::sqrt(static_cast<double>(kMaxParticleFormCount) / static_cast<double>(total));
      nx = std::max(1, static_cast<int>(std::floor(nx * scale)));
      ny = std::max(1, static_cast<int>(std::floor(ny * scale)));
      while (static_cast<uint64_t>(nx) * ny > kMaxParticleFormCount) {
        if (nx >= ny && nx > 1) --nx;
        else if (ny > 1) --ny;
        else break;
      }
      total = static_cast<uint64_t>(nx) * ny;
    }
    instances_.reserve(static_cast<size_t>(total));

    uint32_t idx = 0;
    for (int iy = 0; iy < ny; ++iy) {
      const float v = (static_cast<float>(iy) + 0.5f) / static_cast<float>(ny);
      const float y = (0.5f - v) * sy;
      for (int ix = 0; ix < nx; ++ix) {
        const float u = (static_cast<float>(ix) + 0.5f) / static_cast<float>(nx);
        const float x = (u - 0.5f) * sx;
        pushParticle(idx++, x, y, 0.0f, u, v, 0.5f);
      }
    }
  } else if (cfg.distribution == ParticleFormDistribution::Sphere) {
    const uint32_t count = static_cast<uint32_t>(std::clamp(cfg.particleCount, 16, static_cast<int>(kMaxParticleFormCount)));
    instances_.reserve(count);
    const float rx = sx * 0.5f;
    const float ry = sy * 0.5f;
    const float rz = sz * 0.5f;
    const float invN = 1.0f / static_cast<float>(count);
    for (uint32_t i = 0; i < count; ++i) {
      // Deterministic Fibonacci golden-spiral sphere distribution
      const float v = (static_cast<float>(i) + 0.5f) * invN;  // (0..1)
      const float ny = 1.0f - 2.0f * v;                       // (+1..-1)
      const float ringR = std::sqrt(std::max(0.0f, 1.0f - ny * ny));
      const float theta = kGoldenAngle * static_cast<float>(i);
      const float nx = std::cos(theta) * ringR;
      const float nz = std::sin(theta) * ringR;
      const float u = std::fmod(theta, kTwoPi) / kTwoPi;
      pushParticle(i, nx * rx, ny * ry, nz * rz, u, v, rand01(seed, i, 7u));
    }
  } else if (cfg.distribution == ParticleFormDistribution::Box) {
    const uint32_t count = static_cast<uint32_t>(std::clamp(cfg.particleCount, 16, static_cast<int>(kMaxParticleFormCount)));
    instances_.reserve(count);
    const float hx = sx * 0.5f;
    const float hy = sy * 0.5f;
    const float hz = sz * 0.5f;

    if (cfg.boxSurfaceOnly) {
      // Distribute deterministically across the 6 faces of the box
      const uint32_t perFace = std::max(1u, count / 6u);
      const uint32_t side = std::max(1u, static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(perFace)))));
      uint32_t idx = 0;
      for (int face = 0; face < 6 && idx < count; ++face) {
        const uint32_t faceQuota = (face == 5) ? (count - idx) : std::min(perFace, count - idx);
        for (uint32_t k = 0; k < faceQuota; ++k) {
          const uint32_t a = k % side;
          const uint32_t b = k / side;
          const float fu = (side > 1) ? (static_cast<float>(a) / static_cast<float>(side - 1)) : 0.5f;
          const float fv = (side > 1) ? (static_cast<float>(b) / static_cast<float>(side - 1)) : 0.5f;
          const float su = fu * 2.0f - 1.0f;
          const float sv = fv * 2.0f - 1.0f;
          float x = 0.0f, y = 0.0f, z = 0.0f;
          switch (face) {
            case 0: x =  hx; y = sv * hy; z = su * hz; break;
            case 1: x = -hx; y = sv * hy; z = su * hz; break;
            case 2: x = su * hx; y =  hy; z = sv * hz; break;
            case 3: x = su * hx; y = -hy; z = sv * hz; break;
            case 4: x = su * hx; y = sv * hy; z =  hz; break;
            default: x = su * hx; y = sv * hy; z = -hz; break;
          }
          pushParticle(idx++, x, y, z, fu, fv, static_cast<float>(face) / 5.0f);
        }
      }
    } else {
      // Deterministic stratified 3D volume inside the cubic box
      for (uint32_t i = 0; i < count; ++i) {
        const float u = rand01(seed, i, 11u);
        const float v = rand01(seed, i, 13u);
        const float w = rand01(seed, i, 17u);
        pushParticle(i, (u - 0.5f) * sx, (v - 0.5f) * sy, (w - 0.5f) * sz, u, v, w);
      }
    }
  } else if (cfg.distribution == ParticleFormDistribution::Torus) {
    // Torus: deterministic stratified (u, v) toroidal surface
    const uint32_t count = static_cast<uint32_t>(std::clamp(cfg.particleCount, 16, static_cast<int>(kMaxParticleFormCount)));
    instances_.reserve(count);
    const float majorR = 0.5f * std::max(sx, sz) * (1.0f / (1.0f + std::clamp(cfg.torusMinorRadius, 0.05f, 0.95f)));
    const float minorR = majorR * std::clamp(cfg.torusMinorRadius, 0.05f, 0.95f);
    const float scaleX = sx / std::max(1.0f, std::max(sx, sz));
    const float scaleZ = sz / std::max(1.0f, std::max(sx, sz));
    const float scaleY = sy / std::max(1.0f, 2.0f * minorR);

    // Choose major/minor ring counts proportional to circumferences (2*pi*R vs 2*pi*r)
    const double ratio = std::max(1.0, static_cast<double>(majorR) / std::max(1e-3, static_cast<double>(minorR)));
    const uint32_t nMajor = std::max(4u, static_cast<uint32_t>(std::round(std::sqrt(static_cast<double>(count) * ratio))));
    const uint32_t nMinor = std::max(4u, (count + nMajor - 1u) / nMajor);

    uint32_t idx = 0;
    for (uint32_t i = 0; i < nMajor && idx < count; ++i) {
      const float u = static_cast<float>(i) / static_cast<float>(nMajor);
      const float phi = u * kTwoPi;
      const float cosPhi = std::cos(phi);
      const float sinPhi = std::sin(phi);
      for (uint32_t j = 0; j < nMinor && idx < count; ++j) {
        const float v = static_cast<float>(j) / static_cast<float>(nMinor);
        const float theta = v * kTwoPi;
        const float cosTheta = std::cos(theta);
        const float sinTheta = std::sin(theta);
        const float ringR = majorR + minorR * cosTheta;
        const float x = ringR * cosPhi * scaleX;
        const float y = minorR * sinTheta * std::clamp(scaleY, 0.25f, 4.0f);
        const float z = ringR * sinPhi * scaleZ;
        const uint32_t cur = idx++;
        pushParticle(cur, x, y, z, u, v, rand01(seed, cur, 19u));
      }
    }
  } else if (cfg.distribution == ParticleFormDistribution::Mesh) {
    // Deterministic Wavefront .obj mesh sampler (auto-normalized, area-weighted surface or vertex mode)
    struct Vec3f { float x = 0.0f, y = 0.0f, z = 0.0f; };
    struct Vec2f { float u = 0.5f, v = 0.5f; };
    struct Tri { uint32_t v[3]; int32_t vt[3]; };

    std::vector<Vec3f> verts;
    std::vector<Vec2f> uvs;
    std::vector<Tri> tris;

    if (!meshBytes.empty()) {
      const char* data = reinterpret_cast<const char*>(meshBytes.data());
      const char* end = data + meshBytes.size();
      while (data < end) {
        const char* lineEnd = data;
        while (lineEnd < end && *lineEnd != '\n' && *lineEnd != '\r') ++lineEnd;
        const char* p = data;
        while (p < lineEnd && (*p == ' ' || *p == '\t')) ++p;
        if (p + 2 <= lineEnd && p[0] == 'v' && (p[1] == ' ' || p[1] == '\t')) {
          p += 2;
          char* next = nullptr;
          const float vx = std::strtof(p, &next);
          const float vy = (next && next < lineEnd) ? std::strtof(next, &next) : 0.0f;
          const float vz = (next && next < lineEnd) ? std::strtof(next, &next) : 0.0f;
          if (std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vz)) {
            verts.push_back({vx, vy, vz});
          }
        } else if (p + 3 <= lineEnd && p[0] == 'v' && p[1] == 't' && (p[2] == ' ' || p[2] == '\t')) {
          p += 3;
          char* next = nullptr;
          const float tu = std::strtof(p, &next);
          const float tv = (next && next < lineEnd) ? std::strtof(next, &next) : 0.0f;
          if (std::isfinite(tu) && std::isfinite(tv)) {
            uvs.push_back({tu, 1.0f - tv});
          }
        } else if (p + 2 <= lineEnd && p[0] == 'f' && (p[1] == ' ' || p[1] == '\t')) {
          p += 2;
          uint32_t polyV[32];
          int32_t polyVt[32];
          size_t polyCount = 0;
          while (p < lineEnd && polyCount < 32) {
            while (p < lineEnd && (*p == ' ' || *p == '\t')) ++p;
            if (p >= lineEnd || *p == '#') break;
            char* next = nullptr;
            const long rawV = std::strtol(p, &next, 10);
            if (next == p) break;
            long rawVt = 0;
            bool hasVt = false;
            if (next < lineEnd && *next == '/') {
              ++next;
              if (next < lineEnd && *next != '/' && *next != ' ' && *next != '\t') {
                char* nextVt = nullptr;
                rawVt = std::strtol(next, &nextVt, 10);
                if (nextVt != next) {
                  hasVt = true;
                  next = nextVt;
                }
              }
            }
            while (next < lineEnd && *next != ' ' && *next != '\t') ++next;
            p = next;

            const int64_t vi = (rawV < 0) ? (static_cast<int64_t>(verts.size()) + rawV) : (rawV - 1);
            if (vi >= 0 && static_cast<size_t>(vi) < verts.size()) {
              polyV[polyCount] = static_cast<uint32_t>(vi);
              int32_t vti = -1;
              if (hasVt) {
                const int64_t ti = (rawVt < 0) ? (static_cast<int64_t>(uvs.size()) + rawVt) : (rawVt - 1);
                if (ti >= 0 && static_cast<size_t>(ti) < uvs.size()) vti = static_cast<int32_t>(ti);
              }
              polyVt[polyCount] = vti;
              ++polyCount;
            }
          }
          for (size_t k = 1; k + 1 < polyCount; ++k) {
            tris.push_back({{polyV[0], polyV[k], polyV[k + 1]}, {polyVt[0], polyVt[k], polyVt[k + 1]}});
          }
        }
        data = lineEnd;
        while (data < end && (*data == '\n' || *data == '\r')) ++data;
      }
    }

    // Fallback icosahedron when no valid .obj mesh is loaded
    if (verts.empty()) {
      constexpr float t = 1.6180339887498949f;
      verts = {
          {-1,  t, 0}, { 1,  t, 0}, {-1, -t, 0}, { 1, -t, 0},
          { 0, -1, t}, { 0,  1, t}, { 0, -1,-t}, { 0,  1,-t},
          { t,  0,-1}, { t,  0, 1}, {-t,  0,-1}, {-t,  0, 1},
      };
      constexpr uint32_t icoIdx[20][3] = {
          {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},
          {1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
          {3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},
          {4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1},
      };
      for (const auto& f : icoIdx) {
        tris.push_back({{f[0], f[1], f[2]}, {-1, -1, -1}});
      }
    }

    // Normalize bounding box to [-0.5, 0.5]^3 preserving mesh proportions, then scale by (sx, sy, sz)
    Vec3f bmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3f bmax{-bmin.x, -bmin.y, -bmin.z};
    for (const auto& v : verts) {
      bmin.x = std::min(bmin.x, v.x); bmin.y = std::min(bmin.y, v.y); bmin.z = std::min(bmin.z, v.z);
      bmax.x = std::max(bmax.x, v.x); bmax.y = std::max(bmax.y, v.y); bmax.z = std::max(bmax.z, v.z);
    }
    const Vec3f bcenter{(bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f, (bmin.z + bmax.z) * 0.5f};
    const float maxSpan = std::max({bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z, 1e-5f});
    const float invSpan = 1.0f / maxSpan;
    for (auto& v : verts) {
      v.x = (v.x - bcenter.x) * invSpan * sx;
      v.y = (v.y - bcenter.y) * invSpan * sy;
      v.z = (v.z - bcenter.z) * invSpan * sz;
    }

    const uint32_t count = static_cast<uint32_t>(std::clamp(cfg.particleCount, 16, static_cast<int>(kMaxParticleFormCount)));
    instances_.reserve(count);

    auto sphericalUv = [](float x, float y, float z) noexcept -> Vec2f {
      const float r = std::max(1e-4f, std::sqrt(x * x + y * y + z * z));
      const float u = 0.5f + std::atan2(z, x) / kTwoPi;
      const float v = 0.5f - std::asin(std::clamp(y / r, -1.0f, 1.0f)) / kPi;
      return {u, v};
    };

    if (cfg.meshVerticesOnly || tris.empty()) {
      const size_t nVerts = verts.size();
      for (uint32_t i = 0; i < count; ++i) {
        const size_t vi = static_cast<size_t>(i) % nVerts;
        const auto& v = verts[vi];
        const auto uv = sphericalUv(v.x, v.y, v.z);
        pushParticle(i, v.x, v.y, v.z, uv.u, uv.v, rand01(seed, i, 23u));
      }
    } else {
      // Build area-weighted triangle CDF for uniform surface sampling
      std::vector<double> cdf;
      cdf.reserve(tris.size());
      double totalArea = 0.0;
      for (const auto& tr : tris) {
        const auto& a = verts[tr.v[0]];
        const auto& b = verts[tr.v[1]];
        const auto& c = verts[tr.v[2]];
        const double ex = b.x - a.x, ey = b.y - a.y, ez = b.z - a.z;
        const double fx = c.x - a.x, fy = c.y - a.y, fz = c.z - a.z;
        const double cx = ey * fz - ez * fy;
        const double cy = ez * fx - ex * fz;
        const double cz = ex * fy - ey * fx;
        const double area = 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
        totalArea += std::max(area, 1e-9);
        cdf.push_back(totalArea);
      }
      for (uint32_t i = 0; i < count; ++i) {
        const double pick = static_cast<double>(rand01(seed, i, 29u)) * totalArea;
        auto it = std::lower_bound(cdf.begin(), cdf.end(), pick);
        const size_t ti = (it == cdf.end()) ? (tris.size() - 1u) : static_cast<size_t>(it - cdf.begin());
        const auto& tr = tris[ti];
        const float r1 = std::sqrt(rand01(seed, i, 31u));
        const float r2 = rand01(seed, i, 37u);
        const float w0 = 1.0f - r1;
        const float w1 = r1 * (1.0f - r2);
        const float w2 = r1 * r2;
        const auto& a = verts[tr.v[0]];
        const auto& b = verts[tr.v[1]];
        const auto& c = verts[tr.v[2]];
        const float px = a.x * w0 + b.x * w1 + c.x * w2;
        const float py = a.y * w0 + b.y * w1 + c.y * w2;
        const float pz = a.z * w0 + b.z * w1 + c.z * w2;
        Vec2f uv;
        if (tr.vt[0] >= 0 && tr.vt[1] >= 0 && tr.vt[2] >= 0) {
          const auto& t0 = uvs[static_cast<size_t>(tr.vt[0])];
          const auto& t1 = uvs[static_cast<size_t>(tr.vt[1])];
          const auto& t2 = uvs[static_cast<size_t>(tr.vt[2])];
          uv.u = t0.u * w0 + t1.u * w1 + t2.u * w2;
          uv.v = t0.v * w0 + t1.v * w1 + t2.v * w2;
        } else {
          uv = sphericalUv(px, py, pz);
        }
        pushParticle(i, px, py, pz, uv.u, uv.v, rand01(seed, i, 41u));
      }
    }
  } else if (cfg.distribution == ParticleFormDistribution::SphereGrid) {
    // Regular (lat, lon) woven spherical grid for Trapcode Form-style silk ribbon lines
    const uint32_t count = static_cast<uint32_t>(std::clamp(cfg.particleCount, 16, static_cast<int>(kMaxParticleFormCount)));
    const uint32_t nLon = std::max(8u, static_cast<uint32_t>(std::round(std::sqrt(static_cast<double>(count) * 1.8))));
    const uint32_t nLat = std::max(4u, (count + nLon - 1u) / nLon);
    instances_.reserve(count);
    const float rx = sx * 0.5f;
    const float ry = sy * 0.5f;
    const float rz = sz * 0.5f;
    uint32_t idx = 0;
    for (uint32_t il = 0; il < nLat && idx < count; ++il) {
      // Avoid exact pole singularity so rings stay crisp
      const float v = (static_cast<float>(il) + 0.5f) / static_cast<float>(nLat);
      const float theta = v * kPi;
      const float sinT = std::sin(theta);
      const float cosT = std::cos(theta);
      for (uint32_t ip = 0; ip < nLon && idx < count; ++ip) {
        const float u = static_cast<float>(ip) / static_cast<float>(nLon);
        const float phi = u * kTwoPi;
        const float x = rx * sinT * std::cos(phi);
        const float y = ry * cosT;
        const float z = rz * sinT * std::sin(phi);
        pushParticle(idx++, x, y, z, u, v, sinT);
      }
    }
  }

  lastHash_ = h;
  hasBuilt_ = true;
  ++rebuildCount_;
  return true;
}

}  // namespace iota::engine
