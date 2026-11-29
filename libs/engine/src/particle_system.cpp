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

#include "iota/engine/particle_system.hpp"

#include "iota/core/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <numbers>

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__EMSCRIPTEN__)
#include <immintrin.h>
#endif

namespace iota::engine {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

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

uint32_t xorshift32(uint32_t& state) noexcept {
  uint32_t x = state ? state : 0x6D2B79F5u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  state = x;
  return x;
}

float rand01(uint32_t& state) noexcept {
  return static_cast<float>(xorshift32(state) & 0x00FFFFFFu) / 16777215.0f;
}

float randSym(uint32_t& state) noexcept {
  return rand01(state) * 2.0f - 1.0f;
}

float smooth5(float t) noexcept {
  return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

float smooth5Deriv(float t) noexcept {
  const float u = t - 1.0f;
  return 30.0f * t * t * u * u;
}

struct GradSample3D {
  float val = 0.0f;
  float gx = 0.0f;
  float gy = 0.0f;
  float gz = 0.0f;
};

// Branchless 16-entry gradient LUT matching the exact Perlin 3D simplex/gradient distribution.
alignas(64) constexpr float kGradX[16] = {
    1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f,
    0.0f,  0.0f, 0.0f,  0.0f, 1.0f,  0.0f,-1.0f,  0.0f,
};
alignas(64) constexpr float kGradY[16] = {
    1.0f,  1.0f,-1.0f, -1.0f, 0.0f,  0.0f, 0.0f,  0.0f,
    1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f,
};
alignas(64) constexpr float kGradZ[16] = {
    0.0f,  0.0f, 0.0f,  0.0f, 1.0f,  1.0f,-1.0f, -1.0f,
    1.0f,  1.0f,-1.0f, -1.0f, 0.0f,  1.0f, 0.0f, -1.0f,
};

GradSample3D hashGrad3DWithDeriv(int ix, int iy, int iz, float fx, float fy, float fz) noexcept {
  uint32_t h = static_cast<uint32_t>(ix) * 374761393u +
               static_cast<uint32_t>(iy) * 668265263u +
               static_cast<uint32_t>(iz) * 2147483647u;
  h = (h ^ (h >> 13)) * 1274126177u;
  h ^= (h >> 16);
  const uint32_t g = h & 15u;
  const float gx = kGradX[g];
  const float gy = kGradY[g];
  const float gz = kGradZ[g];
  return {gx * fx + gy * fy + gz * fz, gx, gy, gz};
}

struct NoiseDeriv3D {
  float dx = 0.0f;
  float dy = 0.0f;
  float dz = 0.0f;
};

NoiseDeriv3D gradientNoise3DDeriv(float x, float y, float z) noexcept {
  const int ix = static_cast<int>(std::floor(x));
  const int iy = static_cast<int>(std::floor(y));
  const int iz = static_cast<int>(std::floor(z));
  const float fx = x - static_cast<float>(ix);
  const float fy = y - static_cast<float>(iy);
  const float fz = z - static_cast<float>(iz);

  const float ux = smooth5(fx);
  const float uy = smooth5(fy);
  const float uz = smooth5(fz);
  const float dux = smooth5Deriv(fx);
  const float duy = smooth5Deriv(fy);
  const float duz = smooth5Deriv(fz);

  const auto c000 = hashGrad3DWithDeriv(ix, iy, iz, fx, fy, fz);
  const auto c100 = hashGrad3DWithDeriv(ix + 1, iy, iz, fx - 1.0f, fy, fz);
  const auto c010 = hashGrad3DWithDeriv(ix, iy + 1, iz, fx, fy - 1.0f, fz);
  const auto c110 = hashGrad3DWithDeriv(ix + 1, iy + 1, iz, fx - 1.0f, fy - 1.0f, fz);
  const auto c001 = hashGrad3DWithDeriv(ix, iy, iz + 1, fx, fy, fz - 1.0f);
  const auto c101 = hashGrad3DWithDeriv(ix + 1, iy, iz + 1, fx - 1.0f, fy, fz - 1.0f);
  const auto c011 = hashGrad3DWithDeriv(ix, iy + 1, iz + 1, fx, fy - 1.0f, fz - 1.0f);
  const auto c111 = hashGrad3DWithDeriv(ix + 1, iy + 1, iz + 1, fx - 1.0f, fy - 1.0f, fz - 1.0f);

  const float x00 = c000.val + (c100.val - c000.val) * ux;
  const float x10 = c010.val + (c110.val - c010.val) * ux;
  const float x01 = c001.val + (c101.val - c001.val) * ux;
  const float x11 = c011.val + (c111.val - c011.val) * ux;

  const float dx00_dx = c000.gx + (c100.gx - c000.gx) * ux + (c100.val - c000.val) * dux;
  const float dx10_dx = c010.gx + (c110.gx - c010.gx) * ux + (c110.val - c010.val) * dux;
  const float dx01_dx = c001.gx + (c101.gx - c001.gx) * ux + (c101.val - c001.val) * dux;
  const float dx11_dx = c011.gx + (c111.gx - c011.gx) * ux + (c111.val - c011.val) * dux;

  const float dx00_dy = c000.gy + (c100.gy - c000.gy) * ux;
  const float dx10_dy = c010.gy + (c110.gy - c010.gy) * ux;
  const float dx01_dy = c001.gy + (c101.gy - c001.gy) * ux;
  const float dx11_dy = c011.gy + (c111.gy - c011.gy) * ux;

  const float dx00_dz = c000.gz + (c100.gz - c000.gz) * ux;
  const float dx10_dz = c010.gz + (c110.gz - c010.gz) * ux;
  const float dx01_dz = c001.gz + (c101.gz - c001.gz) * ux;
  const float dx11_dz = c011.gz + (c111.gz - c011.gz) * ux;

  const float y0 = x00 + (x10 - x00) * uy;
  const float y1 = x01 + (x11 - x01) * uy;

  const float dy0_dx = dx00_dx + (dx10_dx - dx00_dx) * uy;
  const float dy1_dx = dx01_dx + (dx11_dx - dx01_dx) * uy;

  const float dy0_dy = dx00_dy + (dx10_dy - dx00_dy) * uy + (x10 - x00) * duy;
  const float dy1_dy = dx01_dy + (dx11_dy - dx01_dy) * uy + (x11 - x01) * duy;

  const float dy0_dz = dx00_dz + (dx10_dz - dx00_dz) * uy;
  const float dy1_dz = dx01_dz + (dx11_dz - dx01_dz) * uy;

  return {
      dy0_dx + (dy1_dx - dy0_dx) * uz,
      dy0_dy + (dy1_dy - dy0_dy) * uz,
      dy0_dz + (dy1_dz - dy0_dz) * uz + (y1 - y0) * duz,
  };
}

iota::core::Vec3 normalizeSafe3(iota::core::Vec3 v, iota::core::Vec3 fallback = {0.0f, -1.0f, 0.0f}) noexcept {
  const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
  if (len <= 1e-5f) return fallback;
  const float inv = 1.0f / len;
  return {v.x * inv, v.y * inv, v.z * inv};
}

iota::core::Vec3 perturbDirectionCone(iota::core::Vec3 baseDir, float spreadRad, uint32_t& rng) noexcept {
  if (spreadRad <= 1e-4f) {
    return baseDir;
  }
  const iota::core::Vec3 w = normalizeSafe3(baseDir);
  const iota::core::Vec3 ref = (std::abs(w.x) > 0.85f)
                                   ? iota::core::Vec3{0.0f, 1.0f, 0.0f}
                                   : iota::core::Vec3{1.0f, 0.0f, 0.0f};
  // u = normalize(cross(ref, w))
  const iota::core::Vec3 u = normalizeSafe3({
      ref.y * w.z - ref.z * w.y,
      ref.z * w.x - ref.x * w.z,
      ref.x * w.y - ref.y * w.x,
  });
  // v = cross(w, u)
  const iota::core::Vec3 v{
      w.y * u.z - w.z * u.y,
      w.z * u.x - w.x * u.z,
      w.x * u.y - w.y * u.x,
  };

  // Uniform cone angle sampling up to spreadRad
  const float cosMax = std::cos(std::clamp(spreadRad, 0.0f, kPi));
  const float cosTheta = 1.0f - rand01(rng) * (1.0f - cosMax);
  const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
  const float phi = rand01(rng) * kTwoPi;
  const float ux = std::cos(phi) * sinTheta;
  const float vy = std::sin(phi) * sinTheta;

  return normalizeSafe3({
      u.x * ux + v.x * vy + w.x * cosTheta,
      u.y * ux + v.y * vy + w.y * cosTheta,
      u.z * ux + v.z * vy + w.z * cosTheta,
  });
}

iota::core::Vec3 rotateYawPitch(iota::core::Vec3 p, float cy, float sy, float cp, float sp) noexcept {
  const float x1 = p.x * cy + p.z * sy;
  const float z1 = -p.x * sy + p.z * cy;
  const float y1 = p.y;
  return {
      x1,
      y1 * cp - z1 * sp,
      y1 * sp + z1 * cp,
  };
}

#if (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__) && !defined(__EMSCRIPTEN__)
bool hasParticleAvx2Fma() noexcept {
  static const bool supported = []() noexcept {
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
  }();
  return supported;
}

__attribute__((target("avx2,fma"))) void hashGrad8(const __m256i ix,
                                                    const __m256i iy,
                                                    const __m256i iz,
                                                    const __m256 fx,
                                                    const __m256 fy,
                                                    const __m256 fz,
                                                    const __m256 gradXLo,
                                                    const __m256 gradXHi,
                                                    const __m256 gradYLo,
                                                    const __m256 gradYHi,
                                                    const __m256 gradZLo,
                                                    const __m256 gradZHi,
                                                    __m256& outVal,
                                                    __m256& outGx,
                                                    __m256& outGy,
                                                    __m256& outGz) noexcept {
  const __m256i cA = _mm256_set1_epi32(static_cast<int>(374761393u));
  const __m256i cB = _mm256_set1_epi32(static_cast<int>(668265263u));
  const __m256i cC = _mm256_set1_epi32(static_cast<int>(2147483647u));
  const __m256i cM = _mm256_set1_epi32(static_cast<int>(1274126177u));
  const __m256i mask15 = _mm256_set1_epi32(15);

  __m256i h = _mm256_add_epi32(
      _mm256_add_epi32(_mm256_mullo_epi32(ix, cA), _mm256_mullo_epi32(iy, cB)),
      _mm256_mullo_epi32(iz, cC));
  h = _mm256_mullo_epi32(_mm256_xor_si256(h, _mm256_srli_epi32(h, 13)), cM);
  h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 16));

  const __m256i idx = _mm256_and_si256(h, mask15);
  const __m256 maskHi = _mm256_castsi256_ps(_mm256_slli_epi32(idx, 28));

  outGx = _mm256_blendv_ps(_mm256_permutevar8x32_ps(gradXLo, idx),
                           _mm256_permutevar8x32_ps(gradXHi, idx), maskHi);
  outGy = _mm256_blendv_ps(_mm256_permutevar8x32_ps(gradYLo, idx),
                           _mm256_permutevar8x32_ps(gradYHi, idx), maskHi);
  outGz = _mm256_blendv_ps(_mm256_permutevar8x32_ps(gradZLo, idx),
                           _mm256_permutevar8x32_ps(gradZHi, idx), maskHi);

  outVal = _mm256_fmadd_ps(outGx, fx, _mm256_fmadd_ps(outGy, fy, _mm256_mul_ps(outGz, fz)));
}

__attribute__((target("avx2,fma"))) inline __m256 smooth5Avx2(__m256 t, __m256 c6, __m256 cm15, __m256 c10) noexcept {
  const __m256 t2 = _mm256_mul_ps(t, t);
  const __m256 poly = _mm256_fmadd_ps(t, _mm256_fmadd_ps(t, c6, cm15), c10);
  return _mm256_mul_ps(_mm256_mul_ps(t2, t), poly);
}

__attribute__((target("avx2,fma"))) inline __m256 smooth5DerivAvx2(__m256 t, __m256 tMinus1, __m256 c30) noexcept {
  const __m256 t2 = _mm256_mul_ps(t, t);
  const __m256 u2 = _mm256_mul_ps(tMinus1, tMinus1);
  return _mm256_mul_ps(c30, _mm256_mul_ps(t2, u2));
}

__attribute__((target("avx2,fma"))) void gradientNoise3DDeriv8(__m256 x,
                                                               __m256 y,
                                                               __m256 z,
                                                               const __m256 gradXLo,
                                                               const __m256 gradXHi,
                                                               const __m256 gradYLo,
                                                               const __m256 gradYHi,
                                                               const __m256 gradZLo,
                                                               const __m256 gradZHi,
                                                               __m256& outDx,
                                                               __m256& outDy,
                                                               __m256& outDz) noexcept {
  const __m256 fxFloor = _mm256_floor_ps(x);
  const __m256 fyFloor = _mm256_floor_ps(y);
  const __m256 fzFloor = _mm256_floor_ps(z);
  const __m256i ix = _mm256_cvttps_epi32(fxFloor);
  const __m256i iy = _mm256_cvttps_epi32(fyFloor);
  const __m256i iz = _mm256_cvttps_epi32(fzFloor);
  const __m256i oneI = _mm256_set1_epi32(1);
  const __m256i ix1 = _mm256_add_epi32(ix, oneI);
  const __m256i iy1 = _mm256_add_epi32(iy, oneI);
  const __m256i iz1 = _mm256_add_epi32(iz, oneI);

  const __m256 oneF = _mm256_set1_ps(1.0f);
  const __m256 fx = _mm256_sub_ps(x, fxFloor);
  const __m256 fy = _mm256_sub_ps(y, fyFloor);
  const __m256 fz = _mm256_sub_ps(z, fzFloor);
  const __m256 fx1 = _mm256_sub_ps(fx, oneF);
  const __m256 fy1 = _mm256_sub_ps(fy, oneF);
  const __m256 fz1 = _mm256_sub_ps(fz, oneF);

  const __m256 c6 = _mm256_set1_ps(6.0f);
  const __m256 cm15 = _mm256_set1_ps(-15.0f);
  const __m256 c10 = _mm256_set1_ps(10.0f);
  const __m256 c30 = _mm256_set1_ps(30.0f);

  const __m256 ux = smooth5Avx2(fx, c6, cm15, c10);
  const __m256 uy = smooth5Avx2(fy, c6, cm15, c10);
  const __m256 uz = smooth5Avx2(fz, c6, cm15, c10);
  const __m256 dux = smooth5DerivAvx2(fx, fx1, c30);
  const __m256 duy = smooth5DerivAvx2(fy, fy1, c30);
  const __m256 duz = smooth5DerivAvx2(fz, fz1, c30);

  __m256 v000, gx000, gy000, gz000, v100, gx100, gy100, gz100;
  __m256 v010, gx010, gy010, gz010, v110, gx110, gy110, gz110;
  __m256 v001, gx001, gy001, gz001, v101, gx101, gy101, gz101;
  __m256 v011, gx011, gy011, gz011, v111, gx111, gy111, gz111;

  hashGrad8(ix,  iy,  iz,  fx,  fy,  fz,  gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v000, gx000, gy000, gz000);
  hashGrad8(ix1, iy,  iz,  fx1, fy,  fz,  gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v100, gx100, gy100, gz100);
  hashGrad8(ix,  iy1, iz,  fx,  fy1, fz,  gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v010, gx010, gy010, gz010);
  hashGrad8(ix1, iy1, iz,  fx1, fy1, fz,  gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v110, gx110, gy110, gz110);
  hashGrad8(ix,  iy,  iz1, fx,  fy,  fz1, gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v001, gx001, gy001, gz001);
  hashGrad8(ix1, iy,  iz1, fx1, fy,  fz1, gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v101, gx101, gy101, gz101);
  hashGrad8(ix,  iy1, iz1, fx,  fy1, fz1, gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v011, gx011, gy011, gz011);
  hashGrad8(ix1, iy1, iz1, fx1, fy1, fz1, gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, v111, gx111, gy111, gz111);

  const __m256 x00 = _mm256_fmadd_ps(_mm256_sub_ps(v100, v000), ux, v000);
  const __m256 x10 = _mm256_fmadd_ps(_mm256_sub_ps(v110, v010), ux, v010);
  const __m256 x01 = _mm256_fmadd_ps(_mm256_sub_ps(v101, v001), ux, v001);
  const __m256 x11 = _mm256_fmadd_ps(_mm256_sub_ps(v111, v011), ux, v011);

  const __m256 dx00_dx = _mm256_fmadd_ps(_mm256_sub_ps(v100, v000), dux,
                                         _mm256_fmadd_ps(_mm256_sub_ps(gx100, gx000), ux, gx000));
  const __m256 dx10_dx = _mm256_fmadd_ps(_mm256_sub_ps(v110, v010), dux,
                                         _mm256_fmadd_ps(_mm256_sub_ps(gx110, gx010), ux, gx010));
  const __m256 dx01_dx = _mm256_fmadd_ps(_mm256_sub_ps(v101, v001), dux,
                                         _mm256_fmadd_ps(_mm256_sub_ps(gx101, gx001), ux, gx001));
  const __m256 dx11_dx = _mm256_fmadd_ps(_mm256_sub_ps(v111, v011), dux,
                                         _mm256_fmadd_ps(_mm256_sub_ps(gx111, gx011), ux, gx011));

  const __m256 dx00_dy = _mm256_fmadd_ps(_mm256_sub_ps(gy100, gy000), ux, gy000);
  const __m256 dx10_dy = _mm256_fmadd_ps(_mm256_sub_ps(gy110, gy010), ux, gy010);
  const __m256 dx01_dy = _mm256_fmadd_ps(_mm256_sub_ps(gy101, gy001), ux, gy001);
  const __m256 dx11_dy = _mm256_fmadd_ps(_mm256_sub_ps(gy111, gy011), ux, gy011);

  const __m256 dx00_dz = _mm256_fmadd_ps(_mm256_sub_ps(gz100, gz000), ux, gz000);
  const __m256 dx10_dz = _mm256_fmadd_ps(_mm256_sub_ps(gz110, gz010), ux, gz010);
  const __m256 dx01_dz = _mm256_fmadd_ps(_mm256_sub_ps(gz101, gz001), ux, gz001);
  const __m256 dx11_dz = _mm256_fmadd_ps(_mm256_sub_ps(gz111, gz011), ux, gz011);

  const __m256 y0 = _mm256_fmadd_ps(_mm256_sub_ps(x10, x00), uy, x00);
  const __m256 y1 = _mm256_fmadd_ps(_mm256_sub_ps(x11, x01), uy, x01);

  const __m256 dy0_dx = _mm256_fmadd_ps(_mm256_sub_ps(dx10_dx, dx00_dx), uy, dx00_dx);
  const __m256 dy1_dx = _mm256_fmadd_ps(_mm256_sub_ps(dx11_dx, dx01_dx), uy, dx01_dx);

  const __m256 dy0_dy = _mm256_fmadd_ps(_mm256_sub_ps(x10, x00), duy,
                                        _mm256_fmadd_ps(_mm256_sub_ps(dx10_dy, dx00_dy), uy, dx00_dy));
  const __m256 dy1_dy = _mm256_fmadd_ps(_mm256_sub_ps(x11, x01), duy,
                                        _mm256_fmadd_ps(_mm256_sub_ps(dx11_dy, dx01_dy), uy, dx01_dy));

  const __m256 dy0_dz = _mm256_fmadd_ps(_mm256_sub_ps(dx10_dz, dx00_dz), uy, dx00_dz);
  const __m256 dy1_dz = _mm256_fmadd_ps(_mm256_sub_ps(dx11_dz, dx01_dz), uy, dx01_dz);

  outDx = _mm256_fmadd_ps(_mm256_sub_ps(dy1_dx, dy0_dx), uz, dy0_dx);
  outDy = _mm256_fmadd_ps(_mm256_sub_ps(dy1_dy, dy0_dy), uz, dy0_dy);
  outDz = _mm256_fmadd_ps(_mm256_sub_ps(y1, y0), duz,
                          _mm256_fmadd_ps(_mm256_sub_ps(dy1_dz, dy0_dz), uz, dy0_dz));
}

__attribute__((target("avx2,fma"))) void evalCurlNoise3DBatchAvx2(const float* sx,
                                                                 const float* sy,
                                                                 const float* sz,
                                                                 size_t count,
                                                                 int octaves,
                                                                 bool needPx,
                                                                 bool needPy,
                                                                 bool needPz,
                                                                 float* outCx,
                                                                 float* outCy,
                                                                 float* outCz) noexcept {
  const int oct = std::clamp(octaves, 1, 3);
  const __m256 gradXLo = _mm256_load_ps(kGradX);
  const __m256 gradXHi = _mm256_load_ps(kGradX + 8);
  const __m256 gradYLo = _mm256_load_ps(kGradY);
  const __m256 gradYHi = _mm256_load_ps(kGradY + 8);
  const __m256 gradZLo = _mm256_load_ps(kGradZ);
  const __m256 gradZHi = _mm256_load_ps(kGradZ + 8);

  const __m256 offYx = _mm256_set1_ps(31.416f);
  const __m256 offYy = _mm256_set1_ps(-17.321f);
  const __m256 offYz = _mm256_set1_ps(47.853f);
  const __m256 offZx = _mm256_set1_ps(-19.732f);
  const __m256 offZy = _mm256_set1_ps(53.197f);
  const __m256 offZz = _mm256_set1_ps(-11.415f);

  float norm = 0.0f;
  float ampTmp = 1.0f;
  for (int o = 0; o < oct; ++o) {
    norm += ampTmp;
    ampTmp *= 0.5f;
  }
  const float invNorm = (norm > 0.0f) ? (1.0f / norm) : 1.0f;
  const __m256 vInvNorm = _mm256_set1_ps(invNorm);

  size_t k = 0;
  for (; k + 8 <= count; k += 8) {
    const __m256 vx = _mm256_loadu_ps(sx + k);
    const __m256 vy = _mm256_loadu_ps(sy + k);
    const __m256 vz = _mm256_loadu_ps(sz + k);
    __m256 accX = _mm256_setzero_ps();
    __m256 accY = _mm256_setzero_ps();
    __m256 accZ = _mm256_setzero_ps();
    float amp = 1.0f;
    float freq = 1.0f;
    for (int o = 0; o < oct; ++o) {
      const __m256 vFreq = _mm256_set1_ps(freq);
      const __m256 vScale = _mm256_set1_ps(amp * freq);
      const __m256 px = _mm256_mul_ps(vx, vFreq);
      const __m256 py = _mm256_mul_ps(vy, vFreq);
      const __m256 pz = _mm256_mul_ps(vz, vFreq);

      __m256 dPx_x = _mm256_setzero_ps(), dPx_y = _mm256_setzero_ps(), dPx_z = _mm256_setzero_ps();
      __m256 dPy_x = _mm256_setzero_ps(), dPy_y = _mm256_setzero_ps(), dPy_z = _mm256_setzero_ps();
      __m256 dPz_x = _mm256_setzero_ps(), dPz_y = _mm256_setzero_ps(), dPz_z = _mm256_setzero_ps();
      if (needPx) {
        gradientNoise3DDeriv8(px, py, pz, gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, dPx_x, dPx_y, dPx_z);
      }
      if (needPy) {
        gradientNoise3DDeriv8(_mm256_add_ps(px, offYx), _mm256_add_ps(py, offYy), _mm256_add_ps(pz, offYz),
                              gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, dPy_x, dPy_y, dPy_z);
      }
      if (needPz) {
        gradientNoise3DDeriv8(_mm256_add_ps(px, offZx), _mm256_add_ps(py, offZy), _mm256_add_ps(pz, offZz),
                              gradXLo, gradXHi, gradYLo, gradYHi, gradZLo, gradZHi, dPz_x, dPz_y, dPz_z);
      }
      accX = _mm256_fmadd_ps(_mm256_sub_ps(dPz_y, dPy_z), vScale, accX);
      accY = _mm256_fmadd_ps(_mm256_sub_ps(dPx_z, dPz_x), vScale, accY);
      accZ = _mm256_fmadd_ps(_mm256_sub_ps(dPy_x, dPx_y), vScale, accZ);

      amp *= 0.5f;
      freq *= 2.03f;
    }
    _mm256_storeu_ps(outCx + k, _mm256_mul_ps(accX, vInvNorm));
    _mm256_storeu_ps(outCy + k, _mm256_mul_ps(accY, vInvNorm));
    _mm256_storeu_ps(outCz + k, _mm256_mul_ps(accZ, vInvNorm));
  }

  for (; k < count; ++k) {
    iota::core::Vec3 curlAcc{};
    float amp = 1.0f;
    float freq = 1.0f;
    for (int o = 0; o < oct; ++o) {
      const float px = sx[k] * freq;
      const float py = sy[k] * freq;
      const float pz = sz[k] * freq;
      const NoiseDeriv3D dPx = needPx ? gradientNoise3DDeriv(px, py, pz) : NoiseDeriv3D{};
      const NoiseDeriv3D dPy = needPy ? gradientNoise3DDeriv(px + 31.416f, py - 17.321f, pz + 47.853f) : NoiseDeriv3D{};
      const NoiseDeriv3D dPz = needPz ? gradientNoise3DDeriv(px - 19.732f, py + 53.197f, pz - 11.415f) : NoiseDeriv3D{};
      const float scale = amp * freq;
      curlAcc.x += (dPz.dy - dPy.dz) * scale;
      curlAcc.y += (dPx.dz - dPz.dx) * scale;
      curlAcc.z += (dPy.dx - dPx.dy) * scale;
      amp *= 0.5f;
      freq *= 2.03f;
    }
    outCx[k] = curlAcc.x * invNorm;
    outCy[k] = curlAcc.y * invNorm;
    outCz[k] = curlAcc.z * invNorm;
  }
}
#endif

[[maybe_unused]] void evalCurlNoise3DBatchScalar(const float* sx,
                                                const float* sy,
                                                const float* sz,
                                                size_t count,
                                                int octaves,
                                                bool needPx,
                                                bool needPy,
                                                bool needPz,
                                                float* outCx,
                                                float* outCy,
                                                float* outCz) noexcept {
  const int oct = std::clamp(octaves, 1, 3);
  float norm = 0.0f;
  float ampTmp = 1.0f;
  for (int o = 0; o < oct; ++o) {
    norm += ampTmp;
    ampTmp *= 0.5f;
  }
  const float invNorm = (norm > 0.0f) ? (1.0f / norm) : 1.0f;

  for (size_t k = 0; k < count; ++k) {
    iota::core::Vec3 curlAcc{};
    float amp = 1.0f;
    float freq = 1.0f;
    for (int o = 0; o < oct; ++o) {
      const float px = sx[k] * freq;
      const float py = sy[k] * freq;
      const float pz = sz[k] * freq;
      const NoiseDeriv3D dPx = needPx ? gradientNoise3DDeriv(px, py, pz) : NoiseDeriv3D{};
      const NoiseDeriv3D dPy = needPy ? gradientNoise3DDeriv(px + 31.416f, py - 17.321f, pz + 47.853f) : NoiseDeriv3D{};
      const NoiseDeriv3D dPz = needPz ? gradientNoise3DDeriv(px - 19.732f, py + 53.197f, pz - 11.415f) : NoiseDeriv3D{};
      const float scale = amp * freq;
      curlAcc.x += (dPz.dy - dPy.dz) * scale;
      curlAcc.y += (dPx.dz - dPz.dx) * scale;
      curlAcc.z += (dPy.dx - dPx.dy) * scale;
      amp *= 0.5f;
      freq *= 2.03f;
    }
    outCx[k] = curlAcc.x * invNorm;
    outCy[k] = curlAcc.y * invNorm;
    outCz[k] = curlAcc.z * invNorm;
  }
}

void evalCurlNoise3DBatch(const float* sx,
                          const float* sy,
                          const float* sz,
                          size_t count,
                          int octaves,
                          bool needPx,
                          bool needPy,
                          bool needPz,
                          float* outCx,
                          float* outCy,
                          float* outCz) noexcept {
#if (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__) && !defined(__EMSCRIPTEN__)
  if (hasParticleAvx2Fma()) {
    evalCurlNoise3DBatchAvx2(sx, sy, sz, count, octaves, needPx, needPy, needPz, outCx, outCy, outCz);
    return;
  }
#endif
  evalCurlNoise3DBatchScalar(sx, sy, sz, count, octaves, needPx, needPy, needPz, outCx, outCy, outCz);
}

}  // namespace

void ParticleSystem::ParticleSoA::clear() noexcept {
  x.clear(); y.clear(); z.clear();
  vx.clear(); vy.clear(); vz.clear();
  age.clear(); maxAge.clear();
  turbSizeMod.clear(); turbAlphaMod.clear();
  sizeRand.clear(); endSizeRand.clear(); opacityRand.clear(); hueShift.clear();
  rotation.clear(); spinSpeed.clear();
  waveFreq.clear(); waveMag.clear(); wavePhase.clear();
  orbitPhase.clear();
  orbitAxisUx.clear(); orbitAxisUy.clear(); orbitAxisUz.clear();
  orbitAxisVx.clear(); orbitAxisVy.clear(); orbitAxisVz.clear();
  auxAccum.clear();
  customAbgr.clear();
  flags.clear();
}

void ParticleSystem::ParticleSoA::reserve(size_t cap) {
  x.reserve(cap); y.reserve(cap); z.reserve(cap);
  vx.reserve(cap); vy.reserve(cap); vz.reserve(cap);
  age.reserve(cap); maxAge.reserve(cap);
  turbSizeMod.reserve(cap); turbAlphaMod.reserve(cap);
  sizeRand.reserve(cap); endSizeRand.reserve(cap); opacityRand.reserve(cap); hueShift.reserve(cap);
  rotation.reserve(cap); spinSpeed.reserve(cap);
  waveFreq.reserve(cap); waveMag.reserve(cap); wavePhase.reserve(cap);
  orbitPhase.reserve(cap);
  orbitAxisUx.reserve(cap); orbitAxisUy.reserve(cap); orbitAxisUz.reserve(cap);
  orbitAxisVx.reserve(cap); orbitAxisVy.reserve(cap); orbitAxisVz.reserve(cap);
  auxAccum.reserve(cap);
  customAbgr.reserve(cap);
  flags.reserve(cap);
}

void ParticleSystem::ParticleSoA::resize(size_t count) {
  x.resize(count); y.resize(count); z.resize(count);
  vx.resize(count); vy.resize(count); vz.resize(count);
  age.resize(count); maxAge.resize(count);
  turbSizeMod.resize(count); turbAlphaMod.resize(count);
  sizeRand.resize(count); endSizeRand.resize(count); opacityRand.resize(count); hueShift.resize(count);
  rotation.resize(count); spinSpeed.resize(count);
  waveFreq.resize(count); waveMag.resize(count); wavePhase.resize(count);
  orbitPhase.resize(count);
  orbitAxisUx.resize(count); orbitAxisUy.resize(count); orbitAxisUz.resize(count);
  orbitAxisVx.resize(count); orbitAxisVy.resize(count); orbitAxisVz.resize(count);
  auxAccum.resize(count);
  customAbgr.resize(count);
  flags.resize(count);
}

void ParticleSystem::ParticleSoA::pushBack(const Particle& pt) {
  x.push_back(pt.x); y.push_back(pt.y); z.push_back(pt.z);
  vx.push_back(pt.vx); vy.push_back(pt.vy); vz.push_back(pt.vz);
  age.push_back(pt.age); maxAge.push_back(pt.maxAge);
  turbSizeMod.push_back(pt.turbSizeMod); turbAlphaMod.push_back(pt.turbAlphaMod);
  sizeRand.push_back(pt.sizeRand); endSizeRand.push_back(pt.endSizeRand);
  opacityRand.push_back(pt.opacityRand); hueShift.push_back(pt.hueShift);
  rotation.push_back(pt.rotation); spinSpeed.push_back(pt.spinSpeed);
  waveFreq.push_back(pt.waveFreq); waveMag.push_back(pt.waveMag); wavePhase.push_back(pt.wavePhase);
  orbitPhase.push_back(pt.orbitPhase);
  orbitAxisUx.push_back(pt.orbitAxisU.x); orbitAxisUy.push_back(pt.orbitAxisU.y); orbitAxisUz.push_back(pt.orbitAxisU.z);
  orbitAxisVx.push_back(pt.orbitAxisV.x); orbitAxisVy.push_back(pt.orbitAxisV.y); orbitAxisVz.push_back(pt.orbitAxisV.z);
  auxAccum.push_back(pt.auxAccum);
  customAbgr.push_back(pt.customAbgr);
  const uint8_t f = (pt.isAux ? kFlagIsAux : 0u) | (pt.hasCustomColor ? kFlagHasCustomColor : 0u);
  flags.push_back(f);
}

void ParticleSystem::ParticleSoA::appendRange(const ParticleSoA& src, size_t count) {
  if (count == 0) return;
  const auto n = static_cast<std::ptrdiff_t>(count);
  auto appF = [n](std::vector<float>& dst, const std::vector<float>& s) {
    dst.insert(dst.end(), s.begin(), s.begin() + n);
  };
  appF(x, src.x); appF(y, src.y); appF(z, src.z);
  appF(vx, src.vx); appF(vy, src.vy); appF(vz, src.vz);
  appF(age, src.age); appF(maxAge, src.maxAge);
  appF(turbSizeMod, src.turbSizeMod); appF(turbAlphaMod, src.turbAlphaMod);
  appF(sizeRand, src.sizeRand); appF(endSizeRand, src.endSizeRand);
  appF(opacityRand, src.opacityRand); appF(hueShift, src.hueShift);
  appF(rotation, src.rotation); appF(spinSpeed, src.spinSpeed);
  appF(waveFreq, src.waveFreq); appF(waveMag, src.waveMag); appF(wavePhase, src.wavePhase);
  appF(orbitPhase, src.orbitPhase);
  appF(orbitAxisUx, src.orbitAxisUx); appF(orbitAxisUy, src.orbitAxisUy); appF(orbitAxisUz, src.orbitAxisUz);
  appF(orbitAxisVx, src.orbitAxisVx); appF(orbitAxisVy, src.orbitAxisVy); appF(orbitAxisVz, src.orbitAxisVz);
  appF(auxAccum, src.auxAccum);
  customAbgr.insert(customAbgr.end(), src.customAbgr.begin(), src.customAbgr.begin() + n);
  flags.insert(flags.end(), src.flags.begin(), src.flags.begin() + n);
}

void ParticleSystem::ParticleSoA::swapAndPop(size_t i) noexcept {
  const size_t last = x.size() - 1u;
  if (i < last) {
    x[i] = x[last]; y[i] = y[last]; z[i] = z[last];
    vx[i] = vx[last]; vy[i] = vy[last]; vz[i] = vz[last];
    age[i] = age[last]; maxAge[i] = maxAge[last];
    turbSizeMod[i] = turbSizeMod[last]; turbAlphaMod[i] = turbAlphaMod[last];
    sizeRand[i] = sizeRand[last]; endSizeRand[i] = endSizeRand[last];
    opacityRand[i] = opacityRand[last]; hueShift[i] = hueShift[last];
    rotation[i] = rotation[last]; spinSpeed[i] = spinSpeed[last];
    waveFreq[i] = waveFreq[last]; waveMag[i] = waveMag[last]; wavePhase[i] = wavePhase[last];
    orbitPhase[i] = orbitPhase[last];
    orbitAxisUx[i] = orbitAxisUx[last]; orbitAxisUy[i] = orbitAxisUy[last]; orbitAxisUz[i] = orbitAxisUz[last];
    orbitAxisVx[i] = orbitAxisVx[last]; orbitAxisVy[i] = orbitAxisVy[last]; orbitAxisVz[i] = orbitAxisVz[last];
    auxAccum[i] = auxAccum[last];
    customAbgr[i] = customAbgr[last];
    flags[i] = flags[last];
  }
  x.pop_back(); y.pop_back(); z.pop_back();
  vx.pop_back(); vy.pop_back(); vz.pop_back();
  age.pop_back(); maxAge.pop_back();
  turbSizeMod.pop_back(); turbAlphaMod.pop_back();
  sizeRand.pop_back(); endSizeRand.pop_back(); opacityRand.pop_back(); hueShift.pop_back();
  rotation.pop_back(); spinSpeed.pop_back();
  waveFreq.pop_back(); waveMag.pop_back(); wavePhase.pop_back();
  orbitPhase.pop_back();
  orbitAxisUx.pop_back(); orbitAxisUy.pop_back(); orbitAxisUz.pop_back();
  orbitAxisVx.pop_back(); orbitAxisVy.pop_back(); orbitAxisVz.pop_back();
  auxAccum.pop_back();
  customAbgr.pop_back();
  flags.pop_back();
}

ParticleSystem::Particle ParticleSystem::ParticleSoA::extract(size_t i) const noexcept {
  Particle pt;
  pt.x = x[i]; pt.y = y[i]; pt.z = z[i];
  pt.vx = vx[i]; pt.vy = vy[i]; pt.vz = vz[i];
  pt.age = age[i]; pt.maxAge = maxAge[i];
  pt.turbSizeMod = turbSizeMod[i]; pt.turbAlphaMod = turbAlphaMod[i];
  pt.sizeRand = sizeRand[i]; pt.endSizeRand = endSizeRand[i];
  pt.opacityRand = opacityRand[i]; pt.hueShift = hueShift[i];
  pt.rotation = rotation[i]; pt.spinSpeed = spinSpeed[i];
  pt.waveFreq = waveFreq[i]; pt.waveMag = waveMag[i]; pt.wavePhase = wavePhase[i];
  pt.orbitPhase = orbitPhase[i];
  pt.orbitAxisU = {orbitAxisUx[i], orbitAxisUy[i], orbitAxisUz[i]};
  pt.orbitAxisV = {orbitAxisVx[i], orbitAxisVy[i], orbitAxisVz[i]};
  pt.auxAccum = auxAccum[i];
  pt.customAbgr = customAbgr[i];
  pt.isAux = (flags[i] & kFlagIsAux) != 0;
  pt.hasCustomColor = (flags[i] & kFlagHasCustomColor) != 0;
  return pt;
}

ParticleEmitterType particleEmitterTypeFromString(std::string_view s) noexcept {
  if (eqCI(s, "HorizontalLine")) return ParticleEmitterType::HorizontalLine;
  if (eqCI(s, "Point")) return ParticleEmitterType::Point;
  if (eqCI(s, "Box3D")) return ParticleEmitterType::Box3D;
  if (eqCI(s, "Sphere")) return ParticleEmitterType::Sphere;
  if (eqCI(s, "Ring")) return ParticleEmitterType::Ring;
  if (eqCI(s, "Grid")) return ParticleEmitterType::Grid;
  if (eqCI(s, "LayerMask")) return ParticleEmitterType::LayerMask;
  return ParticleEmitterType::Rectangle;
}

ParticleShapeType particleShapeTypeFromString(std::string_view s) noexcept {
  if (eqCI(s, "Sphere")) return ParticleShapeType::Sphere;
  if (eqCI(s, "GlowSphere")) return ParticleShapeType::GlowSphere;
  if (eqCI(s, "Star")) return ParticleShapeType::Star;
  if (eqCI(s, "BokehRing")) return ParticleShapeType::BokehRing;
  if (eqCI(s, "Streaklet")) return ParticleShapeType::Streaklet;
  return ParticleShapeType::Sprite;
}

ParticleCurvePreset particleCurvePresetFromString(std::string_view s) noexcept {
  if (eqCI(s, "FadeInOut")) return ParticleCurvePreset::FadeInOut;
  if (eqCI(s, "EaseOut")) return ParticleCurvePreset::EaseOut;
  if (eqCI(s, "EaseIn")) return ParticleCurvePreset::EaseIn;
  if (eqCI(s, "Pulse")) return ParticleCurvePreset::Pulse;
  if (eqCI(s, "Constant")) return ParticleCurvePreset::Constant;
  if (eqCI(s, "HoldFadeOut")) return ParticleCurvePreset::HoldFadeOut;
  return ParticleCurvePreset::Linear;
}

ParticleForceFieldType particleForceFieldFromString(std::string_view s) noexcept {
  if (eqCI(s, "Vortex")) return ParticleForceFieldType::Vortex;
  if (eqCI(s, "Attract")) return ParticleForceFieldType::Attract;
  if (eqCI(s, "Repel")) return ParticleForceFieldType::Repel;
  if (eqCI(s, "TurbulentVortex")) return ParticleForceFieldType::TurbulentVortex;
  return ParticleForceFieldType::None;
}

ParticleAuxMode particleAuxModeFromString(std::string_view s) noexcept {
  if (eqCI(s, "Continuously")) return ParticleAuxMode::Continuously;
  if (eqCI(s, "AtBounce")) return ParticleAuxMode::AtBounce;
  if (eqCI(s, "AtDeath")) return ParticleAuxMode::AtDeath;
  return ParticleAuxMode::Off;
}

float evaluateParticleCurve(ParticleCurvePreset preset, float lifeT, float fadeFrac) noexcept {
  const float t = std::clamp(lifeT, 0.0f, 1.0f);
  const float f = std::clamp(fadeFrac, 0.01f, 0.49f);
  switch (preset) {
    case ParticleCurvePreset::Constant:
      return 1.0f;
    case ParticleCurvePreset::HoldFadeOut: {
      const float tail = std::clamp(fadeFrac, 0.01f, 0.95f);
      const float startFade = 1.0f - tail;
      if (t <= startFade) return 1.0f;
      const float u = std::clamp((t - startFade) / tail, 0.0f, 1.0f);
      return 1.0f - u * u * (3.0f - 2.0f * u);
    }
    case ParticleCurvePreset::FadeInOut:
      if (t < f) return t / f;
      if (t > (1.0f - f)) return (1.0f - t) / f;
      return 1.0f;
    case ParticleCurvePreset::EaseOut:
      return 1.0f - t * t;
    case ParticleCurvePreset::EaseIn: {
      const float r = 1.0f - t;
      return 1.0f - r * r;
    }
    case ParticleCurvePreset::Pulse:
      return std::sin(t * kPi);
    case ParticleCurvePreset::Linear:
    default:
      return 1.0f - t;
  }
}

iota::core::Vec3 curlNoise3D(float x, float y, float z, int octaves) noexcept {
  const int oct = std::clamp(octaves, 1, 3);
  iota::core::Vec3 curlAcc{};
  float amp = 1.0f;
  float freq = 1.0f;
  float norm = 0.0f;
  for (int o = 0; o < oct; ++o) {
    const float px = x * freq;
    const float py = y * freq;
    const float pz = z * freq;
    const auto dPx = gradientNoise3DDeriv(px, py, pz);
    const auto dPy = gradientNoise3DDeriv(px + 31.416f, py - 17.321f, pz + 47.853f);
    const auto dPz = gradientNoise3DDeriv(px - 19.732f, py + 53.197f, pz - 11.415f);
    const float scale = amp * freq;
    curlAcc.x += (dPz.dy - dPy.dz) * scale;
    curlAcc.y += (dPx.dz - dPz.dx) * scale;
    curlAcc.z += (dPy.dx - dPx.dy) * scale;
    norm += amp;
    amp *= 0.5f;
    freq *= 2.03f;
  }
  const float inv = norm > 0.0f ? (1.0f / norm) : 1.0f;
  return curlAcc * inv;
}

void ParticleSystem::reset() noexcept {
  rng_ = 1337u;
  spawnAccum_ = 0.0f;
  simTime_ = 0.0f;
  gridCursor_ = 0;
  prevEmitterCenter_ = {};
  hasPrevEmitterPos_ = false;
  preRunDone_ = false;
  auxCount_ = 0;
  particles_.clear();
  pendingAux_.clear();
}

void ParticleSystem::spawnPrimary(const ParticleSimConfig& cfg,
                                  const iota::core::RectF& emitterRect,
                                  iota::core::Vec2 emitterVel,
                                  std::span<const EmitterSamplePoint> layerSamples) {
  const int maxCap = std::clamp(cfg.maxParticles, 1, 50000);
  if (static_cast<int>(particles_.size()) >= maxCap) {
    return;
  }

  Particle pt;
  const float baseLife = std::clamp(cfg.lifetime, 0.05f, 30.0f);
  const float lifeRandAmt = std::clamp(cfg.lifetimeRandom, 0.0f, 0.95f);
  pt.maxAge = std::max(0.05f, baseLife * (1.0f + randSym(rng_) * lifeRandAmt));
  pt.sizeRand = rand01(rng_);
  pt.endSizeRand = rand01(rng_);
  pt.opacityRand = rand01(rng_);
  pt.hueShift = randSym(rng_) * std::clamp(cfg.colorRandomHue, 0.0f, 1.0f) * 0.5f;
  pt.rotation = cfg.initialRotationRandom ? (rand01(rng_) * kTwoPi) : 0.0f;
  pt.spinSpeed = (cfg.spinSpeedDeg + randSym(rng_) * cfg.spinRandomDeg) * (kPi / 180.0f);
  pt.waveFreq = cfg.sideSineWaveFreq + cfg.sideSineWaveFreqRandom * randSym(rng_) * 0.5f;
  pt.waveMag = cfg.sideSineWaveMag + cfg.sideSineWaveMagRandom * randSym(rng_) * 0.5f;
  pt.wavePhase = rand01(rng_) * kTwoPi;
  if (cfg.orbitalSpinAmp > 1e-4f) {
    const float cz = randSym(rng_);
    const float phi = rand01(rng_) * kTwoPi;
    const float rxy = std::sqrt(std::max(0.0f, 1.0f - cz * cz));
    const iota::core::Vec3 n{rxy * std::cos(phi), rxy * std::sin(phi), cz};
    const iota::core::Vec3 ref = (std::abs(n.x) > 0.85f)
                                     ? iota::core::Vec3{0.0f, 1.0f, 0.0f}
                                     : iota::core::Vec3{1.0f, 0.0f, 0.0f};
    pt.orbitAxisU = normalizeSafe3({
        ref.y * n.z - ref.z * n.y,
        ref.z * n.x - ref.x * n.z,
        ref.x * n.y - ref.y * n.x,
    });
    pt.orbitAxisV = normalizeSafe3({
        n.y * pt.orbitAxisU.z - n.z * pt.orbitAxisU.y,
        n.z * pt.orbitAxisU.x - n.x * pt.orbitAxisU.z,
        n.x * pt.orbitAxisU.y - n.y * pt.orbitAxisU.x,
    });
    pt.orbitPhase = rand01(rng_) * kTwoPi;
  }

  const float cx = emitterRect.centerX();
  const float cy = emitterRect.centerY();
  const float halfW = std::max(1.0f, emitterRect.width() * 0.5f);
  const float halfH = std::max(1.0f, emitterRect.height() * 0.5f);
  const float depthSpan = (cfg.emitterSizeZ > 1e-3f) ? cfg.emitterSizeZ : cfg.perspectiveDepth;
  const float halfZ = (depthSpan > 1e-3f) ? (depthSpan * 0.5f) : (std::min(halfW, halfH) * 0.5f);

  auto legacyZ = [&]() -> float {
    if (cfg.emitterSizeZ > 1e-3f) return randSym(rng_) * (cfg.emitterSizeZ * 0.5f);
    return (cfg.perspectiveDepth > 0.0f) ? (rand01(rng_) * cfg.perspectiveDepth) : 0.0f;
  };

  switch (cfg.emitterType) {
    case ParticleEmitterType::Point: {
      pt.x = cx;
      pt.y = cy;
      pt.z = 0.0f;
      break;
    }
    case ParticleEmitterType::HorizontalLine: {
      pt.x = emitterRect.left + rand01(rng_) * emitterRect.width();
      pt.y = cy;
      pt.z = legacyZ();
      break;
    }
    case ParticleEmitterType::Box3D: {
      pt.x = cx + randSym(rng_) * halfW;
      pt.y = cy + randSym(rng_) * halfH;
      pt.z = randSym(rng_) * halfZ;
      break;
    }
    case ParticleEmitterType::Sphere: {
      const float cz = randSym(rng_);
      const float phi = rand01(rng_) * kTwoPi;
      const float rxy = std::sqrt(std::max(0.0f, 1.0f - cz * cz));
      const float rad = std::cbrt(rand01(rng_));
      pt.x = cx + rxy * std::cos(phi) * rad * halfW;
      pt.y = cy + rxy * std::sin(phi) * rad * halfH;
      pt.z = cz * rad * halfZ;
      break;
    }
    case ParticleEmitterType::Ring: {
      const float ang = rand01(rng_) * kTwoPi;
      const float rFrac = std::clamp(cfg.ringRadiusFrac, 0.05f, 2.0f) * (0.94f + 0.12f * rand01(rng_));
      pt.x = cx + std::cos(ang) * halfW * rFrac;
      pt.y = cy + std::sin(ang) * halfH * rFrac;
      pt.z = randSym(rng_) * (depthSpan > 1e-3f ? depthSpan * 0.1f : 4.0f);
      break;
    }
    case ParticleEmitterType::Grid: {
      const int gx = std::max(1, cfg.gridCountX);
      const int gy = std::max(1, cfg.gridCountY);
      const uint32_t idx = gridCursor_++ % static_cast<uint32_t>(gx * gy);
      const int ix = static_cast<int>(idx % static_cast<uint32_t>(gx));
      const int iy = static_cast<int>(idx / static_cast<uint32_t>(gx));
      const float fx = (gx > 1) ? (static_cast<float>(ix) / static_cast<float>(gx - 1)) : 0.5f;
      const float fy = (gy > 1) ? (static_cast<float>(iy) / static_cast<float>(gy - 1)) : 0.5f;
      pt.x = emitterRect.left + fx * emitterRect.width();
      pt.y = emitterRect.top + fy * emitterRect.height();
      pt.z = randSym(rng_) * (cfg.emitterSizeZ * 0.5f);
      break;
    }
    case ParticleEmitterType::LayerMask: {
      if (!layerSamples.empty()) {
        const size_t sIdx = static_cast<size_t>(xorshift32(rng_) % static_cast<uint32_t>(layerSamples.size()));
        const auto& s = layerSamples[sIdx];
        pt.x = emitterRect.left + s.u * emitterRect.width();
        pt.y = emitterRect.top + s.v * emitterRect.height();
        pt.z = randSym(rng_) * (depthSpan * 0.5f);
        pt.hasCustomColor = true;
        pt.customAbgr = (static_cast<uint32_t>(s.a) << 24) |
                        (static_cast<uint32_t>(s.b) << 16) |
                        (static_cast<uint32_t>(s.g) << 8) |
                        static_cast<uint32_t>(s.r);
        break;
      }
      [[fallthrough]];
    }
    case ParticleEmitterType::Rectangle:
    default: {
      pt.x = emitterRect.left + rand01(rng_) * emitterRect.width();
      pt.y = emitterRect.top + rand01(rng_) * emitterRect.height();
      pt.z = legacyZ();
      break;
    }
  }

  iota::core::Vec3 dir{
      std::cos(cfg.vectorAngleRad),
      std::sin(cfg.vectorAngleRad),
      cfg.vectorAngleZ,
  };
  bool usedRandomFullSphere = false;
  if (cfg.useRandomVector) {
    const float cz = randSym(rng_);
    const float phi = rand01(rng_) * kTwoPi;
    const float rxy = std::sqrt(std::max(0.0f, 1.0f - cz * cz));
    dir = {rxy * std::cos(phi), rxy * std::sin(phi), cz * 0.5f};
    usedRandomFullSphere = true;
  } else if (cfg.vectorRelativeToCenter &&
             cfg.emitterType != ParticleEmitterType::HorizontalLine &&
             cfg.emitterType != ParticleEmitterType::Point) {
    const iota::core::Vec3 rel{pt.x - cx, pt.y - cy, cfg.camera3DEnabled ? pt.z : 0.0f};
    const float len = std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
    if (len > 1e-3f) {
      dir = {rel.x / len, rel.y / len, rel.z / len};
    }
  } else {
    dir = normalizeSafe3(dir);
  }

  if (!usedRandomFullSphere && cfg.directionSpreadDeg > 0.05f) {
    const float spreadRad = std::clamp(cfg.directionSpreadDeg, 0.0f, 180.0f) * (kPi / 180.0f);
    dir = perturbDirectionCone(dir, spreadRad, rng_);
  }

  const float spd = cfg.speedBase + randSym(rng_) * (cfg.speedRandom * 0.5f);
  pt.vx = dir.x * spd + emitterVel.x * cfg.velocityFromMotion;
  pt.vy = dir.y * spd + emitterVel.y * cfg.velocityFromMotion;
  pt.vz = dir.z * spd;

  particles_.pushBack(pt);
}

void ParticleSystem::spawnAuxFrom(const ParticleSimConfig& cfg,
                                  const Particle& parent,
                                  float extraJitterSpeed,
                                  int maxCap,
                                  ParticleSoA& outAux) {
  if (parent.isAux || static_cast<int>(particles_.size() + outAux.size()) >= maxCap) {
    return;
  }

  Particle aux;
  aux.isAux = true;
  aux.x = parent.x;
  aux.y = parent.y;
  aux.z = parent.z;
  aux.maxAge = std::clamp(cfg.auxLifetime, 0.05f, 10.0f) * (0.85f + 0.3f * rand01(rng_));
  aux.sizeRand = parent.sizeRand;
  aux.endSizeRand = parent.endSizeRand;
  aux.hueShift = parent.hueShift;
  aux.rotation = rand01(rng_) * kTwoPi;
  aux.spinSpeed = parent.spinSpeed * 0.5f;
  aux.hasCustomColor = parent.hasCustomColor;
  aux.customAbgr = parent.customAbgr;

  const float cz = randSym(rng_);
  const float phi = rand01(rng_) * kTwoPi;
  const float rxy = std::sqrt(std::max(0.0f, 1.0f - cz * cz));
  aux.vx = parent.vx * cfg.auxVelocityScale + rxy * std::cos(phi) * extraJitterSpeed;
  aux.vy = parent.vy * cfg.auxVelocityScale + rxy * std::sin(phi) * extraJitterSpeed;
  aux.vz = parent.vz * cfg.auxVelocityScale + cz * extraJitterSpeed;

  outAux.pushBack(aux);
}

void ParticleSystem::step(const ParticleSimConfig& cfg,
                          const iota::core::RectF& emitterRect,
                          int viewW,
                          int viewH,
                          float dtSec,
                          std::span<const EmitterSamplePoint> layerSamples,
                          iota::core::ThreadPool* pool) {
  if (!preRunDone_) {
    preRunDone_ = true;
    const float warmSec = std::clamp(cfg.preRunSec, 0.0f, 10.0f);
    if (warmSec > 1e-4f) {
      constexpr float kWarmDt = 1.0f / 60.0f;
      const int steps = std::min(600, std::max(1, static_cast<int>(std::ceil(warmSec / kWarmDt))));
      for (int s = 0; s < steps; ++s) {
        stepInternal(cfg, emitterRect, viewW, viewH, kWarmDt, layerSamples, pool);
      }
    }
  }
  stepInternal(cfg, emitterRect, viewW, viewH, dtSec, layerSamples, pool);
}

void ParticleSystem::stepInternal(const ParticleSimConfig& cfg,
                                  const iota::core::RectF& emitterRect,
                                  int viewW,
                                  int viewH,
                                  float dtSec,
                                  std::span<const EmitterSamplePoint> layerSamples,
                                  iota::core::ThreadPool* pool) {
  const float wallDt = std::clamp(dtSec, 0.0f, 0.05f);
  if (wallDt <= 0.0f) {
    return;
  }

  const iota::core::Vec2 curCenter{emitterRect.centerX(), emitterRect.centerY()};
  iota::core::Vec2 emitterVel{};
  if (hasPrevEmitterPos_) {
    emitterVel = {
        (curCenter.x - prevEmitterCenter_.x) / std::max(wallDt, 1e-4f),
        (curCenter.y - prevEmitterCenter_.y) / std::max(wallDt, 1e-4f),
    };
  }
  prevEmitterCenter_ = curCenter;
  hasPrevEmitterPos_ = true;

  const float ptf = std::clamp(cfg.physicsTimeFactor, 0.0f, 30.0f);
  const float totalPhysDt = wallDt * ptf;
  const int subSteps =
      (totalPhysDt > 0.045f) ? std::min(16, static_cast<int>(std::ceil(totalPhysDt / 0.04f))) : 1;
  const float subWallDt = wallDt / static_cast<float>(subSteps);
  const float subPhysDt = totalPhysDt / static_cast<float>(subSteps);

  for (int s = 0; s < subSteps; ++s) {
    stepSubstep(cfg, emitterRect, viewW, viewH, subWallDt, subPhysDt, emitterVel, layerSamples, pool);
  }
}

void ParticleSystem::stepSubstep(const ParticleSimConfig& cfg,
                                 const iota::core::RectF& emitterRect,
                                 int viewW,
                                 int viewH,
                                 float wallDt,
                                 float physDt,
                                 iota::core::Vec2 emitterVel,
                                 std::span<const EmitterSamplePoint> layerSamples,
                                 iota::core::ThreadPool* pool) {
  (void)viewW;
  const iota::core::Vec2 curCenter{emitterRect.centerX(), emitterRect.centerY()};

  const int maxCap = std::clamp(cfg.maxParticles, 1, 50000);
  if (static_cast<int>(particles_.size()) > maxCap) {
    particles_.resize(static_cast<size_t>(maxCap));
  }

  // Primary emission rate stays anchored to wall-clock time (matching Trapcode Particular)
  const float baseRate = (cfg.particlesPerSec > 0.0f)
                             ? cfg.particlesPerSec
                             : (1.0f / std::max(0.0005f, cfg.spawnTime));
  const float emitRate = std::clamp(baseRate * std::max(0.0f, cfg.emitRateMultiplier), 0.0f, 20000.0f);
  spawnAccum_ += emitRate * wallDt;
  const int maxSpawnsThisStep = std::min(2000, maxCap);
  int spawned = 0;
  while (spawnAccum_ >= 1.0f && spawned < maxSpawnsThisStep) {
    spawnAccum_ -= 1.0f;
    if (static_cast<int>(particles_.size()) < maxCap) {
      spawnPrimary(cfg, emitterRect, emitterVel, layerSamples);
    }
    ++spawned;
  }
  if (spawnAccum_ > 10.0f) {
    spawnAccum_ = 10.0f;
  }

  if (physDt <= 0.0f) {
    return;
  }
  simTime_ += physDt;

  // Physics constants
  const float dragFactor = (cfg.airResistance > 1e-5f)
                               ? std::exp(-std::clamp(cfg.airResistance, 0.0f, 20.0f) * physDt)
                               : 1.0f;
  const float fieldRadius = std::max(20.0f, cfg.forceFieldRadius);
  const float fieldStr = cfg.forceFieldStrength;
  const float turbScale = std::max(0.05f, cfg.turbulenceScale) * 0.004f;
  const float turbTime = simTime_ * cfg.turbulenceEvolution;
  const float turbOffX = turbTime * 0.35f;
  const float turbOffY = -turbTime * 0.25f;
  const float turbOffZ = turbTime * 0.50f;
  const bool needTurbPos = std::abs(cfg.turbulenceAffectPos) > 1e-3f;
  const bool needTurbSize = std::abs(cfg.turbulenceAffectSize) > 1e-3f;
  const bool needTurbAlpha = std::abs(cfg.turbulenceAffectOpacity) > 1e-3f;
  const bool hasTurbulence = needTurbPos || needTurbSize || needTurbAlpha;
  const bool needPx = needTurbPos || needTurbAlpha;
  const bool needPy = needTurbPos || needTurbSize;
  const bool needPz = hasTurbulence;
  const bool hasOrbitalSpin = (cfg.orbitalSpinAmp > 1e-4f) && (cfg.orbitalSpinFreq > 1e-4f);
  const float floorY = std::clamp(cfg.bounceFloorY, 0.0f, 1.2f) * static_cast<float>(std::max(1, viewH));
  const float bounceRest = std::clamp(cfg.bounceRestitution, 0.0f, 1.0f);
  const float bounceFric = std::clamp(cfg.bounceFriction, 0.0f, 1.0f);
  const bool recordBounceAux = cfg.bounceEnabled && (cfg.auxMode == ParticleAuxMode::AtBounce);

  auxCount_ = 0;
  pendingAux_.clear();

  // Phase A (Serial): age progression, swap-and-pop expiry, and deterministic AtDeath RNG aux emission
  {
    size_t i = 0;
    while (i < particles_.size()) {
      const float newAge = particles_.age[i] + physDt;
      particles_.age[i] = newAge;
      if (newAge >= particles_.maxAge[i]) {
        const bool isAuxPt = (particles_.flags[i] & kFlagIsAux) != 0;
        if (!isAuxPt && cfg.auxMode == ParticleAuxMode::AtDeath) {
          const Particle copy = particles_.extract(i);
          particles_.swapAndPop(i);
          const int burst = std::clamp(cfg.auxBurstCount, 1, 32);
          for (int b = 0; b < burst; ++b) {
            spawnAuxFrom(cfg, copy, 45.0f, maxCap, pendingAux_);
          }
          continue;
        }
        particles_.swapAndPop(i);
        continue;
      }
      ++i;
    }
  }

  const size_t nLive = particles_.size();
  if (recordBounceAux) {
    scratchBounceFlags_.assign(nLive, 0u);
  }

  // Phase B (Data-parallel SoA + 8-wide AVX2 curl noise): zero RNG mutation, zero cross-particle reads
  auto stepSlice = [&](size_t start, size_t end) {
    float* px = particles_.x.data();
    float* py = particles_.y.data();
    float* pz = particles_.z.data();
    float* pvx = particles_.vx.data();
    float* pvy = particles_.vy.data();
    float* pvz = particles_.vz.data();
    const float* pAge = particles_.age.data();
    float* pTurbSize = particles_.turbSizeMod.data();
    float* pTurbAlpha = particles_.turbAlphaMod.data();
    float* pRot = particles_.rotation.data();
    const float* pSpin = particles_.spinSpeed.data();
    const float* pWaveFreq = particles_.waveFreq.data();
    const float* pWaveMag = particles_.waveMag.data();
    const float* pWavePhase = particles_.wavePhase.data();
    const float* pOrbitPhase = particles_.orbitPhase.data();
    const float* pOrbUx = particles_.orbitAxisUx.data();
    const float* pOrbUy = particles_.orbitAxisUy.data();
    const float* pOrbUz = particles_.orbitAxisUz.data();
    const float* pOrbVx = particles_.orbitAxisVx.data();
    const float* pOrbVy = particles_.orbitAxisVy.data();
    const float* pOrbVz = particles_.orbitAxisVz.data();
    const uint8_t* pFlags = particles_.flags.data();
    uint8_t* pBounceFlags = recordBounceAux ? scratchBounceFlags_.data() : nullptr;

    const float windGxDt = (cfg.wind.x + cfg.gravity.x) * physDt;
    const float windGyDt = (cfg.gravity.y + cfg.wind.y) * physDt;
    const float windGzDt = (cfg.gravityZ + cfg.wind.z) * physDt;

    constexpr size_t kMicroBatch = 256u;
    alignas(32) float sxBuf[kMicroBatch];
    alignas(32) float syBuf[kMicroBatch];
    alignas(32) float szBuf[kMicroBatch];
    alignas(32) float cxBuf[kMicroBatch];
    alignas(32) float cyBuf[kMicroBatch];
    alignas(32) float czBuf[kMicroBatch];

    for (size_t batchStart = start; batchStart < end; batchStart += kMicroBatch) {
      const size_t batchEnd = std::min(end, batchStart + kMicroBatch);
      const size_t batchLen = batchEnd - batchStart;

      for (size_t i = batchStart; i < batchEnd; ++i) {
        float xVal = px[i];
        float yVal = py[i];
        float zVal = pz[i];
        float vxVal = pvx[i];
        float vyVal = pvy[i];
        float vzVal = pvz[i];

        if (cfg.forceField != ParticleForceFieldType::None) {
          const float rx = xVal - curCenter.x;
          const float ry = yVal - curCenter.y;
          const float dist = std::sqrt(rx * rx + ry * ry);
          if (dist < fieldRadius) {
            const float falloff = 1.0f - (dist / fieldRadius);
            const float safeDist = std::max(12.0f, dist);
            const float nx = rx / safeDist;
            const float ny = ry / safeDist;
            if (cfg.forceField == ParticleForceFieldType::Vortex) {
              vxVal += (-ny * fieldStr * falloff) * physDt;
              vyVal += (nx * fieldStr * falloff) * physDt;
            } else if (cfg.forceField == ParticleForceFieldType::Attract) {
              vxVal += (-nx * fieldStr * falloff) * physDt;
              vyVal += (-ny * fieldStr * falloff) * physDt;
            } else if (cfg.forceField == ParticleForceFieldType::Repel) {
              vxVal += (nx * fieldStr * falloff) * physDt;
              vyVal += (ny * fieldStr * falloff) * physDt;
            } else if (cfg.forceField == ParticleForceFieldType::TurbulentVortex) {
              vxVal += ((-ny * 0.85f - nx * 0.35f) * fieldStr * falloff) * physDt;
              vyVal += ((nx * 0.85f - ny * 0.35f) * fieldStr * falloff) * physDt;
            }
          }
        }

        vxVal = (vxVal + windGxDt) * dragFactor;
        vyVal = (vyVal + windGyDt) * dragFactor;
        vzVal = (vzVal + windGzDt) * dragFactor;
        pvx[i] = vxVal;
        pvy[i] = vyVal;
        pvz[i] = vzVal;

        if (hasTurbulence) {
          const size_t k = i - batchStart;
          sxBuf[k] = xVal * turbScale + turbOffX;
          syBuf[k] = yVal * turbScale + turbOffY;
          szBuf[k] = zVal * turbScale + turbOffZ;
        }
      }

      if (hasTurbulence) {
        evalCurlNoise3DBatch(
            sxBuf, syBuf, szBuf, batchLen, cfg.turbulenceOctaves, needPx, needPy, needPz, cxBuf, cyBuf, czBuf);
      }

      for (size_t i = batchStart; i < batchEnd; ++i) {
        float xVal = px[i];
        float yVal = py[i];
        float zVal = pz[i];
        float vxVal = pvx[i];
        float vyVal = pvy[i];
        float vzVal = pvz[i];
        const float ageVal = pAge[i];

        iota::core::Vec3 curlVel{};
        if (hasTurbulence) {
          const size_t k = i - batchStart;
          const float uTurb = (cfg.turbulenceFadeIn > 1e-4f)
                                  ? std::clamp(ageVal / cfg.turbulenceFadeIn, 0.0f, 1.0f)
                                  : 1.0f;
          const float fadeInEnv = uTurb * uTurb * (3.0f - 2.0f * uTurb);
          const float cx = cxBuf[k];
          const float cy = cyBuf[k];
          const float cz = czBuf[k];
          curlVel = {cx * cfg.turbulenceAffectPos * fadeInEnv,
                     cy * cfg.turbulenceAffectPos * fadeInEnv,
                     cz * cfg.turbulenceAffectPos * fadeInEnv};
          pTurbSize[i] = std::max(0.05f, 1.0f + cx * cfg.turbulenceAffectSize * fadeInEnv);
          pTurbAlpha[i] = std::clamp(1.0f + cy * cfg.turbulenceAffectOpacity * fadeInEnv, 0.0f, 1.0f);
        } else {
          pTurbSize[i] = 1.0f;
          pTurbAlpha[i] = 1.0f;
        }

        iota::core::Vec3 spinVel{};
        if (hasOrbitalSpin && (pFlags[i] & kFlagIsAux) == 0u) {
          const float uSpin = (cfg.orbitalSpinFadeIn > 1e-4f)
                                  ? std::clamp(ageVal / cfg.orbitalSpinFadeIn, 0.0f, 1.0f)
                                  : 1.0f;
          const float spinFade = uSpin * uSpin * (3.0f - 2.0f * uSpin);
          const float omega = kTwoPi * cfg.orbitalSpinFreq;
          const float theta = ageVal * omega + pOrbitPhase[i];
          const float spinSpeedScale = cfg.orbitalSpinAmp * omega * spinFade;
          const float sTh = std::sin(theta);
          const float cTh = std::cos(theta);
          spinVel = {
              (-sTh * pOrbUx[i] + cTh * pOrbVx[i]) * spinSpeedScale,
              (-sTh * pOrbUy[i] + cTh * pOrbVy[i]) * spinSpeedScale,
              (-sTh * pOrbUz[i] + cTh * pOrbVz[i]) * spinSpeedScale,
          };
        }

        float waveDispX = 0.0f;
        float waveDispY = 0.0f;
        const float waveMag = pWaveMag[i];
        if (std::abs(waveMag) > 1e-4f) {
          const float lateral = std::sin(ageVal * pWaveFreq[i] * kTwoPi + pWavePhase[i]) * waveMag * 20.0f;
          const float spdLen = std::max(1e-3f, std::sqrt(vxVal * vxVal + vyVal * vyVal));
          waveDispX = (-vyVal / spdLen) * lateral;
          waveDispY = (vxVal / spdLen) * lateral;
        }

        xVal += (vxVal * cfg.overallSpeedMultiplier + curlVel.x + spinVel.x + waveDispX) * physDt;
        yVal += (vyVal * cfg.overallSpeedMultiplier + curlVel.y + spinVel.y + waveDispY) * physDt;
        zVal += (vzVal * cfg.overallSpeedMultiplier + curlVel.z + spinVel.z) * physDt;
        pRot[i] += pSpin[i] * physDt;

        if (cfg.bounceEnabled && yVal >= floorY) {
          yVal = floorY;
          if (vyVal > 0.0f) {
            vyVal = -vyVal * bounceRest;
            vxVal *= (1.0f - bounceFric);
            vzVal *= (1.0f - bounceFric);
            pvx[i] = vxVal;
            pvy[i] = vyVal;
            pvz[i] = vzVal;
            if (pBounceFlags != nullptr && (pFlags[i] & kFlagIsAux) == 0u) {
              pBounceFlags[i] = 1u;
            }
          }
        }

        px[i] = xVal;
        py[i] = yVal;
        pz[i] = zVal;
      }
    }
  };

  if (nLive > 0) {
    if (pool != nullptr && nLive >= 512u && pool->workerCount() > 0u) {
      pool->parallelFor(nLive, 256u, stepSlice);
    } else {
      stepSlice(0u, nLive);
    }
  }

  // Phase C (Serial): deterministic AtBounce & Continuous aux spawning + live aux count
  if (recordBounceAux) {
    const int burst = std::clamp(cfg.auxBurstCount, 1, 24);
    for (size_t i = 0; i < nLive; ++i) {
      if (scratchBounceFlags_[i] != 0u) {
        const Particle parent = particles_.extract(i);
        for (int b = 0; b < burst; ++b) {
          spawnAuxFrom(cfg, parent, 35.0f, maxCap, pendingAux_);
        }
      }
    }
  }

  const bool continuousAux = (cfg.auxMode == ParticleAuxMode::Continuously && cfg.auxParticlesPerSec > 0.0f);
  for (size_t i = 0; i < nLive; ++i) {
    if ((particles_.flags[i] & kFlagIsAux) != 0u) {
      ++auxCount_;
      continue;
    }
    if (continuousAux) {
      float acc = particles_.auxAccum[i] + cfg.auxParticlesPerSec * physDt;
      int auxBudget = 6;
      if (acc >= 1.0f) {
        const Particle parent = particles_.extract(i);
        while (acc >= 1.0f && auxBudget-- > 0) {
          acc -= 1.0f;
          spawnAuxFrom(cfg, parent, 12.0f, maxCap, pendingAux_);
        }
        if (acc > 6.0f) {
          acc = 6.0f;
        }
      }
      particles_.auxAccum[i] = acc;
    }
  }

  if (!pendingAux_.empty()) {
    const size_t avail = (static_cast<int>(particles_.size()) < maxCap)
                             ? static_cast<size_t>(maxCap - static_cast<int>(particles_.size()))
                             : 0u;
    const size_t toAppend = std::min(pendingAux_.size(), avail);
    if (toAppend > 0) {
      particles_.appendRange(pendingAux_, toAppend);
      auxCount_ += static_cast<int>(toAppend);
    }
    pendingAux_.clear();
  }
}

void ParticleSystem::collectDrawItems(const ParticleSimConfig& cfg,
                                      int viewW,
                                      int viewH,
                                      bool sortBackToFront) const {
  scratchDrawItems_.clear();
  if (particles_.empty() || viewW <= 0 || viewH <= 0) {
    return;
  }

  const float minDim = static_cast<float>(std::min(viewW, viewH));
  const float scalePx = cfg.particleScale * (minDim * 0.004f);
  const float fadeTimeFrac = std::clamp(cfg.fadeInAndOutTime, 0.01f, 0.49f);
  const float aspect = std::max(0.1f, cfg.sizeAspectRatio);

  const float fovRad = std::clamp(cfg.perspectiveFov, 15.0f, 170.0f) * (kPi / 180.0f);
  const float legacyFocalScale = 1.0f / std::max(0.15f, std::tan(fovRad * 0.5f));
  const float focalPx = (0.5f * minDim) * legacyFocalScale;
  const float camDist = cfg.camera3DEnabled ? std::max(40.0f, cfg.cameraDistance) : focalPx;
  const float viewCx = static_cast<float>(viewW) * 0.5f;
  const float viewCy = static_cast<float>(viewH) * 0.5f;
  const float yawRad = cfg.camera3DEnabled ? (cfg.cameraOrbitYawDeg * kPi / 180.0f) : 0.0f;
  const float pitchRad = cfg.camera3DEnabled ? (cfg.cameraOrbitPitchDeg * kPi / 180.0f) : 0.0f;
  const float cy = std::cos(yawRad);
  const float sy = std::sin(yawRad);
  const float cp = std::cos(pitchRad);
  const float sp = std::sin(pitchRad);
  const bool use3DProj = cfg.camera3DEnabled || cfg.perspectiveDepth > 0.0f;
  const float nearFade = std::max(1.0f, cfg.nearCameraFadeOutDistance);

  const size_t totalPts = particles_.size();
  scratchDrawItems_.reserve(totalPts);
  auto& items = scratchDrawItems_;

  const auto auxRgb = cfg.auxColor.toRgba();
  const float auxK = std::clamp(cfg.auxColorFromMain, 0.0f, 1.0f);
  const float invAuxK = 1.0f - auxK;
  const float auxSizeScale = std::clamp(cfg.auxSizeScale, 0.05f, 4.0f);
  const float opacityRandClamp = std::clamp(cfg.opacityRandom, 0.0f, 1.0f);
  const float sizeRandClamp = std::clamp(cfg.sizeRandom, 0.0f, 1.0f);
  const float glowMult = (cfg.shapeType == ParticleShapeType::GlowSphere && cfg.glowOpacity > 1e-4f)
                             ? std::clamp(cfg.glowSize, 1.0f, 6.0f)
                             : 1.0f;
  const bool usesCustomEndpoints =
      (std::abs(cfg.startSize - 1.0f) > 1e-3f) ||
      (std::abs(cfg.fadeInSize - 1.0f) > 1e-3f) ||
      (std::abs(cfg.endSize - 0.2f) > 1e-3f);

  for (size_t i = 0; i < totalPts; ++i) {
    const float ptx = particles_.x[i];
    const float pty = particles_.y[i];
    const float ptz = particles_.z[i];
    const float ptvx = particles_.vx[i];
    const float ptvy = particles_.vy[i];
    const float ptvz = particles_.vz[i];
    const float lifeT = std::clamp(particles_.age[i] / particles_.maxAge[i], 0.0f, 1.0f);
    const uint8_t ptFlags = particles_.flags[i];
    const bool isAuxPt = (ptFlags & kFlagIsAux) != 0u;
    const bool hasCustomColorPt = (ptFlags & kFlagHasCustomColor) != 0u;

    float sx = ptx;
    float syScreen = pty;
    float svx = ptvx;
    float svy = ptvy;
    float camZ = 0.0f;
    float perspFactor = 1.0f;
    float nearFadeFactor = 1.0f;

    if (cfg.camera3DEnabled) {
      const iota::core::Vec3 rel{ptx - viewCx, pty - viewCy, ptz};
      const iota::core::Vec3 r = rotateYawPitch(rel, cy, sy, cp, sp);
      camZ = camDist + r.z;
      if (camZ < 8.0f) {
        continue;
      }
      perspFactor = std::clamp(focalPx / camZ, 0.05f, 18.0f);
      sx = viewCx + r.x * perspFactor;
      syScreen = viewCy + r.y * perspFactor;
      const iota::core::Vec3 rv = rotateYawPitch({ptvx, ptvy, ptvz}, cy, sy, cp, sp);
      svx = rv.x * perspFactor;
      svy = rv.y * perspFactor;
      if (camZ < nearFade) {
        nearFadeFactor = std::clamp(camZ / nearFade, 0.0f, 1.0f);
      }
    } else if (cfg.perspectiveDepth > 0.0f) {
      // Legacy 2.5D depth scaling preserving anchored XY centers
      camZ = std::max(10.0f, ptz + 120.0f);
      perspFactor = std::clamp((legacyFocalScale * 180.0f) / camZ, 0.1f, 3.5f);
      if (camZ < nearFade) {
        nearFadeFactor = std::clamp(camZ / nearFade, 0.0f, 1.0f);
      }
    }

    const float opacityMul = evaluateParticleCurve(cfg.opacityOverLife, lifeT, fadeTimeFrac);

    float szCurve = 1.0f;
    if (cfg.sizeOverLife == ParticleCurvePreset::Linear || usesCustomEndpoints) {
      if (cfg.sizeOverLife == ParticleCurvePreset::Linear) {
        const float effectiveEnd = cfg.endSize + cfg.endSizeRandom * (particles_.endSizeRand[i] - 0.5f) +
                                   (use3DProj ? (std::max(0.0f, ptz) * 0.002f * cfg.endSizeZFactor) : 0.0f);
        szCurve = (lifeT < fadeTimeFrac)
                      ? (cfg.startSize + (cfg.fadeInSize - cfg.startSize) * (lifeT / fadeTimeFrac))
                      : (cfg.fadeInSize + (effectiveEnd - cfg.fadeInSize) *
                                              ((lifeT - fadeTimeFrac) / (1.0f - fadeTimeFrac)));
      } else {
        szCurve = cfg.fadeInSize * evaluateParticleCurve(cfg.sizeOverLife, lifeT, fadeTimeFrac);
      }
    } else {
      szCurve = cfg.fadeInSize * evaluateParticleCurve(cfg.sizeOverLife, lifeT, fadeTimeFrac);
    }

    const float sizeJitter = std::max(0.05f, 1.0f + sizeRandClamp * (particles_.sizeRand[i] * 2.0f - 1.0f));
    szCurve = std::max(0.01f, szCurve * sizeJitter * particles_.turbSizeMod[i]);
    if (isAuxPt) {
      szCurve *= auxSizeScale;
    }

    float coc = 0.0f;
    float dofAlphaAtten = 1.0f;
    if (cfg.dofEnabled && use3DProj) {
      const float cocRaw = (std::abs(camZ - cfg.dofFocusDist) / std::max(25.0f, cfg.dofFocusDist)) *
                           std::clamp(cfg.dofAperture, 0.0f, 3.0f);
      coc = std::clamp(cocRaw, 0.0f, std::clamp(cfg.dofMaxBlur, 0.0f, 1.0f));
      if (coc > 0.01f) {
        dofAlphaAtten = 1.0f / (1.0f + coc * coc * 2.2f);
      }
    }

    iota::core::ColorHslaNorm hsla;
    if (cfg.useMidColor) {
      if (lifeT < 0.5f) {
        hsla = iota::core::ColorHslaNorm::lerp(cfg.colorFrom, cfg.colorMid, lifeT * 2.0f);
      } else {
        hsla = iota::core::ColorHslaNorm::lerp(cfg.colorMid, cfg.colorTo, (lifeT - 0.5f) * 2.0f);
      }
    } else {
      hsla = iota::core::ColorHslaNorm::lerp(cfg.colorFrom, cfg.colorTo, lifeT);
    }
    const float hueShift = particles_.hueShift[i];
    if (std::abs(hueShift) > 1e-4f) {
      const float hs = hsla.h + hueShift + 1.0f;
      hsla.h = hs - std::floor(hs);
    }
    auto col = hsla.toRgba();

    if (hasCustomColorPt) {
      const uint32_t abgr = particles_.customAbgr[i];
      const uint8_t cr = static_cast<uint8_t>(abgr & 0xFFu);
      const uint8_t cg = static_cast<uint8_t>((abgr >> 8) & 0xFFu);
      const uint8_t cb = static_cast<uint8_t>((abgr >> 16) & 0xFFu);
      col.r = static_cast<uint8_t>((static_cast<uint32_t>(col.r) * cr) / 255u);
      col.g = static_cast<uint8_t>((static_cast<uint32_t>(col.g) * cg) / 255u);
      col.b = static_cast<uint8_t>((static_cast<uint32_t>(col.b) * cb) / 255u);
    }
    if (isAuxPt) {
      col.r = static_cast<uint8_t>(static_cast<float>(auxRgb.r) * invAuxK + static_cast<float>(col.r) * auxK + 0.5f);
      col.g = static_cast<uint8_t>(static_cast<float>(auxRgb.g) * invAuxK + static_cast<float>(col.g) * auxK + 0.5f);
      col.b = static_cast<uint8_t>(static_cast<float>(auxRgb.b) * invAuxK + static_cast<float>(col.b) * auxK + 0.5f);
      col.a = static_cast<uint8_t>(std::clamp(static_cast<float>(auxRgb.a) * cfg.auxOpacity * opacityMul, 0.0f, 255.0f));
    }

    col.r = static_cast<uint8_t>((static_cast<uint32_t>(col.r) * cfg.baseTint.r) / 255u);
    col.g = static_cast<uint8_t>((static_cast<uint32_t>(col.g) * cfg.baseTint.g) / 255u);
    col.b = static_cast<uint8_t>((static_cast<uint32_t>(col.b) * cfg.baseTint.b) / 255u);
    const float opacityRandMul = 1.0f - opacityRandClamp * particles_.opacityRand[i];
    const float finalAlpha = static_cast<float>(col.a) * (cfg.baseTint.a / 255.0f) *
                             opacityMul * opacityRandMul * nearFadeFactor * particles_.turbAlphaMod[i] * dofAlphaAtten;
    col.a = static_cast<uint8_t>(std::clamp(finalAlpha, 0.0f, 255.0f));
    if (col.a == 0) {
      continue;
    }

    const float dofSizeExpand = 1.0f + coc * 2.5f;
    float halfW = std::max(0.75f, scalePx * szCurve * perspFactor * dofSizeExpand) * glowMult;
    float halfH = halfW * aspect;
    float angle = particles_.rotation[i];
    const float speed2D = std::sqrt(svx * svx + svy * svy);

    if (cfg.trailLength > 0.001f && speed2D > 1.0f) {
      angle = std::atan2(svy, svx);
      const float stretch = std::min(minDim * 0.45f, speed2D * cfg.trailLength * 0.06f);
      halfW += stretch * 0.5f;
    } else if (cfg.velocityAngle && speed2D > 1.0f) {
      angle = std::atan2(svy, svx);
    }

    items.push_back(DrawItem{camZ, sx, syScreen, svx, svy, halfW, halfH, angle, coc, col.toPackedAbgrU32()});
  }

  if (sortBackToFront && items.size() > 1) {
    std::stable_sort(items.begin(), items.end(), [](const DrawItem& a, const DrawItem& b) {
      return a.camZ > b.camZ;
    });
  }
}

void ParticleSystem::buildGeometry(const ParticleSimConfig& cfg,
                                   const iota::core::RectF& emitterRect,
                                   int viewW,
                                   int viewH,
                                   bool spriteIsFbo,
                                   bool sortBackToFront,
                                   std::vector<iota::rhi::VertexPosColUv>& outVerts,
                                   std::vector<uint32_t>& outIndices) const {
  outVerts.clear();
  outIndices.clear();
  collectDrawItems(cfg, viewW, viewH, sortBackToFront);
  if (scratchDrawItems_.empty()) {
    return;
  }

  const float aspect = std::max(0.1f, cfg.sizeAspectRatio);
  const bool isPureSprite = (cfg.shapeType == ParticleShapeType::Sprite);
  const float vTop = (isPureSprite && spriteIsFbo) ? 1.0f : 0.0f;
  const float vBot = (isPureSprite && spriteIsFbo) ? 0.0f : 1.0f;
  const auto& items = scratchDrawItems_;

  auto emitItemQuad = [&](float cxPos, float cyPos, const DrawItem& it) {
    float qx = cxPos;
    float qy = cyPos;
    // Offset elongated velocity trails backward so the head stays on the particle position
    const float extraHalf = (cfg.trailLength > 0.001f) ? (it.halfW - it.halfH / aspect) : 0.0f;
    const float ca = std::cos(it.angle);
    const float sa = std::sin(it.angle);
    if (extraHalf > 0.5f) {
      qx -= ca * extraHalf;
      qy -= sa * extraHalf;
    }

    const float rx = ca * it.halfW;
    const float ry = sa * it.halfW;
    const float ux = -sa * it.halfH;
    const float uy = ca * it.halfH;

    const uint32_t base = static_cast<uint32_t>(outVerts.size());
    outVerts.push_back({qx - rx - ux, qy - ry - uy, it.coc, it.abgr, 0.0f, vTop});
    outVerts.push_back({qx + rx - ux, qy + ry - uy, it.coc, it.abgr, 1.0f, vTop});
    outVerts.push_back({qx + rx + ux, qy + ry + uy, it.coc, it.abgr, 1.0f, vBot});
    outVerts.push_back({qx - rx + ux, qy - ry + uy, it.coc, it.abgr, 0.0f, vBot});
    outIndices.push_back(base + 0);
    outIndices.push_back(base + 1);
    outIndices.push_back(base + 2);
    outIndices.push_back(base + 0);
    outIndices.push_back(base + 2);
    outIndices.push_back(base + 3);
  };

  outVerts.reserve(items.size() * 4);
  outIndices.reserve(items.size() * 6);
  const float mirrorSumX = emitterRect.left + emitterRect.right;
  const float mirrorSumY = emitterRect.top + emitterRect.bottom;

  for (const auto& it : items) {
    emitItemQuad(it.sx, it.sy, it);
    if (cfg.mirrorX) {
      DrawItem mx = it;
      mx.angle = kPi - it.angle;
      emitItemQuad(mirrorSumX - it.sx, it.sy, mx);
    }
    if (cfg.mirrorY) {
      DrawItem my = it;
      my.angle = -it.angle;
      emitItemQuad(it.sx, mirrorSumY - it.sy, my);
    }
    if (cfg.mirrorX && cfg.mirrorY) {
      DrawItem mxy = it;
      mxy.angle = it.angle + kPi;
      emitItemQuad(mirrorSumX - it.sx, mirrorSumY - it.sy, mxy);
    }
  }
}

void ParticleSystem::buildInstances(const ParticleSimConfig& cfg,
                                    const iota::core::RectF& emitterRect,
                                    int viewW,
                                    int viewH,
                                    bool sortBackToFront,
                                    std::vector<iota::rhi::QuadInstance>& outInstances) const {
  outInstances.clear();
  collectDrawItems(cfg, viewW, viewH, sortBackToFront);
  if (scratchDrawItems_.empty()) {
    return;
  }

  const float aspect = std::max(0.1f, cfg.sizeAspectRatio);
  const auto& items = scratchDrawItems_;
  const size_t mult = (cfg.mirrorX ? 2u : 1u) * (cfg.mirrorY ? 2u : 1u);
  outInstances.reserve(items.size() * mult);

  const float mirrorSumX = emitterRect.left + emitterRect.right;
  const float mirrorSumY = emitterRect.top + emitterRect.bottom;

  auto emitInst = [&](float cxPos, float cyPos, float ang, const DrawItem& it, float extraHalf) {
    outInstances.push_back(iota::rhi::QuadInstance{
        cxPos, cyPos, it.halfW, it.halfH, ang, it.coc, extraHalf, it.abgr});
  };

  for (const auto& it : items) {
    const float extraHalfRaw = (cfg.trailLength > 0.001f) ? (it.halfW - it.halfH / aspect) : 0.0f;
    const float extraHalf = (extraHalfRaw > 0.5f) ? extraHalfRaw : 0.0f;
    emitInst(it.sx, it.sy, it.angle, it, extraHalf);
    if (cfg.mirrorX) {
      emitInst(mirrorSumX - it.sx, it.sy, kPi - it.angle, it, extraHalf);
    }
    if (cfg.mirrorY) {
      emitInst(it.sx, mirrorSumY - it.sy, -it.angle, it, extraHalf);
    }
    if (cfg.mirrorX && cfg.mirrorY) {
      emitInst(mirrorSumX - it.sx, mirrorSumY - it.sy, it.angle + kPi, it, extraHalf);
    }
  }
}

}  // namespace iota::engine
