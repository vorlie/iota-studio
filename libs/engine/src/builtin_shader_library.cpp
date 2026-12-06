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

#include "iota/engine/builtin_shader_library.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace iota::engine {

namespace {

// --- Audio-Reactive Shaders ---

constexpr const char* kShaderBassShockwave =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_ringTint color 0.250 0.780 1.000 1.0 "Ring Tint"
// @param u_shockStrength float 0.045 0.0 0.20 "Shock Strength"
// @param u_chromaSpread float 0.014 0.0 0.06 "Chroma Spread"
// @param u_ringWidth float 0.14 0.02 0.40 "Ring Width"
// @param u_ringSpeed float 1.15 0.1 4.0 "Ring Speed"
uniform vec4 u_ringTint;
uniform float u_shockStrength;
uniform float u_chromaSpread;
uniform float u_ringWidth;
uniform float u_ringSpeed;

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 centered = (v_uv - 0.5) * vec2(aspect, 1.0);
  float dist = length(centered);
  vec2 dir = (dist > 1e-5) ? (centered / dist) : vec2(0.0);

  float pulse = clamp(u_soundKeys.x * 0.75 + u_beat * 0.55, 0.0, 1.4);
  float radius = fract(u_time * u_ringSpeed * 0.45) * 0.85;
  float ringDist = (dist - radius) / max(u_ringWidth, 0.02);
  float ringEnv = exp(-(ringDist * ringDist));
  float wave = sin((dist - radius) * 32.0) * ringEnv * pulse * u_shockStrength;

  vec2 uvR = clamp(v_uv - dir * (wave + u_chromaSpread * pulse * ringEnv), 0.001, 0.999);
  vec2 uvG = clamp(v_uv - dir * wave, 0.001, 0.999);
  vec2 uvB = clamp(v_uv - dir * (wave - u_chromaSpread * pulse * ringEnv), 0.001, 0.999);

  vec4 col;
  col.r = texture(u_texture, uvR).r;
  col.g = texture(u_texture, uvG).g;
  col.b = texture(u_texture, uvB).b;
  col.a = texture(u_texture, uvG).a;
  col.rgb += u_ringTint.rgb * ringEnv * pulse * 0.18;

  col *= v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

constexpr const char* kShaderBeatGlitch =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_glitchAccent color 1.000 0.180 0.550 1.0 "Glitch Accent"
// @param u_beatThreshold float 0.25 0.0 0.95 "Beat Threshold"
// @param u_sliceCount float 26.0 4.0 80.0 "Slice Count"
// @param u_maxShift float 0.055 0.0 0.25 "Max Shift"
// @param u_rgbTear float 0.018 0.0 0.08 "RGB Tear"
uniform vec4 u_glitchAccent;
uniform float u_beatThreshold;
uniform float u_sliceCount;
uniform float u_maxShift;
uniform float u_rgbTear;

float hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

void main() {
  float thr = clamp(u_beatThreshold, 0.0, 0.95);
  float gate = smoothstep(thr, min(thr + 0.45, 1.0), max(u_beat, u_soundKeys.x));
  float tick = floor(u_time * 18.0);
  float band = floor(v_uv.y * max(u_sliceCount, 1.0));
  float rnd = hash12(vec2(band, tick));
  float trigger = step(0.62 - 0.35 * gate, rnd) * gate;

  float shift = (hash12(vec2(band + 13.0, tick)) - 0.5) * 2.0 * u_maxShift * trigger;
  float jitterY = (hash12(vec2(tick, 9.0)) - 0.5) * 0.008 * trigger;

  vec2 uvG = clamp(v_uv + vec2(shift, jitterY), 0.001, 0.999);
  vec2 uvR = clamp(uvG + vec2(u_rgbTear * trigger, 0.0), 0.001, 0.999);
  vec2 uvB = clamp(uvG - vec2(u_rgbTear * trigger, 0.0), 0.001, 0.999);

  vec4 col;
  col.r = texture(u_texture, uvR).r;
  col.g = texture(u_texture, uvG).g;
  col.b = texture(u_texture, uvB).b;
  col.a = texture(u_texture, uvG).a;

  float scanFlash = step(0.88, hash12(vec2(band * 2.0, tick + 4.0))) * trigger;
  col.rgb = mix(col.rgb, u_glitchAccent.rgb, scanFlash * 0.28);

  col *= v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

constexpr const char* kShaderAudioWarp =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// --- Parameters ---
// @param u_bassZoom float 0.075 0.0 0.30 "Bass Zoom"
// @param u_midSwirl float 0.22 -1.0 1.0 "Mid Swirl"
// @param u_highShimmer float 0.0045 0.0 0.03 "High Shimmer"
uniform float u_bassZoom;
uniform float u_midSwirl;
uniform float u_highShimmer;

void main() {
  float bass = clamp(u_soundKeys.x, 0.0, 1.5);
  float mids = clamp(u_soundKeys.y, 0.0, 1.5);
  float highs = clamp(u_soundKeys.z, 0.0, 1.5);

  vec2 p = v_uv - 0.5;
  float r = length(p);

  // Bass radial zoom pulse
  p *= (1.0 - u_bassZoom * bass * exp(-r * 1.6));

  // Mid-band gentle angular twist
  float angle = sin(u_time * 1.4) * u_midSwirl * mids * (1.0 - smoothstep(0.0, 0.65, r));
  float cs = cos(angle);
  float sn = sin(angle);
  p = mat2(cs, -sn, sn, cs) * p;

  // High-band fine wave shimmer
  vec2 shimmer = vec2(
      sin(v_uv.y * 42.0 + u_time * 9.0),
      cos(v_uv.x * 42.0 - u_time * 8.0)) * (u_highShimmer * highs);

  vec2 uv = clamp(p + 0.5 + shimmer, 0.001, 0.999);
  vec4 col = texture(u_texture, uv) * v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

constexpr const char* kShaderAudioNebula =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_bgDeep color 0.012 0.015 0.045 1.0 "Deep Space Color"
// @param u_nebLow color 0.080 0.420 0.850 1.0 "Nebula Low Color"
// @param u_nebMid color 0.550 0.140 0.720 1.0 "Nebula Mid Color"
// @param u_nebCore color 1.000 0.520 0.250 1.0 "Nebula Core Color"
// @param u_driftSpeed float 0.22 0.0 1.5 "Drift Speed"
uniform vec4 u_bgDeep;
uniform vec4 u_nebLow;
uniform vec4 u_nebMid;
uniform vec4 u_nebCore;
uniform float u_driftSpeed;

float hash21(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(
      mix(hash21(i + vec2(0.0, 0.0)), hash21(i + vec2(1.0, 0.0)), u.x),
      mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), u.x),
      u.y);
}

float fbm(vec2 p) {
  float v = 0.0;
  float amp = 0.5;
  mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
  for (int i = 0; i < 5; ++i) {
    v += amp * valueNoise(p);
    p = rot * p * 2.04 + vec2(1.7, 9.2);
    amp *= 0.5;
  }
  return v;
}

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 p = (v_uv - 0.5) * vec2(aspect, 1.0) * 2.4;

  float t = u_time * u_driftSpeed;
  float bass = u_soundKeys.x;
  float mids = u_soundKeys.y;
  float highs = u_soundKeys.z;

  vec2 q = vec2(fbm(p + t * 0.6), fbm(p + vec2(5.2, 1.3) - t * 0.4));
  vec2 r = vec2(
      fbm(p + 2.6 * q + vec2(1.7, 9.2) + t * 0.35 + bass * 0.25),
      fbm(p + 2.6 * q + vec2(8.3, 2.8) - t * 0.25));
  float f = fbm(p + 2.4 * r);

  vec3 col = mix(u_bgDeep.rgb, u_nebLow.rgb, smoothstep(0.15, 0.65, f) * (0.75 + 0.5 * bass));
  col = mix(col, u_nebMid.rgb, smoothstep(0.35, 0.85, length(q)) * (0.65 + 0.5 * mids));
  float glow = pow(clamp(f, 0.0, 1.0), 2.4) * (0.55 + 0.8 * u_beat + 0.4 * highs);
  col += u_nebCore.rgb * glow;

  col *= v_color.rgb;
  iota_FragColor = vec4(clamp(col, 0.0, 1.0), v_color.a);
}
)glsl";

// --- Procedural & Fluid Shaders ---

constexpr const char* kShaderFluidGradient =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (sRGB colors converted internally to OKLab) ---
// @param u_bgColor color #100220 "Background Color"
// @param u_color0 color #5B2854 "Blob Color 1"
// @param u_color1 color #2B5EB4 "Blob Color 2"
// @param u_color2 color #35267D "Blob Color 3"
// @param u_color3 color #0095C4 "Blob Color 4"
// @param u_speed float 0.055 0.0 0.30 "Flow Speed"
// @param u_rotRate float 0.05 -0.5 0.5 "Rotation Rate"
uniform vec4 u_bgColor;
uniform vec4 u_color0;
uniform vec4 u_color1;
uniform vec4 u_color2;
uniform vec4 u_color3;
uniform float u_speed;
uniform float u_rotRate;

vec3 srgbToLinear(vec3 s) {
  vec3 c = clamp(s, 0.0, 1.0);
  vec3 lo = c / 12.92;
  vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
  return mix(lo, hi, step(vec3(0.04045), c));
}

vec3 linearToOklab(vec3 c) {
  float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
  float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
  float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
  float l_ = pow(max(l, 0.0), 1.0 / 3.0);
  float m_ = pow(max(m, 0.0), 1.0 / 3.0);
  float s_ = pow(max(s, 0.0), 1.0 / 3.0);
  return vec3(
      0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_,
      1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_,
      0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_);
}

vec3 oklabToLinear(vec3 lab) {
  float l_ = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
  float m_ = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
  float s_ = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
  float l = l_ * l_ * l_;
  float m = m_ * m_ * m_;
  float s = s_ * s_ * s_;
  return vec3(
      4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
     -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
     -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
}

vec3 linearToSrgb(vec3 lin) {
  vec3 c = clamp(lin, 0.0, 1.0);
  vec3 lo = c * 12.92;
  vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
  return mix(lo, hi, step(vec3(0.0031308), c));
}

vec2 blobOffset(float ph, float rad, float t) {
  return rad * vec2(sin(t * 0.7 + ph), cos(t * 0.55 + ph * 1.4));
}

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 p = (v_uv - 0.5) * vec2(aspect, 1.0);
  float t = u_time * u_speed * 12.0;

  float a = u_time * u_rotRate;
  mat2 rot = mat2(cos(a), -sin(a), sin(a), cos(a));
  p = rot * p;

  float w0 = exp(-4.5 * dot(p - blobOffset(0.0, 0.35, t), p - blobOffset(0.0, 0.35, t)));
  float w1 = exp(-4.2 * dot(p - blobOffset(2.1, 0.42, t), p - blobOffset(2.1, 0.42, t)));
  float w2 = exp(-4.8 * dot(p - blobOffset(4.2, 0.38, t), p - blobOffset(4.2, 0.38, t)));
  float w3 = exp(-5.0 * dot(p - blobOffset(5.5, 0.32, t), p - blobOffset(5.5, 0.32, t)));

  vec3 bg = linearToOklab(srgbToLinear(u_bgColor.rgb));
  vec3 c0 = linearToOklab(srgbToLinear(u_color0.rgb));
  vec3 c1 = linearToOklab(srgbToLinear(u_color1.rgb));
  vec3 c2 = linearToOklab(srgbToLinear(u_color2.rgb));
  vec3 c3 = linearToOklab(srgbToLinear(u_color3.rgb));

  float total = 1.0 + w0 + w1 + w2 + w3;
  vec3 lab = (bg + c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / total;
  lab.x += (u_beat * 0.05 + u_soundKeys.x * 0.04);

  vec3 rgb = linearToSrgb(oklabToLinear(lab)) * v_color.rgb;
  iota_FragColor = vec4(rgb, v_color.a);
}
)glsl";

constexpr const char* kShaderLiquidFlow =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_deepColor color 0.008 0.018 0.065 1.0 "Deep Base Color"
// @param u_cyanColor color 0.080 0.580 0.680 1.0 "Wave Color 1"
// @param u_pinkColor color 0.650 0.190 0.420 1.0 "Wave Color 2"
// @param u_goldColor color 0.850 0.520 0.230 1.0 "Highlight Color"
// @param u_flowSpeed float 0.45 0.0 2.0 "Flow Speed"
// @param u_waveScale float 2.6 0.5 8.0 "Wave Scale"
uniform vec4 u_deepColor;
uniform vec4 u_cyanColor;
uniform vec4 u_pinkColor;
uniform vec4 u_goldColor;
uniform float u_flowSpeed;
uniform float u_waveScale;

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 p = (v_uv - 0.5) * vec2(aspect, 1.0) * u_waveScale;
  float t = u_time * u_flowSpeed + u_soundKeys.x * 0.25;

  for (int i = 1; i <= 4; ++i) {
    float fi = float(i);
    p.x += (0.55 / fi) * sin(fi * p.y + t * (1.0 + 0.2 * fi) + 0.4 * fi);
    p.y += (0.55 / fi) * cos(fi * p.x - t * (0.9 + 0.15 * fi) + 0.7 * fi);
  }

  float w1 = 0.5 + 0.5 * sin(p.x + p.y);
  float w2 = 0.5 + 0.5 * cos(p.x * 1.3 - p.y * 0.9);
  float crestBase = max(0.0, 0.5 + 0.5 * sin(p.x * 2.1 + t));
  float crest2 = crestBase * crestBase;
  float crest = crest2 * crest2;

  vec3 col = mix(u_deepColor.rgb, u_cyanColor.rgb, w1 * 0.75);
  col = mix(col, u_pinkColor.rgb, w2 * 0.55);
  col += u_goldColor.rgb * crest * (0.28 + 0.45 * u_beat);

  col *= v_color.rgb;
  iota_FragColor = vec4(clamp(col, 0.0, 1.0), v_color.a);
}
)glsl";

constexpr const char* kShaderVoronoiCaustics =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_cellBg color 0.010 0.030 0.070 1.0 "Cell Background"
// @param u_causticA color 0.080 0.650 0.950 1.0 "Caustic Color A"
// @param u_causticB color 0.550 0.900 1.000 1.0 "Caustic Color B"
// @param u_cellDensity float 5.5 1.5 20.0 "Cell Density"
// @param u_animSpeed float 0.75 0.0 3.0 "Animation Speed"
uniform vec4 u_cellBg;
uniform vec4 u_causticA;
uniform vec4 u_causticB;
uniform float u_cellDensity;
uniform float u_animSpeed;

vec2 hash22(vec2 p) {
  p = vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)));
  return fract(sin(p) * 43758.5453);
}

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 st = (v_uv - 0.5) * vec2(aspect, 1.0) * u_cellDensity;
  vec2 iSt = floor(st);
  vec2 fSt = fract(st);

  float minDist = 1.0;
  float secondDist = 1.0;
  float t = u_time * u_animSpeed + u_soundKeys.y * 0.35;

  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      vec2 neighbor = vec2(float(x), float(y));
      vec2 pt = hash22(iSt + neighbor);
      pt = 0.5 + 0.45 * sin(t + 6.2831 * pt);
      float d = length(neighbor + pt - fSt);
      if (d < minDist) {
        secondDist = minDist;
        minDist = d;
      } else if (d < secondDist) {
        secondDist = d;
      }
    }
  }

  float edge = exp(-9.0 * (secondDist - minDist));
  float energy = pow(minDist, 2.2) * 0.55 + edge * (0.75 + 0.65 * u_soundKeys.x + 0.4 * u_beat);
  vec3 col = u_cellBg.rgb + mix(u_causticA.rgb, u_causticB.rgb, clamp(edge, 0.0, 1.0)) * energy;

  col *= v_color.rgb;
  iota_FragColor = vec4(clamp(col, 0.0, 1.0), v_color.a);
}
)glsl";

constexpr const char* kShaderHyperdriveTunnel =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_voidColor color 0.015 0.015 0.045 1.0 "Void Color"
// @param u_streakA color 0.160 0.720 1.000 1.0 "Streak Color A"
// @param u_streakB color 0.880 0.320 0.960 1.0 "Streak Color B"
// @param u_tunnelSpeed float 1.8 0.0 6.0 "Tunnel Speed"
// @param u_spokes float 28.0 4.0 80.0 "Spoke Count"
uniform vec4 u_voidColor;
uniform vec4 u_streakA;
uniform vec4 u_streakB;
uniform float u_tunnelSpeed;
uniform float u_spokes;

float hash11(float p) {
  p = fract(p * 0.1031);
  p *= p + 33.33;
  p *= p + p;
  return fract(p);
}

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 p = (v_uv - 0.5) * vec2(aspect, 1.0);
  float r = length(p);
  float theta = (r > 1e-5) ? atan(p.y, p.x) : 0.0;

  float spokes = max(u_spokes, 2.0);
  float sector = floor((theta / 6.2831853 + 0.5) * spokes);
  float localA = abs(fract((theta / 6.2831853 + 0.5) * spokes) - 0.5);
  float depth = 0.45 / max(r, 0.03) - u_time * u_tunnelSpeed - u_beat * 0.8;

  float streakSeed = hash11(sector + floor(depth * 0.5) * 17.0);
  float radialPulse = (1.0 - smoothstep(0.0, 0.32, localA)) * smoothstep(0.15, 0.85, fract(depth * 0.5 + streakSeed));
  float centerFog = smoothstep(0.02, 0.42, r);
  float energy = radialPulse * centerFog * (0.65 + 0.85 * u_soundKeys.x + 0.5 * u_beat);

  vec3 streakCol = mix(u_streakA.rgb, u_streakB.rgb, hash11(sector * 3.1));
  vec3 col = u_voidColor.rgb + streakCol * energy;

  col *= v_color.rgb;
  iota_FragColor = vec4(clamp(col, 0.0, 1.0), v_color.a);
}
)glsl";

// --- Cinematic & Lens Shaders ---

constexpr const char* kShaderFilmGrain =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters ---
// @param u_grainAmount float 0.065 0.0 0.35 "Grain Amount"
// @param u_grainSize float 1.25 0.5 6.0 "Grain Size (px)"
// @param u_colorGrain float 0.25 0.0 1.0 "Color Grain Mix"
uniform float u_grainAmount;
uniform float u_grainSize;
uniform float u_colorGrain;

float hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

void main() {
  vec4 base = texture(u_texture, v_uv);
  vec2 px = floor(v_uv * u_resolution / max(u_grainSize, 0.25));
  float seed = fract(u_time * 37.0) * 120.0;

  float nMono = hash12(px + seed) - 0.5;
  vec3 nRgb = vec3(
      hash12(px + seed + 11.3) - 0.5,
      nMono,
      hash12(px + seed + 29.7) - 0.5);
  vec3 grain = mix(vec3(nMono), nRgb, clamp(u_colorGrain, 0.0, 1.0));

  float luma = dot(base.rgb, vec3(0.2126, 0.7152, 0.0722));
  float weight = mix(1.0, 0.35, smoothstep(0.25, 0.95, luma));
  base.rgb = clamp(base.rgb + grain * (u_grainAmount * weight), 0.0, 1.0);

  base *= v_color;
  base.a = clamp(base.a, 0.0, 1.0);
  iota_FragColor = base;
}
)glsl";

constexpr const char* kShaderOpticalLens =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters ---
// @param u_barrelCurvature float 0.16 -0.5 0.6 "Barrel Curvature"
// @param u_chromaAberration float 0.022 0.0 0.08 "Chromatic Aberration"
// @param u_beatPump float 0.06 0.0 0.30 "Beat Zoom Pump"
uniform float u_barrelCurvature;
uniform float u_chromaAberration;
uniform float u_beatPump;

vec2 distortUv(vec2 uv, float k) {
  vec2 d = uv - 0.5;
  float r2 = dot(d, d);
  return 0.5 + d * (1.0 + k * r2);
}

void main() {
  float k = u_barrelCurvature + u_beat * u_beatPump;
  vec2 uvR = distortUv(v_uv, k + u_chromaAberration);
  vec2 uvG = distortUv(v_uv, k);
  vec2 uvB = distortUv(v_uv, k - u_chromaAberration);

  float inBounds = step(0.0, uvG.x) * step(uvG.x, 1.0) * step(0.0, uvG.y) * step(uvG.y, 1.0);
  vec4 col;
  col.r = texture(u_texture, clamp(uvR, 0.001, 0.999)).r;
  col.g = texture(u_texture, clamp(uvG, 0.001, 0.999)).g;
  col.b = texture(u_texture, clamp(uvB, 0.001, 0.999)).b;
  col.a = texture(u_texture, clamp(uvG, 0.001, 0.999)).a;
  col *= inBounds;

  col *= v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

constexpr const char* kShaderHalationStreaks =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_halationTint color 1.000 0.240 0.080 1.0 "Halation Tint"
// @param u_streakTint color 0.280 0.720 1.000 1.0 "Streak Tint"
// @param u_threshold float 0.68 0.0 1.0 "Highlight Threshold"
// @param u_halationAmt float 0.65 0.0 2.0 "Halation Amount"
// @param u_streakAmt float 0.55 0.0 2.0 "Streak Amount"
uniform vec4 u_halationTint;
uniform vec4 u_streakTint;
uniform float u_threshold;
uniform float u_halationAmt;
uniform float u_streakAmt;

vec3 sampleBright(vec2 uv) {
  vec3 c = texture(u_texture, clamp(uv, 0.001, 0.999)).rgb;
  float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
  return c * smoothstep(clamp(u_threshold, 0.0, 0.99), 1.0, luma);
}

void main() {
  vec4 base = texture(u_texture, v_uv);
  vec2 texel = 1.0 / max(u_resolution, vec2(1.0));

  vec3 hal = vec3(0.0);
  vec3 strk = vec3(0.0);
  for (int i = -4; i <= 4; ++i) {
    float fi = float(i);
    float w = exp(-0.18 * fi * fi);
    strk += sampleBright(v_uv + vec2(fi * texel.x * 11.0, 0.0)) * w;
    hal += sampleBright(v_uv + vec2(fi * texel.x * 4.0, fi * texel.y * 4.0)) * w;
    hal += sampleBright(v_uv + vec2(fi * texel.x * 4.0, -fi * texel.y * 4.0)) * w;
  }
  strk /= 4.5;
  hal /= 9.0;

  float boost = 1.0 + 0.45 * u_beat;
  base.rgb += hal * u_halationTint.rgb * (u_halationAmt * boost);
  base.rgb += strk * u_streakTint.rgb * (u_streakAmt * boost);

  base *= v_color;
  base.a = clamp(base.a, 0.0, 1.0);
  iota_FragColor = base;
}
)glsl";

// --- Geometric & Sci-Fi Shaders ---

constexpr const char* kShaderKaleidoscope =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters ---
// @param u_segments float 8.0 2.0 24.0 "Mirror Segments"
// @param u_spinSpeed float 0.14 -2.0 2.0 "Spin Speed"
// @param u_zoomScale float 1.0 0.2 3.0 "Zoom Scale"
uniform float u_segments;
uniform float u_spinSpeed;
uniform float u_zoomScale;

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 p = (v_uv - 0.5) * vec2(aspect, 1.0);
  float zoom = max(0.2, u_zoomScale + u_soundKeys.x * 0.12 + u_beat * 0.08);
  float r = length(p) / zoom;
  float a = ((length(p) > 1e-5) ? atan(p.y, p.x) : 0.0) + u_time * u_spinSpeed;

  float sectorAngle = 6.2831853 / max(u_segments, 2.0);
  a = mod(a, sectorAngle);
  if (a > sectorAngle * 0.5) {
    a = sectorAngle - a;
  }

  vec2 kUv = vec2(cos(a), sin(a)) * r;
  kUv.x /= aspect;
  kUv = clamp(kUv + 0.5, 0.001, 0.999);

  vec4 col = texture(u_texture, kUv) * v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

constexpr const char* kShaderSynthwaveGrid =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_skyTop color 0.030 0.015 0.095 1.0 "Sky Top"
// @param u_skyHoriz color 0.420 0.080 0.450 1.0 "Sky Horizon"
// @param u_sunTop color 1.000 0.780 0.220 1.0 "Sun Top"
// @param u_sunBot color 1.000 0.160 0.480 1.0 "Sun Bottom"
// @param u_gridLine color 0.180 0.920 1.000 1.0 "Grid Line Color"
// @param u_horizonY float 0.54 0.15 0.85 "Horizon Height"
// @param u_scrollSpeed float 2.4 0.0 8.0 "Scroll Speed"
uniform vec4 u_skyTop;
uniform vec4 u_skyHoriz;
uniform vec4 u_sunTop;
uniform vec4 u_sunBot;
uniform vec4 u_gridLine;
uniform float u_horizonY;
uniform float u_scrollSpeed;

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 uv = v_uv;
  vec3 col = vec3(0.0);
  float horizonY = clamp(u_horizonY, 0.05, 0.95);

  if (uv.y >= horizonY) {
    float skyT = (uv.y - horizonY) / max(1.0 - horizonY, 0.01);
    col = mix(u_skyHoriz.rgb, u_skyTop.rgb, pow(clamp(skyT, 0.0, 1.0), 0.7));

    vec2 sunP = vec2((uv.x - 0.5) * aspect, uv.y - (horizonY + 0.16));
    float sunDist = length(sunP);
    float sunMask = (1.0 - smoothstep(0.180, 0.185, sunDist));
    float slice = step(0.28, fract(uv.y * 42.0)) + step(0.12, uv.y - horizonY);
    vec3 sunCol = mix(u_sunBot.rgb, u_sunTop.rgb, clamp((uv.y - horizonY) * 3.2, 0.0, 1.0));
    col = mix(col, sunCol, sunMask * clamp(slice, 0.0, 1.0));
  } else {
    float dy = max(horizonY - uv.y, 0.004);
    float z = 0.22 / dy;
    float x = (uv.x - 0.5) * aspect * z * 2.2;
    float gz = z + u_time * u_scrollSpeed + u_soundKeys.x * 0.4;

    vec2 cell = abs(fract(vec2(x, gz)) - 0.5);
    float line = 1.0 - smoothstep(0.02, 0.06 + 0.02 * dy, min(cell.x, cell.y));
    float horizonFade = exp(-dy * 5.0);
    col = mix(u_skyTop.rgb, u_gridLine.rgb * (0.9 + 0.65 * u_beat), line * (1.0 - 0.45 * horizonFade));
    col += u_skyHoriz.rgb * horizonFade * 0.75;
  }

  col *= v_color.rgb;
  iota_FragColor = vec4(clamp(col, 0.0, 1.0), v_color.a);
}
)glsl";

// --- Retro & Artistic Shaders ---

constexpr const char* kShaderCrtVhs =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters ---
// @param u_crtCurve float 0.12 0.0 0.40 "CRT Curvature"
// @param u_scanlineAmt float 0.28 0.0 1.0 "Scanline Strength"
// @param u_chromaBleed float 0.0055 0.0 0.03 "Chroma Bleed"
// @param u_trackingJitter float 0.003 0.0 0.04 "Tracking Jitter"
uniform float u_crtCurve;
uniform float u_scanlineAmt;
uniform float u_chromaBleed;
uniform float u_trackingJitter;

float hash11(float p) {
  return fract(sin(p * 127.1) * 43758.5453);
}

void main() {
  vec2 d = v_uv - 0.5;
  vec2 curved = 0.5 + d * (1.0 + u_crtCurve * dot(d, d));

  float jitter = (hash11(floor(v_uv.y * 120.0) + floor(u_time * 24.0)) - 0.5) *
                 u_trackingJitter * (1.0 + 3.0 * u_beat);
  vec2 uv = curved + vec2(jitter, 0.0);

  float mask = step(0.0, uv.x) * step(uv.x, 1.0) * step(0.0, uv.y) * step(uv.y, 1.0);
  vec4 col;
  col.r = texture(u_texture, clamp(uv + vec2(u_chromaBleed, 0.0), 0.001, 0.999)).r;
  col.g = texture(u_texture, clamp(uv, 0.001, 0.999)).g;
  col.b = texture(u_texture, clamp(uv - vec2(u_chromaBleed, 0.0), 0.001, 0.999)).b;
  col.a = texture(u_texture, clamp(uv, 0.001, 0.999)).a;

  float scan = 1.0 - clamp(u_scanlineAmt, 0.0, 1.0) * (0.5 + 0.5 * sin(uv.y * max(u_resolution.y, 1.0) * 1.5));
  col.rgb *= scan * mask;
  col.a *= mask;

  col *= v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

constexpr const char* kShaderHalftoneDither =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1, R2, R3, beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_inkDark color 0.060 0.050 0.110 1.0 "Ink Dark"
// @param u_inkMid color 0.920 0.280 0.450 1.0 "Ink Mid"
// @param u_paperLight color 0.980 0.940 0.860 1.0 "Paper Light"
// @param u_dotPitchPx float 8.0 2.0 24.0 "Dot Pitch (px)"
uniform vec4 u_inkDark;
uniform vec4 u_inkMid;
uniform vec4 u_paperLight;
uniform float u_dotPitchPx;

float bayer4x4(vec2 p) {
  int x = int(mod(p.x, 4.0));
  int y = int(mod(p.y, 4.0));
  int idx = y * 4 + x;
  const float m[16] = float[16](
      0.0,  8.0,  2.0, 10.0,
     12.0,  4.0, 14.0,  6.0,
      3.0, 11.0,  1.0,  9.0,
     15.0,  7.0, 13.0,  5.0);
  return (m[idx] + 0.5) / 16.0;
}

void main() {
  vec4 src = texture(u_texture, v_uv);
  float luma = dot(src.rgb, vec3(0.2126, 0.7152, 0.0722));

  vec2 px = v_uv * u_resolution;
  mat2 rot = mat2(0.8660, -0.5, 0.5, 0.8660);
  vec2 gridUv = fract((rot * px) / max(u_dotPitchPx, 2.0)) - 0.5;
  float dist = length(gridUv);

  float radius = sqrt(clamp(luma, 0.0, 1.0)) * 0.58;
  float dotMask = (1.0 - smoothstep(radius - 0.06, radius + 0.06, dist));
  float dither = step(bayer4x4(floor(px * 0.5)), luma);

  vec3 stylized = mix(u_inkDark.rgb, u_inkMid.rgb, clamp(dotMask * 0.8 + dither * 0.35, 0.0, 1.0));
  stylized = mix(stylized, u_paperLight.rgb, smoothstep(0.62, 0.95, luma) * dotMask);

  vec4 outCol = vec4(stylized, src.a) * v_color;
  outCol.a = clamp(outCol.a, 0.0, 1.0);
  iota_FragColor = outCol;
}
)glsl";

// --- User & Multi-Pass Studio Shaders ---

constexpr const char* kShaderAuroraBorealis =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// --- Parameters & Palette (linear RGB) ---
// @param u_skyTop color 0.004 0.008 0.030 1.0 "Sky Top"
// @param u_skyHorizon color 0.012 0.030 0.060 1.0 "Sky Horizon"
// @param u_auroraGreen color 0.100 1.000 0.450 1.0 "Aurora Base"
// @param u_auroraTeal color 0.050 0.700 0.900 1.0 "Aurora Mid"
// @param u_auroraViolet color 0.600 0.150 0.900 1.0 "Aurora Top"
// @param u_drift float 0.12 0.0 1.0 "Drift Speed"
// @param u_layers int 4 1 6 "Curtain Layers"
// @param u_starThreshold float 0.975 0.90 1.0 "Star Threshold"
uniform vec4 u_skyTop;
uniform vec4 u_skyHorizon;
uniform vec4 u_auroraGreen;
uniform vec4 u_auroraTeal;
uniform vec4 u_auroraViolet;
uniform float u_drift;
uniform int u_layers;
uniform float u_starThreshold;

float hash21(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(
      mix(hash21(i), hash21(i + vec2(1.0, 0.0)), u.x),
      mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), u.x),
      u.y);
}

float fbm(vec2 p) {
  float v = 0.0;
  float amp = 0.5;
  mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
  for (int i = 0; i < 4; ++i) {
    v += amp * valueNoise(p);
    p = rot * p * 2.03 + vec2(3.1, 7.7);
    amp *= 0.5;
  }
  return v;
}

float stars(vec2 uv, float threshold) {
  vec2 g = floor(uv);
  float h = hash21(g);
  vec2 jitter = (vec2(hash21(g + 3.1), hash21(g + 7.7)) - 0.5) * 0.6;
  vec2 f = fract(uv) - 0.5 - jitter;
  float twinkle = 0.6 + 0.4 * sin(u_time * (1.0 + 3.0 * h) + h * 40.0);
  return step(threshold, h) * smoothstep(0.12, 0.0, length(f)) * twinkle;
}

void main() {
  float aspect = u_resolution.x / max(u_resolution.y, 1.0);
  vec2 p = vec2((v_uv.x - 0.5) * aspect, v_uv.y);
  float t = u_time * u_drift;
  float bass = u_soundKeys.x;
  float mids = u_soundKeys.y;
  float highs = u_soundKeys.z;

  // Night sky
  vec3 col = mix(u_skyHorizon.rgb, u_skyTop.rgb, smoothstep(0.0, 1.0, v_uv.y));

  // Aurora curtains
  vec3 aur = vec3(0.0);
  float auroraMask = 0.0;
  int layerCount = clamp(u_layers, 1, 6);
  for (int i = 0; i < 6; ++i) {
    if (i >= layerCount) break;
    float fi = float(i);
    float depth = (layerCount > 1) ? (fi / float(layerCount - 1)) : 0.0;
    float scale = mix(1.2, 2.4, depth);

    // Curtain base line wanders slowly along x
    float wob = fbm(vec2(p.x * scale * 0.8 + fi * 7.3, t * (0.6 + 0.3 * fi)));
    float baseY = 0.34 + 0.06 * fi + (wob - 0.5) * 0.35 + bass * 0.04;

    // Vertical rays: noise that varies quickly in x, slowly in y
    float rays = fbm(vec2(p.x * scale * 6.0 + fi * 3.1 + t * 1.5,
                          v_uv.y * 0.8 - t * 0.5));
    rays = smoothstep(0.25, 0.85, rays);

    // Sharp bottom edge, long soft fade upward
    float dy = v_uv.y - baseY;
    float profile = smoothstep(-0.02, 0.04, dy) * exp(-max(dy, 0.0) * mix(3.5, 2.2, depth));

    // Base -> middle -> top curtain gradient
    float h = clamp(dy * 2.5 + 0.35 * mids, 0.0, 1.0);
    vec3 lc = mix(u_auroraGreen.rgb, u_auroraTeal.rgb, smoothstep(0.0, 0.5, h));
    lc = mix(lc, u_auroraViolet.rgb, smoothstep(0.4, 1.0, h));

    float shimmer = 1.0 + 0.5 * highs * sin(u_time * 7.0 + p.x * 35.0 + fi * 2.0);
    float intensity = profile * (0.30 + 0.70 * rays) * shimmer;
    intensity *= (0.7 + 0.8 * bass) * (1.0 + 0.4 * u_beat);

    aur += lc * intensity * max(0.55 - 0.08 * fi, 0.10);
    auroraMask += intensity;
  }

  // Stars, dimmed behind the aurora and sparkling with the highs
  vec2 sUV = v_uv * vec2(aspect, 1.0) * 70.0;
  col += vec3(0.8, 0.9, 1.0) * stars(sUV, u_starThreshold) * (0.4 + 0.6 * highs)
         * (1.0 - clamp(auroraMask, 0.0, 0.85));

  col += aur;

  col = 1.0 - exp(-col * 1.4);                                      // soft tonemap
  col += (hash21(gl_FragCoord.xy + fract(u_time)) - 0.5) / 255.0;   // dither

  col *= v_color.rgb;
  iota_FragColor = vec4(clamp(col, 0.0, 1.0), v_color.a);
}
)glsl";

constexpr const char* kShaderSBlurH =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// ============================================================================
// S_Blur, Pass 1 of 2: Horizontal premultiplied Gaussian blur
//
// SETUP
//   1. Place inside a helper composition (e.g. "blur_precomp"), Blend = Alpha.
//   2. Set TargetImage to the composition you want to blur (e.g. composition:0).
//   3. Add S_BlurV.glsl in the main composition targeting that helper comp.
// ============================================================================
// @param u_blurRadius float 60.0 0.0 150.0 "Blur Radius (px)"
// @param u_beatRadius float 0.0 0.0 2.0 "Beat Radius Boost"
uniform float u_blurRadius;
uniform float u_beatRadius;

const int HALF_TAPS = 48; // 97 taps total (48 per side + center)

vec4 samplePremul(vec2 uv) {
  vec4 s = texture(u_texture, clamp(uv, vec2(0.0), vec2(1.0)));
  return vec4(s.rgb * s.a, s.a);
}

void main() {
  if (u_blurRadius <= 0.001) {
    iota_FragColor = texture(u_texture, clamp(v_uv, vec2(0.0), vec2(1.0))) * v_color;
    return;
  }

  float scaleY = max(u_resolution.y, 1.0) / 1080.0;
  float pulse = clamp(u_soundKeys.x * 0.7 + u_beat * 0.5, 0.0, 1.5);
  float radPx = max(u_blurRadius, 0.0) * scaleY * (1.0 + pulse * max(u_beatRadius, 0.0));
  if (radPx <= 0.001) {
    iota_FragColor = texture(u_texture, clamp(v_uv, vec2(0.0), vec2(1.0))) * v_color;
    return;
  }

  float stepU = (radPx / float(HALF_TAPS)) / max(u_resolution.x, 1.0);

  // sigma = 0.40 of the radius, so the kernel fades to ~0 at the edge
  float sigma = 0.40;
  float inv2s2 = 0.5 / (sigma * sigma);

  vec4 acc = samplePremul(v_uv);
  float wSum = 1.0;

  for (int i = 1; i <= HALF_TAPS; ++i) {
    float t = float(i) / float(HALF_TAPS);
    float w = exp(-(t * t) * inv2s2);
    float du = float(i) * stepU;
    acc += (samplePremul(v_uv + vec2(du, 0.0)) + samplePremul(v_uv - vec2(du, 0.0))) * w;
    wSum += 2.0 * w;
  }

  acc /= max(wSum, 1e-5);
  vec3 rgb = (acc.a > 1e-5) ? acc.rgb / acc.a : vec3(0.0);
  iota_FragColor = vec4(rgb, acc.a) * v_color;
}
)glsl";

constexpr const char* kShaderSBlurV =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// ============================================================================
// S_Blur, Pass 2 of 2: Vertical premultiplied Gaussian blur + color grade
//
// Reads the horizontally blurred precomp from S_BlurH.glsl, completes the 2D
// blur vertically, and applies brightness/saturation/effect opacity.
// ============================================================================
// @param u_blurRadius float 60.0 0.0 150.0 "Blur Radius (px)"
// @param u_beatRadius float 0.0 0.0 2.0 "Beat Radius Boost"
// @param u_brightness float 0.75 0.0 2.0 "Dim / Brightness"
// @param u_saturation float 1.15 0.0 2.0 "Saturation"
// @param u_blurOpacity float 1.0 0.0 1.0 "Effect Opacity"
uniform float u_blurRadius;
uniform float u_beatRadius;
uniform float u_brightness;
uniform float u_saturation;
uniform float u_blurOpacity;

const int HALF_TAPS = 48; // 97 taps total (48 per side + center)

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

vec4 samplePremul(vec2 uv) {
  vec4 s = texture(u_texture, clamp(uv, vec2(0.0), vec2(1.0)));
  return vec4(s.rgb * s.a, s.a);
}

void main() {
  float effOpacity = clamp(u_blurOpacity, 0.0, 1.0);
  if (effOpacity <= 0.001) {
    iota_FragColor = vec4(0.0);
    return;
  }

  vec4 acc;
  float wSum;
  float scaleY = max(u_resolution.y, 1.0) / 1080.0;
  float pulse = clamp(u_soundKeys.x * 0.7 + u_beat * 0.5, 0.0, 1.5);
  float radPx = max(u_blurRadius, 0.0) * scaleY * (1.0 + pulse * max(u_beatRadius, 0.0));

  if (radPx <= 0.001) {
    acc = samplePremul(v_uv);
    wSum = 1.0;
  } else {
    float stepV = (radPx / float(HALF_TAPS)) / max(u_resolution.y, 1.0);

    float sigma = 0.40;
    float inv2s2 = 0.5 / (sigma * sigma);

    acc = samplePremul(v_uv);
    wSum = 1.0;

    for (int i = 1; i <= HALF_TAPS; ++i) {
      float t = float(i) / float(HALF_TAPS);
      float w = exp(-(t * t) * inv2s2);
      float dv = float(i) * stepV;
      acc += (samplePremul(v_uv + vec2(0.0, dv)) + samplePremul(v_uv - vec2(0.0, dv))) * w;
      wSum += 2.0 * w;
    }
  }

  acc /= max(wSum, 1e-5);
  vec3 rgb = (acc.a > 1e-5) ? acc.rgb / acc.a : vec3(0.0);

  float luma = dot(rgb, LUMA);
  rgb = max(mix(vec3(luma), rgb, max(u_saturation, 0.0)), vec3(0.0));
  rgb *= max(u_brightness, 0.0);

  iota_FragColor = vec4(rgb, acc.a * effOpacity) * v_color;
}
)glsl";

constexpr const char* kShaderSGlowH =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// ============================================================================
// S_Glow, Pass 1 of 2: Horizontal blur + soft threshold
//
// SETUP
//   1. Put inside a helper "glow precomp" composition, Blend = Alpha.
//   2. TargetImage = the composition containing your bright elements.
//   3. Add S_GlowV.glsl in your main comp with TargetImage = glow precomp
//      and Blend = Add (or Screen).
// ============================================================================
// @param u_threshold float 0.05 0.0 1.0 "Threshold"
// @param u_thresholdKnee float 0.25 0.01 1.0 "Threshold Soft Knee"
// @param u_glowRadius float 80.0 0.0 200.0 "Glow Radius (px)"
// @param u_widthX float 1.00 0.1 4.0 "Horizontal Stretch"
// @param u_beatWidth float 0.60 0.0 2.0 "Beat Radius Boost"
// @param u_colorGate bool true "Skip Low-Sat White"
uniform float u_threshold;
uniform float u_thresholdKnee;
uniform float u_glowRadius;
uniform float u_widthX;
uniform float u_beatWidth;
uniform bool u_colorGate;

const int HALF_TAPS = 60;

vec3 extractBright(vec2 uv) {
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
    return vec3(0.0);
  }
  vec4 s = texture(u_texture, uv);
  vec3 rgb = s.rgb * s.a;
  if (u_threshold <= 1e-5) {
    if (u_colorGate) {
      float cMax = max(rgb.r, max(rgb.g, rgb.b));
      float cMin = min(rgb.r, min(rgb.g, rgb.b));
      float sat = (cMax > 1e-5) ? ((cMax - cMin) / cMax) : 0.0;
      rgb *= smoothstep(0.05, 0.25, sat);
    }
    return rgb;
  }
  float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
  float knee = max(u_thresholdKnee, 1e-4);
  float soft = clamp((luma - u_threshold + knee) / (2.0 * knee), 0.0, 1.0);
  float contrib = max(luma - u_threshold, 0.0) + soft * soft * knee * 0.5;
  float scale = (luma > 1e-5) ? (contrib / luma) : 0.0;
  if (u_colorGate) {
    float cMax = max(rgb.r, max(rgb.g, rgb.b));
    float cMin = min(rgb.r, min(rgb.g, rgb.b));
    float sat = (cMax > 1e-5) ? ((cMax - cMin) / cMax) : 0.0;
    rgb *= smoothstep(0.05, 0.25, sat);
  }
  return rgb * scale;
}

void main() {
  float scaleY = max(u_resolution.y, 1.0) / 1080.0;
  float pulse = clamp(u_soundKeys.x * 0.7 + u_beat * 0.5, 0.0, 1.5);
  float radPx = max(u_glowRadius, 0.0) * scaleY * max(u_widthX, 0.05) * (1.0 + pulse * max(u_beatWidth, 0.0));
  if (radPx <= 0.001) {
    iota_FragColor = vec4(extractBright(v_uv), 1.0) * v_color;
    return;
  }

  float stepU = (radPx / float(HALF_TAPS)) / max(u_resolution.x, 1.0);

  // Smooth isotropic Gaussian (sigma = 0.40 of radius) — 100% separable, zero dots
  float sigma = 0.40;
  float inv2s2 = 0.5 / (sigma * sigma);

  vec3 acc = extractBright(v_uv);
  float wSum = 1.0;

  for (int i = 1; i <= HALF_TAPS; ++i) {
    float t = float(i) / float(HALF_TAPS);
    float w = exp(-(t * t) * inv2s2);
    float du = float(i) * stepU;
    acc += (extractBright(v_uv + vec2(du, 0.0)) + extractBright(v_uv - vec2(du, 0.0))) * w;
    wSum += 2.0 * w;
  }

  vec3 outRgb = acc / max(wSum, 1e-5);
  iota_FragColor = vec4(outRgb, 1.0) * v_color;
}
)glsl";

constexpr const char* kShaderSGlowV =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// ============================================================================
// S_Glow, Pass 2 of 2: Vertical blur + velvety falloff + tint
//
// Reads the horizontally blurred precomp from S_GlowH.glsl, blurs it
// vertically, and composites via Add (HDR glow) or Screen (softer roll-off).
// ============================================================================
// @param u_brightness float 2.40 0.0 6.0 "Glow Brightness"
// @param u_glowRadius float 80.0 0.0 200.0 "Glow Radius (px)"
// @param u_widthY float 1.00 0.1 4.0 "Vertical Stretch"
// @param u_falloffGamma float 0.85 0.2 2.5 "Falloff Gamma"
// @param u_saturation float 1.25 0.0 2.5 "Glow Saturation"
// @param u_glowTint color 1.000 0.280 0.380 1.0 "Glow Tint"
// @param u_tintMix float 0.00 0.0 1.0 "Tint Mix"
// @param u_highlightRolloff float 0.00 0.0 2.0 "Highlight Rolloff"
// @param u_beatBrightness float 0.35 0.0 2.0 "Beat Brightness Boost"
// @param u_beatWidth float 0.60 0.0 2.0 "Beat Radius Boost"
uniform float u_brightness;
uniform float u_glowRadius;
uniform float u_widthY;
uniform float u_falloffGamma;
uniform float u_saturation;
uniform vec4 u_glowTint;
uniform float u_tintMix;
uniform float u_highlightRolloff;
uniform float u_beatBrightness;
uniform float u_beatWidth;

const int HALF_TAPS = 44;
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 sampleH(vec2 uv) {
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
    return vec3(0.0);
  }
  return texture(u_texture, uv).rgb;
}

void main() {
  float scaleY = max(u_resolution.y, 1.0) / 1080.0;
  float pulse = clamp(u_soundKeys.x * 0.7 + u_beat * 0.5, 0.0, 1.5);
  float radPx = max(u_glowRadius, 0.0) * scaleY * max(u_widthY, 0.05) * (1.0 + pulse * max(u_beatWidth, 0.0));

  vec3 glow;
  if (radPx <= 0.001) {
    glow = max(sampleH(v_uv), vec3(0.0));
  } else {
    float stepV = (radPx / float(HALF_TAPS)) / max(u_resolution.y, 1.0);

    float sigma = 0.40;
    float inv2s2 = 0.5 / (sigma * sigma);

    vec3 acc = sampleH(v_uv);
    float wSum = 1.0;

    for (int i = 1; i <= HALF_TAPS; ++i) {
      float t = float(i) / float(HALF_TAPS);
      float w = exp(-(t * t) * inv2s2);
      float dv = float(i) * stepV;
      acc += (sampleH(v_uv + vec2(0.0, dv)) + sampleH(v_uv - vec2(0.0, dv))) * w;
      wSum += 2.0 * w;
    }

    glow = max(acc / max(wSum, 1e-5), vec3(0.0));
  }

  float rawLuma = dot(glow, LUMA);
  if (rawLuma > 1e-5 && abs(u_falloffGamma - 1.0) > 1e-4) {
    float shapedLuma = pow(rawLuma, max(u_falloffGamma, 0.05));
    glow *= shapedLuma / rawLuma;
  }

  float luma = dot(glow, LUMA);
  glow = max(mix(vec3(luma), glow, max(u_saturation, 0.0)), vec3(0.0));
  glow = mix(glow, vec3(dot(glow, LUMA)) * u_glowTint.rgb, clamp(u_tintMix, 0.0, 1.0));
  glow *= max(u_brightness, 0.0) * (1.0 + pulse * max(u_beatBrightness, 0.0));

  if (u_highlightRolloff > 1e-4) {
    glow = glow / (1.0 + glow * u_highlightRolloff);
  }

  float outA = clamp(max(glow.r, max(glow.g, glow.b)), 0.0, 1.0);
  iota_FragColor = vec4(glow, outA) * v_color;
}
)glsl";

constexpr const char* kShaderWaterDroplets =
R"glsl(#version 450 core

in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys; // (R1=Bass, R2=Mids, R3=Highs, Beat)

// --- Parameters ---
// @param u_rainAmount float 0.75 0.0 1.0 "Rain Amount"
// @param u_rainSpeed float 1.00 0.0 3.0 "Rain Speed"
// @param u_dropScale float 1.00 0.3 3.0 "Drop Scale"
// @param u_refraction float 0.42 0.0 1.5 "Refraction Strength"
// @param u_fogBlur float 0.01 0.0 0.05 "Condensation Blur"
// @param u_highlight float 0.35 0.0 1.5 "Specular Highlight"
// @param u_audioReact float 0.25 0.0 1.5 "Audio Shiver"
uniform float u_rainAmount;
uniform float u_rainSpeed;
uniform float u_dropScale;
uniform float u_refraction;
uniform float u_fogBlur;
uniform float u_highlight;
uniform float u_audioReact;

vec3 hash31(float p) {
  vec3 p3 = fract(vec3(p) * vec3(0.1031, 0.1030, 0.0973));
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.xxy + p3.yzz) * p3.zyx);
}

float hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

float saw(float b, float t) {
  return smoothstep(0.0, b, t) * smoothstep(1.0, b, t);
}

float staticDrops(vec2 uv, float t, float dropScale) {
  uv *= 36.0 * dropScale;
  vec2 id = floor(uv);
  vec2 gv = fract(uv) - 0.5;
  vec3 n = hash31(id.x * 107.45 + id.y * 3543.654);
  vec2 p = (n.xy - 0.5) * 0.7;
  float d = length(gv - p);
  float fade = saw(0.025, fract(t * 0.25 + n.z));
  return smoothstep(0.32, 0.0, d) * fract(n.z * 10.0) * fade;
}

vec2 dropLayer(vec2 uv, float t, float audioJitter, float dropScale) {
  vec2 origUv = uv;
  uv.y += t * 0.75;

  vec2 a = vec2(6.0, 1.0);
  vec2 grid = a * 2.0 * dropScale;
  vec2 id = floor(uv * grid);

  float colShift = hash12(vec2(id.x, 1.0));
  uv.y += colShift;
  id = floor(uv * grid);

  vec3 n = hash31(id.x * 35.2 + id.y * 2376.1);
  vec2 st = fract(uv * grid) - vec2(0.5, 0.0);

  float x = n.x - 0.5;
  float wy = origUv.y * 20.0;
  float wiggle = sin(wy + sin(wy));
  x += wiggle * (0.5 - abs(x)) * (n.z - 0.5);
  x += sin(t * 18.0 + n.y * 6.2831) * audioJitter * 0.035;
  x *= 0.7;

  float ti = fract(t + n.z);
  float y = (saw(0.85, ti) - 0.5) * 0.9 + 0.5;

  vec2 p = vec2(x, y);
  float d = length((st - p) * a.yx);
  float mainDrop = smoothstep(0.40, 0.0, d);

  float r = sqrt(smoothstep(1.0, y, st.y));
  float cd = abs(st.x - x);
  float trail = smoothstep(0.23 * r, 0.15 * r * r, cd);
  float trailFront = smoothstep(-0.02, 0.02, st.y - y);
  trail *= trailFront * r * r;

  float beadPhase = fract(uv.y * grid.y * 7.0) - 0.5;
  float bd = length(vec2(st.x - x, beadPhase * (6.0 / 7.0)));
  float trailBeads = smoothstep(0.18 * r, 0.0, bd) * trailFront * r * smoothstep(0.25, 0.75, n.z);

  return vec2(mainDrop + trailBeads * 0.85, trail);
}

vec2 evaluateRain(vec2 uv, float t, float l0, float l1, float l2, float audioJitter, float dropScale) {
  float s = staticDrops(uv, t, dropScale) * l0;
  vec2 m1 = dropLayer(uv, t, audioJitter, dropScale) * l1;
  vec2 m2 = dropLayer(uv * 1.75 + vec2(4.13, 1.71), t * 0.82, audioJitter, dropScale) * l2;

  float height = smoothstep(0.28, 1.0, s + m1.x + m2.x);
  float trail = max(m1.y * l0, m2.y * l1);
  return vec2(height, trail);
}

void main() {
  vec2 res = max(u_resolution, vec2(1.0));
  vec2 screenUv = (gl_FragCoord.xy - 0.5 * res) / res.y;

  float t = u_time * 0.25 * u_rainSpeed;
  float audioEnergy = clamp(max(u_beat, u_soundKeys.x), 0.0, 1.5) * max(u_audioReact, 0.0);
  float dropScale = max(u_dropScale, 0.15);

  float l0 = smoothstep(-0.2, 0.8, u_rainAmount) * 1.4;
  float l1 = smoothstep(0.10, 0.85, u_rainAmount) * 1.2;
  float l2 = smoothstep(0.25, 1.00, u_rainAmount) * 0.9;

  const float eps = 0.0012;
  vec2 c  = evaluateRain(screenUv, t, l0, l1, l2, audioEnergy, dropScale);
  float cx = evaluateRain(screenUv + vec2(eps, 0.0), t, l0, l1, l2, audioEnergy, dropScale).x;
  float cy = evaluateRain(screenUv + vec2(0.0, eps), t, l0, l1, l2, audioEnergy, dropScale).x;

  vec2 n = vec2(cx - c.x, cy - c.x);

  float uvYSign = (dFdy(v_uv.y) >= 0.0) ? 1.0 : -1.0;
  vec2 refractOffset = vec2(n.x, n.y * uvYSign) * u_refraction;
  vec2 sampleUv = clamp(v_uv + refractOffset, vec2(0.001), vec2(0.999));

  float clearMask = clamp(max(c.x * 1.4, c.y), 0.0, 1.0);
  float blurRadius = max(u_fogBlur, 0.0) * (1.0 - clearMask);

  vec4 col;
  if (blurRadius > 0.0005) {
    vec4 acc = texture(u_texture, sampleUv);
    float aspect = res.y / res.x;
    float angle = hash12(gl_FragCoord.xy) * 6.2831853;
    for (int i = 0; i < 8; ++i) {
      angle += 2.3999632;
      float rad = blurRadius * sqrt((float(i) + 0.5) / 8.0);
      vec2 tap = vec2(cos(angle) * aspect, sin(angle)) * rad;
      acc += texture(u_texture, clamp(sampleUv + tap, vec2(0.001), vec2(0.999)));
    }
    col = acc / 9.0;
  } else {
    col = texture(u_texture, sampleUv);
  }

  vec2 lightDir = normalize(vec2(-0.55, 0.85));
  float spec = pow(clamp(dot(normalize(vec3(n * 18.0, 1.0)).xy, lightDir), 0.0, 1.0), 4.0);
  float rim = smoothstep(0.02, 0.25, length(n)) * smoothstep(0.05, 0.4, c.x);
  col.rgb += (spec * 0.65 + rim * 0.35) * u_highlight * (1.0 + audioEnergy * 0.6);

  col *= v_color;
  col.a = clamp(col.a, 0.0, 1.0);
  iota_FragColor = col;
}
)glsl";

std::string appendSuffixBeforeExt(std::string_view fileName, int copyNumber) {
  const size_t dot = fileName.rfind('.');
  if (dot == std::string_view::npos) {
    return std::string(fileName) + "_" + std::to_string(copyNumber);
  }
  return std::string(fileName.substr(0, dot)) + "_" + std::to_string(copyNumber) +
         std::string(fileName.substr(dot));
}

}  // namespace


constexpr const char* kShaderCosmicEnvironment = R"glsl(#version 450 core
// @param u_starDensity float 1.0 0.0 2.5 "Star Density"
// @param u_starBrightness float 1.15 0.0 3.0 "Star Brightness"
// @param u_nebulaIntensity float 0.85 0.0 2.5 "Nebula Intensity"
// @param u_driftSpeed float 0.05 0.0 0.5 "Background Drift"
// @param u_nebulaColorA color #0f2544ff "Nebula Deep Color"
// @param u_nebulaColorB color #4d1e34ff "Nebula Warm Color"
// @param u_audioReactivity float 0.30 0.0 2.0 "Audio Reactivity"
in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys;
uniform float u_hdrGain;
uniform float u_opacity;
uniform int u_cubemapFace;

uniform float u_starDensity;
uniform float u_starBrightness;
uniform float u_nebulaIntensity;
uniform float u_driftSpeed;
uniform vec4 u_nebulaColorA;
uniform vec4 u_nebulaColorB;
uniform float u_audioReactivity;

float hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

vec2 hash22(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.xx + p3.yz) * p3.zy);
}

float hash13(vec3 p3) {
  p3 = fract(p3 * 0.1031);
  p3 += dot(p3, p3.zyx + 31.32);
  return fract((p3.x + p3.y) * p3.z);
}

vec3 hash33(vec3 p3) {
  p3 = fract(p3 * vec3(0.1031, 0.1030, 0.0973));
  p3 += dot(p3, p3.yxz + 33.33);
  return fract((p3.xxy + p3.yxx) * p3.zyx);
}

float vnoise2(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(
      mix(hash12(i + vec2(0.0, 0.0)), hash12(i + vec2(1.0, 0.0)), u.x),
      mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), u.x),
      u.y);
}

float vnoise3(vec3 p) {
  vec3 i = floor(p);
  vec3 f = fract(p);
  vec3 u = f * f * (3.0 - 2.0 * f);
  float n000 = hash13(i + vec3(0,0,0));
  float n100 = hash13(i + vec3(1,0,0));
  float n010 = hash13(i + vec3(0,1,0));
  float n110 = hash13(i + vec3(1,1,0));
  float n001 = hash13(i + vec3(0,0,1));
  float n101 = hash13(i + vec3(1,0,1));
  float n011 = hash13(i + vec3(0,1,1));
  float n111 = hash13(i + vec3(1,1,1));
  return mix(
      mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y),
      mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y),
      u.z);
}

float fbm2(vec2 p) {
  float v = 0.0;
  float a = 0.5;
  mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
  for (int i = 0; i < 5; ++i) {
    v += a * vnoise2(p);
    p = rot * p * 2.03 + vec2(17.1, 31.7);
    a *= 0.5;
  }
  return v;
}

float fbm3(vec3 p) {
  float v = 0.0;
  float a = 0.5;
  for (int i = 0; i < 5; ++i) {
    v += a * vnoise3(p);
    p = p * 2.03 + vec3(13.7, 29.3, 41.1);
    a *= 0.5;
  }
  return v;
}

vec3 starColorFromTemp(float t) {
  vec3 cBlue = vec3(0.68, 0.82, 1.00);
  vec3 cWhite = vec3(0.98, 0.97, 0.96);
  vec3 cGold = vec3(1.00, 0.85, 0.64);
  vec3 cAmber = vec3(1.00, 0.60, 0.38);
  if (t < 0.35) return mix(cBlue, cWhite, t / 0.35);
  if (t < 0.75) return mix(cWhite, cGold, (t - 0.35) / 0.40);
  return mix(cGold, cAmber, (t - 0.75) / 0.25);
}

vec3 cubemapDirection(int face, vec2 uv) {
  vec2 s = uv * 2.0 - 1.0;
  if (face == 0) return normalize(vec3( 1.0, -s.y, -s.x));
  if (face == 1) return normalize(vec3(-1.0, -s.y,  s.x));
  if (face == 2) return normalize(vec3( s.x,  1.0,  s.y));
  if (face == 3) return normalize(vec3( s.x, -1.0, -s.y));
  if (face == 4) return normalize(vec3( s.x, -s.y,  1.0));
  return normalize(vec3(-s.x, -s.y, -1.0));
}

vec3 starLayer3D(vec3 dir, float scale, float seedOffset, float density, float angPx, float timeSec) {
  vec3 p = dir * scale;
  vec3 id = floor(p);
  vec3 acc = vec3(0.0);
  float thresh = clamp(1.0 - 0.13 * density, 0.35, 0.996);

  for (int oz = -1; oz <= 1; ++oz) {
    for (int oy = -1; oy <= 1; ++oy) {
      for (int ox = -1; ox <= 1; ++ox) {
        vec3 cell = id + vec3(float(ox), float(oy), float(oz));
        float exist = hash13(cell * 1.37 + seedOffset);
        if (exist < thresh) continue;

        vec3 rnd = hash33(cell + seedOffset * 2.13);
        vec3 starDir = normalize(cell + 0.15 + 0.70 * rnd);
        float angDist = length(dir - starDir);

        float magRnd = hash13(cell * 2.71 + seedOffset * 4.19);
        float mag = pow(magRnd, 6.5);
        float coreRad = max(0.0009, angPx * 0.72) * (0.65 + 0.95 * mag);
        if (angDist > coreRad * 9.0) continue;

        float core = exp(-(angDist * angDist) / max(coreRad * coreRad, 1e-7));
        float halo = exp(-angDist / max(coreRad * 2.2, 1e-5)) * (0.03 + 0.15 * mag);
        float twinkle = 0.93 + 0.07 * sin(timeSec * (1.1 + 2.0 * rnd.x) + rnd.y * 62.83);
        vec3 sCol = starColorFromTemp(hash13(cell * 3.91 + seedOffset));
        float lum = (0.18 + 3.2 * mag) * twinkle;
        acc += sCol * (core + halo) * lum;
      }
    }
  }
  return acc;
}

vec3 starLayer2D(vec2 p, float scale, float seedOffset, float density, float pxScale, float timeSec) {
  vec2 gp = p * scale;
  vec2 id = floor(gp);
  vec2 gv = fract(gp) - 0.5;

  vec3 acc = vec3(0.0);
  float thresh = clamp(1.0 - 0.16 * density, 0.35, 0.996);

  for (int oy = -1; oy <= 1; ++oy) {
    for (int ox = -1; ox <= 1; ++ox) {
      vec2 cell = id + vec2(float(ox), float(oy));
      float exist = hash12(cell * 1.37 + seedOffset * 2.13);
      if (exist < thresh) continue;

      vec2 rnd = hash22(cell + seedOffset);
      vec2 offset = (rnd - 0.5) * 0.76;
      vec2 d = gv - vec2(float(ox), float(oy)) - offset;
      float dist = length(d);

      float magRnd = hash12(cell * 2.71 + seedOffset * 5.31);
      float mag = pow(magRnd, 7.2);
      float pxCell = pxScale * scale;
      float coreRadius = max(0.006, pxCell * 0.62) * (0.72 + 1.05 * mag);

      float core = exp(-(dist * dist) / max(coreRadius * coreRadius, 1e-6));
      float halo = exp(-dist / max(coreRadius * 2.6, 1e-4)) * (0.04 + 0.18 * mag);

      float glint = 0.0;
      if (mag > 0.58) {
        float ax = exp(-abs(d.y) / max(coreRadius * 0.55, 1e-4)) * exp(-abs(d.x) / max(coreRadius * 7.5, 1e-3));
        float ay = exp(-abs(d.x) / max(coreRadius * 0.55, 1e-4)) * exp(-abs(d.y) / max(coreRadius * 7.5, 1e-3));
        glint = (ax + ay) * 0.24 * smoothstep(0.58, 0.96, mag);
      }

      float twinkle = 0.93 + 0.07 * sin(timeSec * (1.1 + 2.0 * rnd.x) + rnd.y * 62.83);
      vec3 sCol = starColorFromTemp(hash12(cell * 3.91 + seedOffset));
      float lum = (0.14 + 2.6 * mag) * twinkle;
      acc += sCol * (core + halo + glint) * lum;
    }
  }
  return acc;
}

void main() {
  float react = clamp(u_audioReactivity, 0.0, 2.0);
  float energy = tanh(u_soundKeys.x * 0.45 + u_soundKeys.y * 0.35 + u_soundKeys.z * 0.25) * react;
  vec3 deepSpace = vec3(0.003, 0.004, 0.009);

  if (u_cubemapFace >= 0) {
    vec3 dir = cubemapDirection(u_cubemapFace, v_uv);
    float driftAng = u_time * u_driftSpeed * 0.06;
    float cd = cos(driftAng);
    float sd = sin(driftAng);
    vec3 rDir = vec3(cd * dir.x - sd * dir.z, dir.y, sd * dir.x + cd * dir.z);

    vec3 np = rDir * 2.4;
    vec3 q = vec3(fbm3(np + vec3(1.7, 9.2, 3.4)), fbm3(np + vec3(8.3, 2.8, 5.1)), fbm3(np + vec3(4.1, 6.5, 1.9)));
    float neb = fbm3(np + 1.8 * q);
    float ridge = 1.0 - abs(2.0 * fbm3(np * 1.7 + q * 1.3) - 1.0);
    ridge = pow(clamp(ridge, 0.0, 1.0), 2.6);

    float galPlane = dot(rDir, normalize(vec3(0.30, 0.90, -0.32)));
    float band = exp(-galPlane * galPlane * 7.5);
    float dust = smoothstep(0.34, 0.74, fbm3(np * 2.2 - q * 1.2));

    vec3 nebCol = mix(u_nebulaColorA.rgb, u_nebulaColorB.rgb, smoothstep(0.28, 0.76, q.x * 0.65 + q.y * 0.35));
    nebCol += vec3(0.16, 0.22, 0.36) * ridge * 0.42;
    float nebMask = (smoothstep(0.30, 0.84, neb) * 0.60 + ridge * 0.40) * (0.28 + 0.92 * band);
    nebMask *= (1.0 - 0.56 * dust);
    vec3 col = deepSpace + nebCol * nebMask * u_nebulaIntensity * (0.88 + 0.18 * energy);

    float dens = max(0.0, u_starDensity);
    if (dens > 0.001 && u_starBrightness > 0.001) {
      float angPx = 1.6 / max(u_resolution.y, 128.0);
      vec3 stars = vec3(0.0);
      stars += starLayer3D(rDir, 18.0, 11.3, dens * 0.75, angPx, u_time) * 1.05;
      stars += starLayer3D(rDir, 38.0, 37.9, dens * 0.95, angPx, u_time) * 0.68;
      stars += starLayer3D(rDir, 76.0, 73.1, dens * 1.15, angPx, u_time) * 0.38;
      col += stars * u_starBrightness * (1.0 + 0.12 * energy);
    }

    col *= max(0.0, u_hdrGain);
    iota_FragColor = vec4(col, u_opacity) * v_color;
    return;
  }

  float resY = max(u_resolution.y, 1.0);
  float aspect = u_resolution.x / resY;
  vec2 p = (v_uv - 0.5) * vec2(aspect, 1.0);
  float pxScale = 1.0 / resY;

  vec2 drift = vec2(u_time * u_driftSpeed * 0.12, -u_time * u_driftSpeed * 0.04);

  vec2 np = p * 1.35 + drift * 0.45;
  vec2 q = vec2(fbm2(np + vec2(1.7, 9.2)), fbm2(np + vec2(8.3, 2.8)));
  vec2 r = vec2(fbm2(np + 2.3 * q + vec2(3.1, 4.7) + drift * 0.20),
                fbm2(np + 2.3 * q + vec2(7.4, 1.2) - drift * 0.15));
  float neb = fbm2(np + 2.1 * r);
  float ridge = 1.0 - abs(2.0 * fbm2(np * 1.65 + r * 1.45) - 1.0);
  ridge = pow(clamp(ridge, 0.0, 1.0), 2.8);

  float band = exp(-pow((p.y * 0.85 - p.x * 0.32 + 0.04), 2.0) * 4.6);
  float dust = smoothstep(0.34, 0.74, fbm2(np * 2.15 - q * 1.35));

  vec3 nebCol = mix(u_nebulaColorA.rgb, u_nebulaColorB.rgb, smoothstep(0.28, 0.78, q.x * 0.65 + r.y * 0.35));
  nebCol += vec3(0.14, 0.20, 0.32) * ridge * 0.40;
  float nebMask = (smoothstep(0.30, 0.86, neb) * 0.62 + ridge * 0.38) * (0.32 + 0.85 * band);
  nebMask *= (1.0 - 0.58 * dust);
  vec3 col = deepSpace + nebCol * nebMask * u_nebulaIntensity * (0.82 + 0.18 * energy);

  float dens = max(0.0, u_starDensity);
  if (dens > 0.001 && u_starBrightness > 0.001) {
    vec3 stars = vec3(0.0);
    stars += starLayer2D(p + drift * 0.10, 20.0, 11.3, dens * 0.65, pxScale, u_time) * 1.00;
    stars += starLayer2D(p + drift * 0.18, 42.0, 37.9, dens * 0.90, pxScale, u_time) * 0.68;
    stars += starLayer2D(p + drift * 0.28, 84.0, 73.1, dens * 1.15, pxScale, u_time) * 0.42;
    stars += starLayer2D(p + drift * 0.38, 155.0, 129.7, dens * 1.25, pxScale, u_time) * 0.24;
    col += stars * u_starBrightness * (1.0 + 0.12 * energy);
  }

  col *= max(0.0, u_hdrGain);
  iota_FragColor = vec4(col, u_opacity) * v_color;
}
)glsl";

constexpr const char* kShaderBlackHoleCore = R"glsl(#version 450 core
// @param u_radius float 1.00 0.55 2.00 "Black Hole Radius"
// @param u_lensingStrength float 1.00 0.00 2.00 "Lensing Strength"
// @param u_photonRingIntensity float 1.25 0.00 3.50 "Photon Ring Intensity"
// @param u_diskIntensity float 1.55 0.00 3.50 "Accretion Disk Intensity"
// @param u_rotationSpeed float 0.65 0.00 3.00 "Disk Rotation Speed"
// @param u_diskTurbulence float 1.05 0.00 2.20 "Disk Turbulence"
// @param u_diskThickness float 0.24 0.06 0.60 "Disk Thickness"
// @param u_cameraTilt float 0.16 -0.60 0.60 "Camera Inclination"
// @param u_cameraYaw float 0.00 -3.14159 3.14159 "Camera Orbit Yaw"
// @param u_diskRoll float -0.12 -0.75 0.75 "Camera Roll"
// @param u_dopplerStrength float 0.65 0.00 1.20 "Relativistic Beaming"
// @param u_diskInnerColor color #ffd48aff "Disk Inner Color"
// @param u_diskOuterColor color #c43614ff "Disk Outer Color"
// @param u_audioReactivity float 0.65 0.00 2.00 "Audio Reactivity"
// @param u_qualitySteps int 80 32 128 "Raymarch Quality Steps"
in vec2 v_uv;
in vec4 v_color;
out vec4 iota_FragColor;

uniform sampler2D u_texture;
uniform samplerCube u_envCubemap;
uniform int u_hasEnvCubemap;
uniform float u_time;
uniform vec2 u_resolution;
uniform float u_beat;
uniform vec4 u_soundKeys;
uniform float u_hdrGain;
uniform float u_opacity;

uniform float u_radius;
uniform float u_lensingStrength;
uniform float u_photonRingIntensity;
uniform float u_diskIntensity;
uniform float u_rotationSpeed;
uniform float u_diskTurbulence;
uniform float u_diskThickness;
uniform float u_cameraTilt;
uniform float u_cameraYaw;
uniform float u_diskRoll;
uniform float u_dopplerStrength;
uniform vec4 u_diskInnerColor;
uniform vec4 u_diskOuterColor;
uniform float u_audioReactivity;
uniform int u_qualitySteps;

float hash12(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}

float vnoise2(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(
      mix(hash12(i + vec2(0.0, 0.0)), hash12(i + vec2(1.0, 0.0)), u.x),
      mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), u.x),
      u.y);
}

float fbmDisk(vec2 p) {
  float v = 0.0;
  float a = 0.5;
  mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
  for (int i = 0; i < 4; ++i) {
    v += a * vnoise2(p);
    p = rot * p * 2.05 + vec2(13.7, 29.3);
    a *= 0.5;
  }
  return v;
}

vec2 smoothFoldUv(vec2 uv) {
  vec2 t = abs(fract(uv * 0.5 + 0.5) * 2.0 - 1.0);
  return clamp(t, vec2(0.002), vec2(0.998));
}

// Evaluates rich, domain-warped Keplerian plasma color & optical depth in the disk plane
void evalDiskPlasma(vec2 xz,
                    vec3 rayDir,
                    float rs,
                    float timeSec,
                    float bass,
                    float mids,
                    float highs,
                    float beatPulse,
                    out vec3 outColor,
                    out float outAlpha) {
  outColor = vec3(0.0);
  outAlpha = 0.0;

  float r = length(xz);
  float rIn = rs * 2.15;
  float rOut = rs * 9.20;
  if (r < rIn * 0.88 || r > rOut * 1.02) return;

  float uRad = clamp((r - rIn) / max(rOut - rIn, 1e-4), 0.0, 1.0);
  float innerFade = smoothstep(rIn * 0.90, rIn * 1.18, r);
  float outerFade = pow(clamp(1.0 - uRad, 0.0, 1.0), 1.65);

  // Differential Keplerian orbital rotation -> sheared luminous spiral arms
  float angle = atan(xz.y, xz.x);
  float omega = u_rotationSpeed / pow(max(r / rIn, 0.85), 1.28);
  float swirlPhase = angle - timeSec * (omega * 1.35 + bass * 0.16);
  float spiralTwist = 3.10 * log(max(r / rIn, 0.5)) + 0.40 * bass * sin(r * 0.72 - timeSec * 1.0);
  float aRot = swirlPhase + spiralTwist;
  vec2 spiralP = vec2(cos(aRot), sin(aRot)) * (1.25 + 2.75 * pow(uRad, 0.72));

  // Two-stage domain-warped FBM filaments + sheared concentric plasma rings
  float turb = max(0.0, u_diskTurbulence) * (1.0 + 0.42 * bass);
  vec2 warp = vec2(
      fbmDisk(spiralP * 1.35 + vec2(0.0, timeSec * 0.14)),
      fbmDisk(spiralP * 1.35 + vec2(5.2, -timeSec * 0.12))) - 0.5;
  float fBase = fbmDisk(spiralP * 2.05 + warp * (1.65 * turb));
  float fMid = fbmDisk(spiralP * 4.40 - warp * (1.20 * turb) + vec2(timeSec * 0.18, 2.7));
  float fFine = vnoise2(spiralP * 10.5 + warp * 2.3 + vec2(-timeSec * 0.38, 7.1));

  // Concentric sheared plasma lanes + turbulent dark dust gaps
  float rings = 0.40 + 0.60 * pow(0.5 + 0.5 * sin(r * 5.2 / rs - timeSec * 0.72 + fBase * 4.8), 1.35);
  float filaments = smoothstep(0.14, 0.86, fBase * 0.58 + fMid * (0.42 + 0.18 * mids));
  float fineSpark = mix(1.0, 0.76 + 0.56 * fFine, 0.32 + 0.45 * highs);
  float ripple = 1.0 + 0.18 * beatPulse * exp(-pow((uRad - fract(timeSec * 0.35)) * 5.2, 2.0));

  float density = innerFade * outerFade * (0.22 + 1.05 * filaments) * rings * fineSpark;
  if (density < 0.002) return;

  // Relativistic Doppler beaming (approaching side brighter & hotter, receding side warmer & dimmer)
  vec3 tangVel = normalize(vec3(-xz.y, 0.0, xz.x));
  float doppler = dot(tangVel, -rayDir);
  float beam = pow(clamp(1.0 + 0.52 * u_dopplerStrength * doppler, 0.34, 2.15), 2.05);

  float temp = pow(clamp(1.0 - uRad, 0.0, 1.0), 1.32);
  vec3 hotWhite = vec3(1.00, 0.97, 0.92);
  vec3 baseCol = mix(u_diskOuterColor.rgb, u_diskInnerColor.rgb, smoothstep(0.04, 0.78, temp));
  float hotBoost = smoothstep(0.50, 1.0, temp) * (0.55 + 0.45 * max(0.0, doppler));
  baseCol = mix(baseCol, hotWhite, clamp(hotBoost * 0.78, 0.0, 0.88));
  baseCol *= mix(vec3(1.10, 0.80, 0.64), vec3(0.92, 0.98, 1.14), clamp(0.5 + 0.5 * doppler * u_dopplerStrength, 0.0, 1.0));

  float radialEnergy = 0.48 + 2.45 * pow(temp, 1.55);
  outColor = baseCol * density * radialEnergy * beam * ripple * u_diskIntensity * (1.0 + 0.18 * beatPulse);
  outAlpha = clamp(density * (0.55 + 0.85 * temp), 0.0, 1.0);
}

void main() {
  float resY = max(u_resolution.y, 1.0);
  float aspect = u_resolution.x / resY;
  float minDim = max(min(u_resolution.x, u_resolution.y), 1.0);
  vec2 ndc = (v_uv - 0.5) * (u_resolution / minDim);

  float cr = cos(u_diskRoll);
  float sr = sin(u_diskRoll);
  vec2 ndcRolled = mat2(cr, -sr, sr, cr) * ndc;

  float react = clamp(u_audioReactivity, 0.0, 2.0);
  float bass = tanh(u_soundKeys.x * 0.95) * react;
  float mids = tanh(u_soundKeys.y * 0.95) * react;
  float highs = tanh(u_soundKeys.z * 0.95) * react;
  float beatPulse = tanh(u_beat * 0.85) * react;

  float rs = clamp(u_radius, 0.50, 2.20);
  float camDist = 17.0;
  float tilt = u_cameraTilt;
  float yaw = u_cameraYaw;
  vec3 camPos = vec3(sin(yaw) * cos(tilt) * camDist, sin(tilt) * camDist, cos(yaw) * cos(tilt) * camDist);
  vec3 camFwd = normalize(-camPos);
  vec3 camRight = normalize(cross(camFwd, vec3(0.0, 1.0, 0.0)));
  vec3 camUp = cross(camRight, camFwd);

  float fovScale = 0.84;
  vec3 initDir = normalize(camFwd + (camRight * ndcRolled.x + camUp * ndcRolled.y) * fovScale);

  vec3 pos = camPos;
  vec3 dir = initDir;

  vec3 angMom = cross(pos, dir);
  float h2 = dot(angMom, angMom);
  float lensFactor = 1.5 * rs * clamp(u_lensingStrength, 0.0, 2.5) * h2;

  int maxSteps = clamp(u_qualitySteps, 32, 128);
  float stepBudgetScale = 80.0 / float(maxSteps);

  vec3 accumLight = vec3(0.0);
  float transmittance = 1.0;
  bool hitHorizon = false;
  float minR = 1e9;
  float photonAccum = 0.0;

  for (int i = 0; i < 128; ++i) {
    if (i >= maxSteps) break;

    float r = length(pos);
    minR = min(minR, r);

    if (r <= rs * 1.01) {
      hitHorizon = true;
      break;
    }

    if (r > 34.0 && dot(pos, dir) > 0.0) {
      break;
    }

    // Strictly spherically-symmetric adaptive RK2 step -> guarantees a perfectly circular shadow & photon ring!
    float dt = clamp(r * 0.082, 0.060 * rs, 0.95) * stepBudgetScale;

    float r2 = r * r;
    float invR5 = 1.0 / max(r2 * r2 * r, 1e-4);
    vec3 acc0 = -lensFactor * pos * invR5;

    vec3 midPos = pos + dir * (0.5 * dt);
    vec3 midDir = normalize(dir + acc0 * (0.5 * dt));
    float mr = length(midPos);
    float mr2 = mr * mr;
    float invMR5 = 1.0 / max(mr2 * mr2 * mr, 1e-4);
    vec3 accMid = -lensFactor * midPos * invMR5;

    vec3 nextPos = pos + midDir * dt;
    vec3 nextDir = normalize(dir + accMid * dt);

    // Smooth photon-sphere grazing accumulation (peaks at r = 1.50 * Rs)
    float psDist = (mr - rs * 1.50) / (rs * 0.10);
    photonAccum += exp(-psDist * psDist) * dt / max(rs, 0.1);

    if (u_diskIntensity > 0.001 && transmittance > 0.005) {
      // 1. Exact analytical equatorial plane crossing (crisp, gap-free primary + lensed upper/lower disk images!)
      if (pos.y * nextPos.y <= 0.0) {
        float tCross = abs(pos.y) / max(abs(pos.y) + abs(nextPos.y), 1e-5);
        vec3 crossPos = mix(pos, nextPos, tCross);
        vec3 dCol;
        float dAlpha;
        evalDiskPlasma(crossPos.xz, midDir, rs, u_time, bass, mids, highs, beatPulse, dCol, dAlpha);
        if (dAlpha > 0.001) {
          float thickScale = clamp(u_diskThickness * 3.8, 0.35, 1.85);
          float grazing = clamp(0.45 / max(abs(midDir.y), 0.22), 0.45, 1.85);
          float layerOpacity = 1.0 - exp(-dAlpha * thickScale * grazing * 0.95);
          accumLight += transmittance * dCol * thickScale * grazing * 0.72;
          transmittance *= (1.0 - layerOpacity);
        }
      }

      // 2. Soft volumetric corona above & below the equatorial plane for 3D thickness
      float halfH = max(0.08, u_diskThickness * rs * 1.15);
      if (abs(midPos.y) < halfH * 2.2) {
        float yN = midPos.y / halfH;
        float vProf = exp(-yN * yN * 2.2);
        vec3 vCol;
        float vAlpha;
        evalDiskPlasma(midPos.xz, midDir, rs, u_time, bass, mids, highs, beatPulse, vCol, vAlpha);
        if (vAlpha > 0.001) {
          float volAmt = vProf * dt * 0.28;
          accumLight += transmittance * vCol * volAmt;
          transmittance *= exp(-vAlpha * volAmt * 0.75);
        }
      }
    }

    pos = nextPos;
    dir = nextDir;
  }

  // Gravitational lensing: true 360° hardware cubemap lookup when available, else smooth 2D framebuffer fallback
  vec3 bgCol = vec3(0.0);
  if (!hitHorizon && transmittance > 0.002) {
    if (u_hasEnvCubemap != 0) {
      bgCol = texture(u_envCubemap, normalize(dir)).rgb;
    } else {
      vec3 delta = dir - initDir;
      float defMag = length(delta);
      float compressedMag = atan(defMag * 1.15) * 0.40;
      vec3 smoothDelta = (defMag > 1e-5) ? (delta * (compressedMag / defMag)) : vec3(0.0);

      vec2 defRolled = vec2(dot(smoothDelta, camRight), dot(smoothDelta, camUp)) / fovScale;
      vec2 defScreen = mat2(cr, sr, -sr, cr) * defRolled;
      vec2 lensedUv = v_uv + vec2(defScreen.x / max(aspect, 1e-4), defScreen.y);

      vec2 sampleUv = smoothFoldUv(lensedUv);
      bgCol = texture(u_texture, sampleUv).rgb;
    }
    float einsteinGlow = smoothstep(rs * 2.6, rs * 1.48, minR) * clamp(u_lensingStrength, 0.0, 1.5);
    bgCol *= (1.0 + 0.35 * einsteinGlow);
  }

  // Razor-sharp, perfectly circular HDR Photon Ring right at the critical shadow boundary
  vec3 photonRing = vec3(0.0);
  if (u_photonRingIntensity > 0.001 && !hitHorizon) {
    float ringEdge = exp(-pow((minR - rs * 1.50) / (rs * 0.085), 2.0));
    float ringGlow = smoothstep(0.18, 2.3, photonAccum) * 0.42 + ringEdge * 1.45;
    float ringAngle = atan(ndcRolled.y, ndcRolled.x);
    float shimmer = 0.92 + 0.14 * highs * sin(ringAngle * 8.0 - u_time * 3.0);
    vec3 ringCol = mix(u_diskInnerColor.rgb, vec3(1.0, 0.96, 0.88), 0.78);
    photonRing = ringCol * ringGlow * u_photonRingIntensity * shimmer * (1.0 + 0.16 * beatPulse) * transmittance;
  }

  // Pure zero-leakage pitch-black event horizon interior
  vec3 finalCol = hitHorizon ? accumLight : (accumLight + photonRing + bgCol * transmittance);

  finalCol *= max(0.0, u_hdrGain);
  iota_FragColor = vec4(finalCol, u_opacity) * v_color;
}
)glsl";

const std::vector<BuiltinShaderPreset>& listBuiltinShaderPresets() noexcept {
  static const std::vector<BuiltinShaderPreset> kPresets = {
      // Audio-Reactive
      {"bass_shockwave", "Bass Shockwave", "BassShockwave.glsl",
       BuiltinShaderCategory::AudioReactive, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Expanding radial bass shockwave ring with subtle chromatic fringe driven by SoundKeys bass and beat.",
       "linear", kShaderBassShockwave},
      {"beat_glitch", "Beat Glitch & Slice", "BeatGlitch.glsl",
       BuiltinShaderCategory::AudioReactive, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Beat-triggered horizontal slice displacement and RGB tear above threshold.",
       "linear", kShaderBeatGlitch},
      {"audio_warp", "3-Band Audio Warp", "AudioWarp.glsl",
       BuiltinShaderCategory::AudioReactive, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Bass radial zoom, mid-band UV swirl, and high-band shimmer driven by u_soundKeys.",
       "", kShaderAudioWarp},
      {"audio_nebula", "Audio-Reactive Nebula", "AudioNebula.glsl",
       BuiltinShaderCategory::AudioReactive, BuiltinShaderKind::Generator,
       "Alpha", "composition:0",
       "Domain-warped FBM nebula clouds reactive to bass, mids, highs, and beat.",
       "linear", kShaderAudioNebula},
      {"aurora_borealis", "Aurora Borealis & Starfield", "AuroraBorealis.glsl",
       BuiltinShaderCategory::AudioReactive, BuiltinShaderKind::Generator,
       "Alpha", "composition:0",
       "Multi-layer procedural aurora curtains and twinkling starfield reacting to bass, mids, highs, and beat.",
       "linear", kShaderAuroraBorealis},

      // Procedural & Fluid
      {"fluid_gradient", "Fluid Gradient (OKLab)", "FluidGradient.glsl",
       BuiltinShaderCategory::Procedural, BuiltinShaderKind::Generator,
       "Alpha", "composition:0",
       "Smooth OKLab domain-warped multi-stop gradient with perceptual color mixing.",
       "oklab", kShaderFluidGradient},
      {"liquid_flow", "Liquid Flow Ridges", "LiquidFlow.glsl",
       BuiltinShaderCategory::Procedural, BuiltinShaderKind::Generator,
       "Alpha", "composition:0",
       "Flowing iridescent silk plasma waves modulated by beat and bass.",
       "linear", kShaderLiquidFlow},
      {"voronoi_caustics", "Voronoi Caustics", "VoronoiCaustics.glsl",
       BuiltinShaderCategory::Procedural, BuiltinShaderKind::Generator,
       "Screen", "composition:0",
       "Animated cellular caustics and energy web that blends cleanly via Screen.",
       "linear", kShaderVoronoiCaustics},
      {"hyperdrive_tunnel", "Hyperdrive Tunnel", "HyperdriveTunnel.glsl",
       BuiltinShaderCategory::Procedural, BuiltinShaderKind::Generator,
       "Alpha", "composition:0",
       "Polar warp star tunnel accelerating on audio beat and bass hits.",
       "linear", kShaderHyperdriveTunnel},

      // Cinematic & Lens
      {"s_blur_h", "S_Blur Pass 1 (Horizontal)", "S_BlurH.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Pass 1 of two-pass separable 97-tap premultiplied Gaussian blur. Place inside a helper precomp before S_BlurV.",
       "", kShaderSBlurH},
      {"s_blur_v", "S_Blur Pass 2 (Vertical)", "S_BlurV.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Pass 2 of two-pass separable 97-tap Gaussian blur with brightness, saturation, and effect opacity grade.",
       "", kShaderSBlurV},
      {"s_glow_h", "S_Glow Pass 1 (Horizontal)", "S_GlowH.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Pass 1 of two-pass separable soft-threshold bloom extraction. Place inside a glow precomp before S_GlowV.",
       "", kShaderSGlowH},
      {"s_glow_v", "S_Glow Pass 2 (Vertical)", "S_GlowV.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Add", "composition:0",
       "Pass 2 of two-pass velvety glow composite with falloff gamma, tint mix, and beat boost (Blend = Add or Screen).",
       "linear", kShaderSGlowV},
      {"water_droplets", "Water Droplets (Rain on Glass)", "WaterDroplets.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Realistic refractive rain droplets, wet trails, and condensation fog over any layer or composition.",
       "", kShaderWaterDroplets},
      {"film_grain", "Analog Film Grain", "FilmGrain.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Luminance-weighted animated film grain to add organic texture and eliminate banding.",
       "", kShaderFilmGrain},
      {"optical_lens", "Optical Lens & Radial CA", "OpticalLens.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Barrel curvature, beat pump, and edge-weighted radial chromatic aberration.",
       "", kShaderOpticalLens},
      {"halation_streaks", "Halation & Anamorphic Streaks", "HalationStreaks.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Warm film halation glow combined with horizontal anamorphic highlight streaks.",
       "linear", kShaderHalationStreaks},

      {"cosmic_environment", "Cosmic Environment (Stars & Nebula)", "CosmicEnvironment.glsl",
       BuiltinShaderCategory::Procedural, BuiltinShaderKind::Generator,
       "Opaque", "composition:0",
       "Resolution-independent multi-scale procedural starfield with blackbody colors and domain-warped cosmic nebula.",
       "linear", kShaderCosmicEnvironment},
      {"black_hole_core", "Black Hole & Gravitational Lensing", "BlackHoleCore.glsl",
       BuiltinShaderCategory::CinematicLens, BuiltinShaderKind::PostFx,
       "Opaque", "composition:0",
       "3D Schwarzschild geodesic raymarched black hole with event horizon, HDR photon ring, Doppler-beamed accretion disk, and background gravitational lensing.",
       "linear", kShaderBlackHoleCore},

      // Geometric & Sci-Fi
      {"kaleidoscope", "Kaleidoscope Mirror", "Kaleidoscope.glsl",
       BuiltinShaderCategory::GeometricSciFi, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "N-fold polar symmetry with slow rotation and beat-reactive zoom.",
       "", kShaderKaleidoscope},
      {"synthwave_grid", "Synthwave Horizon Grid", "SynthwaveGrid.glsl",
       BuiltinShaderCategory::GeometricSciFi, BuiltinShaderKind::Generator,
       "Alpha", "composition:0",
       "Scrolling 3D perspective neon wireframe grid beneath a sliced retro sunset.",
       "linear", kShaderSynthwaveGrid},

      // Retro & Artistic
      {"crt_vhs", "CRT & VHS Simulation", "CrtVhs.glsl",
       BuiltinShaderCategory::RetroArtistic, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Curved CRT phosphor scanlines, VHS chroma bleed, and beat-reactive tracking jitter.",
       "", kShaderCrtVhs},
      {"halftone_dither", "Halftone & Bayer Dither", "HalftoneDither.glsl",
       BuiltinShaderCategory::RetroArtistic, BuiltinShaderKind::PostFx,
       "Alpha", "composition:0",
       "Stylized halftone dots and 4x4 ordered Bayer dithering with customizable ink/paper palette.",
       "linear", kShaderHalftoneDither},
  };
  return kPresets;
}

const BuiltinShaderPreset* findBuiltinShaderPreset(std::string_view id) noexcept {
  for (const auto& preset : listBuiltinShaderPresets()) {
    if (preset.id == id) {
      return &preset;
    }
  }
  return nullptr;
}

std::string_view builtinShaderCategoryName(BuiltinShaderCategory cat) noexcept {
  switch (cat) {
    case BuiltinShaderCategory::AudioReactive: return "Audio-Reactive";
    case BuiltinShaderCategory::Procedural: return "Procedural & Fluid";
    case BuiltinShaderCategory::CinematicLens: return "Cinematic & Lens";
    case BuiltinShaderCategory::GeometricSciFi: return "Geometric & Sci-Fi";
    case BuiltinShaderCategory::RetroArtistic: return "Retro & Artistic";
    default: return "Shaders";
  }
}

std::string instantiateBuiltinShaderAsset(iota::model::Project& project,
                                          const BuiltinShaderPreset& preset) {
  std::string chosen(preset.defaultFileName);
  if (project.localAssets.find(chosen) != project.localAssets.end()) {
    int n = 2;
    while (n < 1000) {
      const std::string cand = appendSuffixBeforeExt(preset.defaultFileName, n);
      if (project.localAssets.find(cand) == project.localAssets.end()) {
        chosen = cand;
        break;
      }
      ++n;
    }
  }
  project.localAssets[chosen] =
      std::vector<uint8_t>(preset.fragmentSource.begin(), preset.fragmentSource.end());
  return chosen;
}

}  // namespace iota::engine
