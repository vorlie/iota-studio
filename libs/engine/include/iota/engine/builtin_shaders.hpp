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

namespace iota::engine::shaders {

inline constexpr const char* kBufferVert = R"glsl(#version 450 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;

uniform mat4 u_projView;

out vec4 v_color;
out vec2 v_uv;

void main() {
  v_color = a_color;
  v_uv = a_uv;
  gl_Position = u_projView * vec4(a_pos, 1.0);
}
)glsl";

inline constexpr const char* kBufferFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texture;
uniform float u_hdrGain;

out vec4 fragColor;

void main() {
  vec4 c = v_color * texture(u_texture, v_uv);
  fragColor = vec4(c.rgb * u_hdrGain, clamp(c.a, 0.0, 1.0));
}
)glsl";

inline constexpr const char* kBufferFxLightFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texture;
uniform sampler2D u_texture2;

uniform float maskadd;
uniform float maskmul;
uniform float mask_l_add;
uniform float mask_l_mul;
uniform float tex2_y_add;
uniform float tex2_y_mul;
uniform float u_maskSpaceCanvas;
uniform vec2 u_canvasSize;
uniform float u_maskIsFbo;
uniform float u_maskInvertFinal;
uniform float u_maskPremulRgb;
uniform vec4 Color2;
uniform float saturation;
uniform float u_hdrGain;

out vec4 fragColor;

void main() {
  vec4 c = texture(u_texture, v_uv);
  float luma = dot(c.rgb, vec3(0.2125, 0.7154, 0.0721));
  c.rgb = mix(vec3(luma), c.rgb, saturation);
  c *= v_color;
  c.rgb = Color2.rgb * c.a + c.rgb;

  vec2 maskUv = vec2(v_uv.x, tex2_y_add + v_uv.y * tex2_y_mul);
  if (u_maskSpaceCanvas > 0.5) {
    vec2 screenUv = gl_FragCoord.xy / max(u_canvasSize, vec2(1.0));
    maskUv = (u_maskIsFbo > 0.5) ? screenUv : vec2(screenUv.x, 1.0 - screenUv.y);
  }
  vec4 m = texture(u_texture2, maskUv);
  float mAlpha = clamp(maskadd + m.a * maskmul, 0.0, 1.0);
  float mLuma = dot(m.rgb, vec3(0.2125, 0.7154, 0.0721));
  float mLight = clamp(mask_l_add + mLuma * mask_l_mul, 0.0, 1.0);
  float rawMask = mAlpha * mLight;
  float maskFactor = mix(rawMask, 1.0 - rawMask, u_maskInvertFinal);
  float rgbMask = mix(1.0, maskFactor, u_maskPremulRgb);

  fragColor = vec4(c.rgb * rgbMask * u_hdrGain, clamp(c.a * maskFactor, 0.0, 1.0));
}
)glsl";

inline constexpr const char* kBlurFullscreenVert = R"glsl(#version 450 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;

out vec2 v_uv;

void main() {
  v_uv = a_uv;
  gl_Position = vec4(a_pos.xy, 0.0, 1.0);
}
)glsl";

// Dual Kawase downsample pass (5 taps, energy-conserving).
inline constexpr const char* kKawaseDownFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 u_halfPixel;
uniform float u_offset;

out vec4 fragColor;

void main() {
  vec2 d = u_halfPixel * u_offset;
  vec4 sum = texture(u_texture, v_uv) * 4.0;
  sum += texture(u_texture, clamp(v_uv - d, 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv + d, 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv + vec2(d.x, -d.y), 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv - vec2(d.x, -d.y), 0.0, 1.0));
  fragColor = sum * 0.125;
}
)glsl";

// Dual Kawase upsample pass (8-tap tent filter + continuous fine-level mix).
inline constexpr const char* kKawaseUpFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform sampler2D u_fineTexture;
uniform vec2 u_halfPixel;
uniform float u_offset;
uniform float u_blend;

out vec4 fragColor;

void main() {
  vec2 d = u_halfPixel * u_offset;
  vec4 sum = vec4(0.0);
  sum += texture(u_texture, clamp(v_uv + vec2(-d.x * 2.0, 0.0), 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv + vec2(-d.x, d.y), 0.0, 1.0)) * 2.0;
  sum += texture(u_texture, clamp(v_uv + vec2(0.0, d.y * 2.0), 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv + vec2(d.x, d.y), 0.0, 1.0)) * 2.0;
  sum += texture(u_texture, clamp(v_uv + vec2(d.x * 2.0, 0.0), 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv + vec2(d.x, -d.y), 0.0, 1.0)) * 2.0;
  sum += texture(u_texture, clamp(v_uv + vec2(0.0, -d.y * 2.0), 0.0, 1.0));
  sum += texture(u_texture, clamp(v_uv + vec2(-d.x, -d.y), 0.0, 1.0)) * 2.0;
  vec4 blurred = sum / 12.0;
  if (u_blend < 0.999) {
    vec4 fine = texture(u_fineTexture, v_uv);
    fragColor = mix(fine, blurred, clamp(u_blend, 0.0, 1.0));
  } else {
    fragColor = blurred;
  }
}
)glsl";

// Separable Gaussian / Directional blur pass.
inline constexpr const char* kGaussianSepFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 u_stepUv;
uniform float u_radiusPx;
uniform int u_halfTaps;

out vec4 fragColor;

void main() {
  float r = max(u_radiusPx, 0.0);
  if (r < 0.05) {
    fragColor = texture(u_texture, v_uv);
    return;
  }
  int taps = clamp(u_halfTaps, 1, 32);
  float sigma = max(r * 0.45, 0.25);
  float invTwoSigma2 = 0.5 / (sigma * sigma);
  float stepScale = max(1.0, r / float(taps));

  vec4 acc = texture(u_texture, v_uv);
  float wSum = 1.0;
  for (int i = 1; i <= taps; ++i) {
    float dist = float(i) * stepScale;
    float w = exp(-(dist * dist) * invTwoSigma2);
    vec2 off = u_stepUv * dist;
    acc += texture(u_texture, clamp(v_uv + off, 0.0, 1.0)) * w;
    acc += texture(u_texture, clamp(v_uv - off, 0.0, 1.0)) * w;
    wSum += 2.0 * w;
  }
  fragColor = acc / wSum;
}
)glsl";

// Radial zoom blur with spatial interleaved gradient noise jitter.
inline constexpr const char* kRadialBlurFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 u_center;
uniform float u_strength;

out vec4 fragColor;

float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  float s = clamp(u_strength, 0.0, 0.85);
  if (s < 0.001) {
    fragColor = texture(u_texture, v_uv);
    return;
  }
  const int kSamples = 24;
  vec2 dir = v_uv - u_center;
  float jitter = ign(gl_FragCoord.xy) - 0.5;
  vec4 acc = vec4(0.0);
  float wSum = 0.0;
  for (int i = 0; i < kSamples; ++i) {
    float t = ((float(i) + 0.5 + jitter) / float(kSamples)) - 0.5;
    float w = exp(-2.2 * t * t);
    float scale = 1.0 - t * s;
    vec2 uv = clamp(u_center + dir * scale, 0.0, 1.0);
    acc += texture(u_texture, uv) * w;
    wSum += w;
  }
  fragColor = acc / max(wSum, 1e-5);
}
)glsl";

inline constexpr const char* kRgbSplitFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 dirAmount;
uniform vec3 splitColor0;
uniform vec3 splitColor1;
uniform vec3 splitColor2;
uniform float u_hdrGain;

out vec4 fragColor;

void main() {
  vec4 c0 = texture(u_texture, clamp(v_uv + dirAmount, 0.0, 1.0));
  vec4 c1 = texture(u_texture, v_uv);
  vec4 c2 = texture(u_texture, clamp(v_uv - dirAmount, 0.0, 1.0));

  vec3 rgb = c0.rgb * splitColor0 + c1.rgb * splitColor1 + c2.rgb * splitColor2;
  float alpha = (c0.a + c1.a + c2.a) / 3.0;
  vec4 outCol = vec4(rgb, alpha) * v_color;
  fragColor = vec4(outCol.rgb * u_hdrGain, clamp(outCol.a, 0.0, 1.0));
}
)glsl";

// Multi-sample shutter motion blur supporting translation, signed radial zoom, and rotation.
inline constexpr const char* kMotionBlurFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 u_posAmount;
uniform vec2 u_scaleAmount;
uniform float u_rotAmount;
uniform float u_shutterPhase;
uniform vec2 u_center;
uniform float u_aspect;
uniform int u_samples;
uniform float u_hdrGain;

out vec4 fragColor;

float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  float motionMag = length(u_posAmount) + length(u_scaleAmount) + abs(u_rotAmount);
  if (motionMag < 1e-5) {
    vec4 outCol = texture(u_texture, v_uv) * v_color;
    fragColor = vec4(outCol.rgb * u_hdrGain, clamp(outCol.a, 0.0, 1.0));
    return;
  }

  int count = clamp(u_samples, 4, 64);
  float jitter = ign(gl_FragCoord.xy) - 0.5;
  float aspect = max(u_aspect, 0.01);
  vec2 baseOffset = v_uv - u_center;
  vec4 acc = vec4(0.0);

  for (int i = 0; i < count; ++i) {
    float t = ((float(i) + 0.5 + jitter) / float(count)) - 0.5 + u_shutterPhase;
    vec2 p = baseOffset;

    if (abs(u_rotAmount) > 1e-5) {
      float a = t * u_rotAmount;
      float cs = cos(a);
      float sn = sin(a);
      vec2 q = vec2(p.x * aspect, p.y);
      vec2 rq = vec2(q.x * cs - q.y * sn, q.x * sn + q.y * cs);
      p = vec2(rq.x / aspect, rq.y);
    }

    vec2 zoom = max(vec2(0.25), vec2(1.0) + t * u_scaleAmount);
    p = p / zoom;

    vec2 sampleUv = clamp(p + u_center - t * u_posAmount, 0.0, 1.0);
    acc += texture(u_texture, sampleUv);
  }

  vec4 outCol = (acc / float(count)) * v_color;
  fragColor = vec4(outCol.rgb * u_hdrGain, clamp(outCol.a, 0.0, 1.0));
}
)glsl";

// Frame-rate-independent temporal accumulation shader for moving scene elements.
inline constexpr const char* kTemporalBlurFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_currentTex;
uniform sampler2D u_historyTex;
uniform float u_keepFactor;
uniform float u_currFlipY;
uniform int u_trailBlend;

out vec4 fragColor;

void main() {
  vec2 currUv = vec2(v_uv.x, mix(v_uv.y, 1.0 - v_uv.y, u_currFlipY));
  vec4 curr = texture(u_currentTex, currUv);
  vec4 prev = texture(u_historyTex, v_uv) * clamp(u_keepFactor, 0.0, 0.99);

  if (u_trailBlend == 1) {
    fragColor = max(curr, prev);
  } else if (u_trailBlend == 2) {
    vec3 currSdr = clamp(curr.rgb, 0.0, 1.0);
    vec3 prevSdr = clamp(prev.rgb, 0.0, 1.0);
    vec3 screenSdr = 1.0 - (1.0 - currSdr) * (1.0 - prevSdr);
    vec3 hdrExcess = max(curr.rgb - vec3(1.0), vec3(0.0)) + max(prev.rgb - vec3(1.0), vec3(0.0));
    fragColor = vec4(screenSdr + hdrExcess, max(curr.a, prev.a));
  } else {
    vec4 rawPrev = texture(u_historyTex, v_uv);
    fragColor = mix(curr, rawPrev, clamp(u_keepFactor, 0.0, 0.99));
  }
}
)glsl";

inline constexpr const char* kFxaaFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform float resolutionW;
uniform float resolutionH;

out vec4 fragColor;

float fxaaLuma(vec3 rgb) {
  return dot(rgb, vec3(0.299, 0.587, 0.114));
}

void main() {
  vec2 invRes = vec2(1.0 / max(resolutionW, 1.0), 1.0 / max(resolutionH, 1.0));
  vec3 rgbNW = texture(u_texture, v_uv + vec2(-1.0, -1.0) * invRes).rgb;
  vec3 rgbNE = texture(u_texture, v_uv + vec2( 1.0, -1.0) * invRes).rgb;
  vec3 rgbSW = texture(u_texture, v_uv + vec2(-1.0,  1.0) * invRes).rgb;
  vec3 rgbSE = texture(u_texture, v_uv + vec2( 1.0,  1.0) * invRes).rgb;
  vec4 texM  = texture(u_texture, v_uv);

  float lumaNW = fxaaLuma(rgbNW);
  float lumaNE = fxaaLuma(rgbNE);
  float lumaSW = fxaaLuma(rgbSW);
  float lumaSE = fxaaLuma(rgbSE);
  float lumaM  = fxaaLuma(texM.rgb);

  float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
  float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
  if ((lumaMax - lumaMin) < max(0.0312, lumaMax * 0.125)) {
    fragColor = texM;
    return;
  }

  vec2 dir;
  dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
  dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

  float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * (1.0 / 8.0)), 1.0 / 128.0);
  float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
  dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * invRes;

  vec3 rgbA = 0.5 * (
      texture(u_texture, v_uv + dir * (1.0 / 3.0 - 0.5)).rgb +
      texture(u_texture, v_uv + dir * (2.0 / 3.0 - 0.5)).rgb);
  vec3 rgbB = rgbA * 0.5 + 0.25 * (
      texture(u_texture, v_uv + dir * -0.5).rgb +
      texture(u_texture, v_uv + dir *  0.5).rgb);

  float lumaB = fxaaLuma(rgbB);
  vec3 finalRgb = (lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB;
  fragColor = vec4(finalRgb, texM.a);
}
)glsl";

// Particular-style 3D Particle vertex shader (stores DoF Circle-of-Confusion in a_pos.z).
inline constexpr const char* kParticleVert = R"glsl(#version 450 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;

uniform mat4 u_projView;

out vec4 v_color;
out vec2 v_uv;
out float v_softness;

void main() {
  v_color = a_color;
  v_uv = a_uv;
  v_softness = clamp(a_pos.z, 0.0, 1.0);
  gl_Position = u_projView * vec4(a_pos.xy, 0.0, 1.0);
}
)glsl";

// Procedural + textured sprite particle fragment shader with continuous DoF bokeh feathering.
inline constexpr const char* kParticleFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;
in float v_softness;

uniform sampler2D u_texture;
uniform int u_particleShape;  // 0=Sprite, 1=Sphere, 2=GlowSphere, 3=Star, 4=BokehRing, 5=Streaklet
uniform float u_feather;
uniform float u_premulRgb;
uniform float u_hdrGain;
uniform float u_layerFade;
uniform float u_glowSize;
uniform float u_glowOpacity;
uniform float u_glowFeather;

out vec4 fragColor;

void main() {
  vec2 p = v_uv * 2.0 - 1.0;
  float r = length(p);
  float f = clamp(u_feather + v_softness * (1.0 - u_feather), 0.02, 1.0);

  if (u_particleShape == 0) {
    vec4 tex = texture(u_texture, v_uv);
    float softMask = (v_softness > 0.005)
                         ? (1.0 - smoothstep(max(0.0, 1.0 - f), 1.0, r))
                         : 1.0;
    float a = clamp(v_color.a * tex.a * softMask * u_layerFade, 0.0, 1.0);
    if (a <= 0.002) {
      discard;
    }
    vec3 rgb = v_color.rgb * tex.rgb;
    if (u_premulRgb > 0.5) {
      rgb *= a;
    }
    fragColor = vec4(rgb * u_hdrGain, a);
    return;
  }

  if (u_particleShape != 5 && r >= 1.0) {
    discard;
  }

  float shapeA = 0.0;
  if (u_particleShape == 1) {
    // Soft shaded sphere
    shapeA = 1.0 - smoothstep(max(0.0, 1.0 - f), 1.0, r);
  } else if (u_particleShape == 2) {
    // Dual-zone Trapcode-style Glow Sphere: feathered inner core + wide outer halo
    float gSize = max(1.0, u_glowSize);
    float rCore = r * gSize;
    float coreA = 1.0 - smoothstep(max(0.0, 1.0 - f), 1.0, rCore);
    float gf = clamp(u_glowFeather, 0.05, 1.0);
    float haloBase = 1.0 - smoothstep(max(0.0, 1.0 - gf), 1.0, r);
    float haloA = pow(haloBase, mix(1.0, 2.2, gf)) * clamp(u_glowOpacity, 0.0, 1.0);
    shapeA = clamp(coreA + haloA * (1.0 - coreA), 0.0, 1.0);
  } else if (u_particleShape == 3) {
    // 4-point star glint + central core
    float k = mix(14.0, 4.5, f);
    float rays = exp(-abs(p.x) * k) * exp(-abs(p.y) * 2.8) +
                 exp(-abs(p.y) * k) * exp(-abs(p.x) * 2.8);
    float core = exp(-r * r * mix(10.0, 3.2, f));
    float mask = 1.0 - smoothstep(0.82, 1.0, r);
    shapeA = clamp((core * 0.85 + rays * 0.9) * mask, 0.0, 1.0);
  } else if (u_particleShape == 4) {
    // Optical lens BokehRing with bright rim
    float disc = 1.0 - smoothstep(max(0.0, 1.0 - f * 0.45), 1.0, r);
    float rim = smoothstep(0.48, 0.84, r) * (1.0 - smoothstep(0.88, 1.0, r));
    shapeA = clamp(disc * 0.42 + rim * 0.85, 0.0, 1.0);
  } else {
    // Streaklet / elongated spark
    float core = exp(-(p.y * p.y * 9.0 + p.x * p.x * 2.2));
    float mask = (1.0 - smoothstep(0.85, 1.0, abs(p.x))) * (1.0 - smoothstep(0.80, 1.0, abs(p.y)));
    shapeA = clamp(core * mask, 0.0, 1.0);
  }

  float a = clamp(v_color.a * shapeA * u_layerFade, 0.0, 1.0);
  if (a <= 0.002) {
    discard;
  }
  vec3 rgb = (u_premulRgb > 0.5) ? (v_color.rgb * a) : v_color.rgb;
  fragColor = vec4(rgb * u_hdrGain, a);
}
)glsl";

// Physical Bloom prefilter with Karis anti-flicker luminance weight and soft-knee threshold.
inline constexpr const char* kBloomPrefilterFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 u_texelSize;
uniform float u_exposure;
uniform float u_threshold;
uniform float u_softKnee;
uniform float u_anamorphic;

out vec4 fragColor;

vec3 sanitizeHdr(vec3 c) {
  vec3 safe = vec3(
      isnan(c.x) ? 0.0 : c.x,
      isnan(c.y) ? 0.0 : c.y,
      isnan(c.z) ? 0.0 : c.z);
  return clamp(safe, vec3(0.0), vec3(64.0));
}

vec3 extendedSrgbToLinear(vec3 c) {
  return vec3(
      c.r > 0.0 ? pow(c.r, 2.2) : 0.0,
      c.g > 0.0 ? pow(c.g, 2.2) : 0.0,
      c.b > 0.0 ? pow(c.b, 2.2) : 0.0);
}

vec3 applySoftThreshold(vec3 col, float thr, float kneeFrac) {
  float br = max(col.r, max(col.g, col.b));
  float knee = max(thr * clamp(kneeFrac, 0.0, 1.0), 1e-5);
  float soft = clamp(br - thr + knee, 0.0, 2.0 * knee);
  soft = (soft * soft) / (4.0 * knee);
  float contrib = max(soft, br - thr) / max(br, 1e-5);
  return col * max(contrib, 0.0);
}

void main() {
  vec2 off = u_texelSize * vec2(1.0 + clamp(u_anamorphic, 0.0, 1.0) * 1.5, 1.0);
  vec3 s0 = applySoftThreshold(extendedSrgbToLinear(sanitizeHdr(texture(u_texture, clamp(v_uv + vec2(-off.x, -off.y), 0.0, 1.0)).rgb)) * u_exposure, u_threshold, u_softKnee);
  vec3 s1 = applySoftThreshold(extendedSrgbToLinear(sanitizeHdr(texture(u_texture, clamp(v_uv + vec2( off.x, -off.y), 0.0, 1.0)).rgb)) * u_exposure, u_threshold, u_softKnee);
  vec3 s2 = applySoftThreshold(extendedSrgbToLinear(sanitizeHdr(texture(u_texture, clamp(v_uv + vec2(-off.x,  off.y), 0.0, 1.0)).rgb)) * u_exposure, u_threshold, u_softKnee);
  vec3 s3 = applySoftThreshold(extendedSrgbToLinear(sanitizeHdr(texture(u_texture, clamp(v_uv + vec2( off.x,  off.y), 0.0, 1.0)).rgb)) * u_exposure, u_threshold, u_softKnee);

  float w0 = 1.0 / (1.0 + dot(s0, vec3(0.2126, 0.7152, 0.0722)));
  float w1 = 1.0 / (1.0 + dot(s1, vec3(0.2126, 0.7152, 0.0722)));
  float w2 = 1.0 / (1.0 + dot(s2, vec3(0.2126, 0.7152, 0.0722)));
  float w3 = 1.0 / (1.0 + dot(s3, vec3(0.2126, 0.7152, 0.0722)));

  vec3 result = (s0 * w0 + s1 * w1 + s2 * w2 + s3 * w3) / max(w0 + w1 + w2 + w3, 1e-5);
  fragColor = vec4(max(result, vec3(0.0)), 1.0);
}
)glsl";

// Jimenez (SIGGRAPH 2014) 13-tap energy-conserving bloom downsample pass.
inline constexpr const char* kBloomDownFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec2 u_texelSize;
uniform float u_anamorphic;

out vec4 fragColor;

void main() {
  float aStretch = clamp(u_anamorphic, 0.0, 1.0);
  vec2 s = u_texelSize * vec2(1.0 + aStretch * 2.5, max(0.25, 1.0 - aStretch * 0.35));

  vec3 a = max(texture(u_texture, clamp(v_uv + vec2(-2.0 * s.x,  2.0 * s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 b = max(texture(u_texture, clamp(v_uv + vec2( 0.0,        2.0 * s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 c = max(texture(u_texture, clamp(v_uv + vec2( 2.0 * s.x,  2.0 * s.y), 0.0, 1.0)).rgb, vec3(0.0));

  vec3 d = max(texture(u_texture, clamp(v_uv + vec2(-2.0 * s.x,  0.0),       0.0, 1.0)).rgb, vec3(0.0));
  vec3 e = max(texture(u_texture, v_uv).rgb, vec3(0.0));
  vec3 f = max(texture(u_texture, clamp(v_uv + vec2( 2.0 * s.x,  0.0),       0.0, 1.0)).rgb, vec3(0.0));

  vec3 g = max(texture(u_texture, clamp(v_uv + vec2(-2.0 * s.x, -2.0 * s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 h = max(texture(u_texture, clamp(v_uv + vec2( 0.0,       -2.0 * s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 i = max(texture(u_texture, clamp(v_uv + vec2( 2.0 * s.x, -2.0 * s.y), 0.0, 1.0)).rgb, vec3(0.0));

  vec3 j = max(texture(u_texture, clamp(v_uv + vec2(-s.x,  s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 k = max(texture(u_texture, clamp(v_uv + vec2( s.x,  s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 l = max(texture(u_texture, clamp(v_uv + vec2(-s.x, -s.y), 0.0, 1.0)).rgb, vec3(0.0));
  vec3 m = max(texture(u_texture, clamp(v_uv + vec2( s.x, -s.y), 0.0, 1.0)).rgb, vec3(0.0));

  vec3 sum = e * 0.125;
  sum += (a + c + g + i) * 0.03125;
  sum += (b + d + f + h) * 0.0625;
  sum += (j + k + l + m) * 0.125;
  fragColor = vec4(max(sum, vec3(0.0)), 1.0);
}
)glsl";

// 9-tap tent filter bloom upsample pass with scatter blending.
inline constexpr const char* kBloomUpFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_coarseTex;
uniform sampler2D u_fineTex;
uniform vec2 u_texelSize;
uniform float u_scatter;
uniform float u_anamorphic;

out vec4 fragColor;

void main() {
  float aStretch = clamp(u_anamorphic, 0.0, 1.0);
  vec2 s = u_texelSize * vec2(1.0 + aStretch * 2.5, max(0.25, 1.0 - aStretch * 0.35));

  vec3 up = vec3(0.0);
  up += texture(u_coarseTex, clamp(v_uv + vec2(-s.x,  s.y), 0.0, 1.0)).rgb * 1.0;
  up += texture(u_coarseTex, clamp(v_uv + vec2( 0.0,  s.y), 0.0, 1.0)).rgb * 2.0;
  up += texture(u_coarseTex, clamp(v_uv + vec2( s.x,  s.y), 0.0, 1.0)).rgb * 1.0;

  up += texture(u_coarseTex, clamp(v_uv + vec2(-s.x,  0.0), 0.0, 1.0)).rgb * 2.0;
  up += texture(u_coarseTex, v_uv).rgb * 4.0;
  up += texture(u_coarseTex, clamp(v_uv + vec2( s.x,  0.0), 0.0, 1.0)).rgb * 2.0;

  up += texture(u_coarseTex, clamp(v_uv + vec2(-s.x, -s.y), 0.0, 1.0)).rgb * 1.0;
  up += texture(u_coarseTex, clamp(v_uv + vec2( 0.0, -s.y), 0.0, 1.0)).rgb * 2.0;
  up += texture(u_coarseTex, clamp(v_uv + vec2( s.x, -s.y), 0.0, 1.0)).rgb * 1.0;
  up *= (1.0 / 16.0);

  vec3 fine = max(texture(u_fineTex, v_uv).rgb, vec3(0.0));
  vec3 blended = mix(fine, max(up, vec3(0.0)), clamp(u_scatter, 0.05, 0.98));
  fragColor = vec4(max(blended, vec3(0.0)), 1.0);
}
)glsl";

// HDR composite + Filmic Tonemapping (ACES / AgX / PBR Neutral / Reinhard) + Color Grading + Dithering.
inline constexpr const char* kTonemapFrag = R"glsl(#version 450 core
in vec2 v_uv;

uniform sampler2D u_sceneTex;
uniform sampler2D u_bloomTex;
uniform int u_tonemapMode;  // 0=None, 1=ACES, 2=AgX, 3=PBRNeutral, 4=Reinhard
uniform float u_exposure;
uniform float u_bloomAmount;
uniform vec3 u_bloomTint;
uniform float u_contrast;
uniform float u_saturation;
uniform float u_gamma;
uniform float u_vignette;
uniform float u_dither;

out vec4 fragColor;

vec3 sanitizeHdr(vec3 c) {
  vec3 safe = vec3(
      isnan(c.x) ? 0.0 : c.x,
      isnan(c.y) ? 0.0 : c.y,
      isnan(c.z) ? 0.0 : c.z);
  return clamp(safe, vec3(0.0), vec3(64.0));
}

vec3 srgbToLinear(vec3 c) {
  return vec3(
      c.r > 0.0 ? pow(c.r, 2.2) : 0.0,
      c.g > 0.0 ? pow(c.g, 2.2) : 0.0,
      c.b > 0.0 ? pow(c.b, 2.2) : 0.0);
}

vec3 linearToSrgb(vec3 c) {
  c = clamp(c, 0.0, 1.0);
  return vec3(
      c.r > 0.0 ? pow(c.r, 1.0 / 2.2) : 0.0,
      c.g > 0.0 ? pow(c.g, 1.0 / 2.2) : 0.0,
      c.b > 0.0 ? pow(c.b, 1.0 / 2.2) : 0.0);
}

vec3 tonemapAces(vec3 color) {
  const mat3 kAcesInput = mat3(
      vec3(0.59719, 0.07600, 0.02840),
      vec3(0.35458, 0.90834, 0.13383),
      vec3(0.04823, 0.01566, 0.83777));
  const mat3 kAcesOutput = mat3(
      vec3( 1.60475, -0.10208, -0.00327),
      vec3(-0.53108,  1.10813, -0.07276),
      vec3(-0.07367, -0.00605,  1.07602));
  vec3 v = kAcesInput * color;
  vec3 a = v * (v + 0.0245786) - 0.000090537;
  vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
  return clamp(kAcesOutput * (a / b), 0.0, 1.0);
}

vec3 agxDefaultContrastApprox(vec3 x) {
  vec3 x2 = x * x;
  vec3 x4 = x2 * x2;
  return + 15.5 * x4 * x2
         - 40.14 * x4 * x
         + 31.96 * x4
         - 6.868 * x2 * x
         + 0.4298 * x2
         + 0.1191 * x
         - 0.00232;
}

vec3 tonemapAgx(vec3 val) {
  const mat3 kAgxInset = mat3(
      vec3(0.84247906, 0.04232824, 0.04237565),
      vec3(0.07843360, 0.87846864, 0.07843360),
      vec3(0.07922375, 0.07916613, 0.87914297));
  const mat3 kAgxOutset = mat3(
      vec3( 1.19687900, -0.05289685, -0.05297163),
      vec3(-0.09802088,  1.15190313, -0.09804345),
      vec3(-0.09902974, -0.09896118,  1.15107367));
  const float minEv = -12.47393;
  const float maxEv = 4.026069;

  val = kAgxInset * max(val, vec3(1e-10));
  val = clamp(log2(val), minEv, maxEv);
  val = (val - minEv) / (maxEv - minEv);
  val = agxDefaultContrastApprox(val);
  val = clamp(kAgxOutset * val, 0.0, 1.0);
  return vec3(
      val.r > 0.0 ? pow(val.r, 2.2) : 0.0,
      val.g > 0.0 ? pow(val.g, 2.2) : 0.0,
      val.b > 0.0 ? pow(val.b, 2.2) : 0.0);
}

vec3 tonemapPbrNeutral(vec3 color) {
  const float startCompression = 0.8 - 0.04;
  const float desaturation = 0.15;
  float x = min(color.r, min(color.g, color.b));
  float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
  color -= offset;
  float peak = max(color.r, max(color.g, color.b));
  if (peak < startCompression) return max(color, vec3(0.0));
  const float d = 1.0 - startCompression;
  float newPeak = 1.0 - d * d / (peak + d - startCompression);
  color *= newPeak / max(peak, 1e-6);
  float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
  return clamp(mix(color, vec3(newPeak), g), 0.0, 1.0);
}

vec3 tonemapReinhard(vec3 color) {
  float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
  if (luma <= 1e-6) return vec3(0.0);
  float mappedLuma = luma / (1.0 + luma);
  return clamp(color * (mappedLuma / luma), 0.0, 1.0);
}

void main() {
  vec4 sceneSample = texture(u_sceneTex, v_uv);
  vec3 lin = srgbToLinear(sanitizeHdr(sceneSample.rgb)) * max(u_exposure, 0.0);

  if (u_bloomAmount > 1e-4) {
    vec3 bloom = sanitizeHdr(texture(u_bloomTex, v_uv).rgb);
    lin += bloom * u_bloomAmount * u_bloomTint;
  }

  vec3 mapped;
  if (u_tonemapMode == 1) {
    mapped = tonemapAces(lin);
  } else if (u_tonemapMode == 2) {
    mapped = tonemapAgx(lin);
  } else if (u_tonemapMode == 3) {
    mapped = tonemapPbrNeutral(lin);
  } else if (u_tonemapMode == 4) {
    mapped = tonemapReinhard(lin);
  } else {
    mapped = clamp(lin, 0.0, 1.0);
  }

  vec3 rgb = linearToSrgb(mapped);
  rgb = clamp((rgb - 0.5) * u_contrast + 0.5, 0.0, 1.0);
  float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
  rgb = clamp(mix(vec3(luma), rgb, u_saturation), 0.0, 1.0);

  if (abs(u_gamma - 1.0) > 1e-4) {
    float invGamma = 1.0 / max(u_gamma, 0.1);
    rgb = vec3(
        rgb.r > 0.0 ? pow(rgb.r, invGamma) : 0.0,
        rgb.g > 0.0 ? pow(rgb.g, invGamma) : 0.0,
        rgb.b > 0.0 ? pow(rgb.b, invGamma) : 0.0);
  }

  if (u_vignette > 1e-4) {
    vec2 d = v_uv - vec2(0.5);
    float vig = 1.0 - clamp(dot(d, d) * 2.2 * u_vignette, 0.0, 0.92);
    rgb *= vig;
  }

  if (u_dither > 0.5) {
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    rgb = clamp(rgb + (n - 0.5) / 255.0, 0.0, 1.0);
  }

  fragColor = vec4(rgb, clamp(sceneSample.a, 0.0, 1.0));
}
)glsl";

// Sapphire-style multi-axis camera shake with Reflect/Tile/Clamp/No edge wrapping,
// curved shutter motion blur (Lagrange quadratic), crop input, and independent RGB channel split.
inline constexpr const char* kShakeFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec4 u_pose0;        // (offsetX, offsetY, zDist, tiltRad) at t - halfDt (unified / Green)
uniform vec4 u_pose1;        // at t
uniform vec4 u_pose2;        // at t + halfDt
uniform int u_splitChannels; // 0 = single unified trajectory, 1 = independent R/G/B trajectories
uniform vec4 u_poseR0;
uniform vec4 u_poseR1;
uniform vec4 u_poseR2;
uniform vec4 u_poseB0;
uniform vec4 u_poseB1;
uniform vec4 u_poseB2;
uniform vec4 u_crop;         // (cropLeft, cropRight, cropVMin, cropVMax)
uniform float u_aspect;
uniform int u_wrapX;         // 0=No, 1=Tile, 2=Reflect, 3=Clamp
uniform int u_wrapY;
uniform int u_samples;       // 1..48
uniform float u_hdrGain;

out vec4 fragColor;

float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

float wrapCoord(float c, int mode) {
  if (mode == 1) {
    return fract(c);
  } else if (mode == 2) {
    float m = mod(c, 2.0);
    return (m < 1.0) ? m : (2.0 - m);
  } else if (mode == 3) {
    return clamp(c, 0.0, 1.0);
  }
  return c;
}

vec4 sampleShakePose(vec4 pose, vec2 baseP, float aspect, float invAspect, vec4 cropRect, vec2 span) {
  vec2 p = baseP;

  if (abs(pose.w) > 1e-5) {
    float cs = cos(pose.w);
    float sn = sin(pose.w);
    vec2 q = vec2(p.x * aspect, p.y);
    vec2 rq = vec2(q.x * cs - q.y * sn, q.x * sn + q.y * cs);
    p = vec2(rq.x * invAspect, rq.y);
  }

  p *= max(pose.z, 0.05);
  vec2 uv = p + vec2(0.5) - pose.xy;

  if ((u_wrapX == 0 && (uv.x < cropRect.x || uv.x > cropRect.y)) ||
      (u_wrapY == 0 && (uv.y < cropRect.z || uv.y > cropRect.w))) {
    return vec4(0.0);
  }
  if (u_wrapX != 0) {
    uv.x = cropRect.x + wrapCoord((uv.x - cropRect.x) / span.x, u_wrapX) * span.x;
  }
  if (u_wrapY != 0) {
    uv.y = cropRect.z + wrapCoord((uv.y - cropRect.z) / span.y, u_wrapY) * span.y;
  }
  return texture(u_texture, uv);
}

vec4 evalCurve(vec4 p0, vec4 p1, vec4 p2, float s) {
  float w0 = 2.0 * (s - 0.5) * (s - 1.0);
  float w1 = -4.0 * s * (s - 1.0);
  float w2 = 2.0 * s * (s - 0.5);
  return p0 * w0 + p1 * w1 + p2 * w2;
}

vec4 sampleAtS(float s, vec2 baseP, float aspect, float invAspect, vec4 cropRect, vec2 span) {
  if (u_splitChannels == 0) {
    return sampleShakePose(evalCurve(u_pose0, u_pose1, u_pose2, s), baseP, aspect, invAspect, cropRect, span);
  }
  vec4 cR = sampleShakePose(evalCurve(u_poseR0, u_poseR1, u_poseR2, s), baseP, aspect, invAspect, cropRect, span);
  vec4 cG = sampleShakePose(evalCurve(u_pose0, u_pose1, u_pose2, s), baseP, aspect, invAspect, cropRect, span);
  vec4 cB = sampleShakePose(evalCurve(u_poseB0, u_poseB1, u_poseB2, s), baseP, aspect, invAspect, cropRect, span);
  return vec4(cR.r, cG.g, cB.b, (cR.a + cG.a + cB.a) / 3.0);
}

void main() {
  float aspect = max(u_aspect, 0.01);
  float invAspect = 1.0 / aspect;
  vec2 baseP = v_uv - vec2(0.5);
  float xMin = clamp(u_crop.x, 0.0, 0.48);
  float xMax = max(xMin + 1e-4, 1.0 - clamp(u_crop.y, 0.0, 0.48));
  float yMin = clamp(u_crop.z, 0.0, 0.48);
  float yMax = max(yMin + 1e-4, 1.0 - clamp(u_crop.w, 0.0, 0.48));
  vec4 cropRect = vec4(xMin, xMax, yMin, yMax);
  vec2 span = vec2(xMax - xMin, yMax - yMin);

  vec4 acc;
  if (u_samples <= 1) {
    acc = sampleAtS(0.5, baseP, aspect, invAspect, cropRect, span);
  } else {
    int count = clamp(u_samples, 2, 48);
    float jitter = ign(gl_FragCoord.xy) - 0.5;
    acc = vec4(0.0);
    for (int i = 0; i < count; ++i) {
      float s = clamp((float(i) + 0.5 + jitter) / float(count), 0.0, 1.0);
      acc += sampleAtS(s, baseP, aspect, invAspect, cropRect, span);
    }
    acc /= float(count);
  }
  vec4 outCol = acc * v_color;
  fragColor = vec4(outCol.rgb * u_hdrGain, clamp(outCol.a, 0.0, 1.0));
}
)glsl";

// Video Copilot Twitch-inspired multi-operator audio glitch shader (GLSL 450 + WebGL2 ES 3.00 safe).
inline constexpr const char* kTwitchFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texture;
uniform vec4 u_pose0;        // (slideX, slideY, scale, tiltRad) at t - halfDt
uniform vec4 u_pose1;        // at t
uniform vec4 u_pose2;        // at t + halfDt
uniform vec2 u_rgbSplit;     // Slide RGB split UV offset
uniform vec4 u_lightParams;  // (lightDelta, lightVignette, 0, 0)
uniform vec4 u_lightTint;    // RGBA flash tint
uniform vec4 u_colorParams;  // (colorMix, colorHueShift, colorSaturation, float(colorMode))
uniform vec4 u_colorTint;    // RGBA colorize tint
uniform vec4 u_blurParams;   // (blurRadius, blurDirX, blurDirY, float(blurDirection))
uniform vec4 u_sliceParams;  // (sliceStrength, float(sliceCount), sliceSeed, sliceRgbSplit)
uniform float u_aspect;
uniform int u_wrapX;         // 0=No, 1=Tile, 2=Reflect, 3=Clamp
uniform int u_wrapY;
uniform int u_samples;       // 1..32
uniform int u_colorSwapDir;
uniform float u_hdrGain;

out vec4 fragColor;

float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

float hash1(float n) {
  return fract(sin(n * 127.1 + 311.7) * 43758.5453123);
}

float wrapCoord(float c, int mode) {
  if (mode == 1) {
    return fract(c);
  } else if (mode == 2) {
    float m = mod(c, 2.0);
    return (m < 1.0) ? m : (2.0 - m);
  } else if (mode == 3) {
    return clamp(c, 0.0, 1.0);
  }
  return c;
}

vec4 sampleWrapped(vec2 uv) {
  if ((u_wrapX == 0 && (uv.x < 0.0 || uv.x > 1.0)) ||
      (u_wrapY == 0 && (uv.y < 0.0 || uv.y > 1.0))) {
    return vec4(0.0);
  }
  if (u_wrapX != 0 && (uv.x < 0.0 || uv.x > 1.0)) {
    uv.x = wrapCoord(uv.x, u_wrapX);
  }
  if (u_wrapY != 0 && (uv.y < 0.0 || uv.y > 1.0)) {
    uv.y = wrapCoord(uv.y, u_wrapY);
  }
  return texture(u_texture, uv);
}

vec4 sampleSplit(vec2 uv, vec2 splitOff) {
  if (dot(splitOff, splitOff) <= 1e-10) {
    return sampleWrapped(uv);
  }
  vec4 cR = sampleWrapped(uv + splitOff);
  vec4 cG = sampleWrapped(uv);
  vec4 cB = sampleWrapped(uv - splitOff);
  float a = max(cG.a, (cR.a + cG.a + cB.a) * 0.3333333);
  return vec4(cR.r, cG.g, cB.b, a);
}

vec4 evalCurve(vec4 p0, vec4 p1, vec4 p2, float s) {
  float w0 = 2.0 * (s - 0.5) * (s - 1.0);
  float w1 = -4.0 * s * (s - 1.0);
  float w2 = 2.0 * s * (s - 0.5);
  return p0 * w0 + p1 * w1 + p2 * w2;
}

vec2 transformPoseUv(vec4 pose, vec2 baseP, float aspect, float invAspect, float sliceShiftX) {
  if (abs(pose.w) <= 1e-5 && abs(pose.z - 1.0) <= 1e-5) {
    return v_uv - pose.xy + vec2(sliceShiftX, 0.0);
  }
  vec2 p = baseP;
  if (abs(pose.w) > 1e-5) {
    float cs = cos(pose.w);
    float sn = sin(pose.w);
    vec2 q = vec2(p.x * aspect, p.y);
    vec2 rq = vec2(q.x * cs - q.y * sn, q.x * sn + q.y * cs);
    p = vec2(rq.x * invAspect, rq.y);
  }
  p /= max(pose.z, 0.2);
  return p + vec2(0.5) - pose.xy + vec2(sliceShiftX, 0.0);
}

vec3 rgbToHsv(vec3 c) {
  vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
  vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
  vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
  float d = q.x - min(q.w, q.y);
  float e = 1.0e-6;
  return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 hsvToRgb(vec3 c) {
  vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
  vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
  return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

void main() {
  float aspect = max(u_aspect, 0.01);
  float invAspect = 1.0 / aspect;
  vec2 baseP = v_uv - vec2(0.5);

  float sliceShiftX = 0.0;
  float sliceSplitX = 0.0;
  if (u_sliceParams.x > 1e-5) {
    float bands = max(u_sliceParams.y, 2.0);
    float fineBand = floor(v_uv.y * bands);
    float coarseBand = floor(v_uv.y * (bands * 0.45));
    float bandId = mix(fineBand, coarseBand, step(0.5, hash1(coarseBand * 13.7 + u_sliceParams.z)));
    float gate = hash1(bandId * 17.3 + u_sliceParams.z * 31.7);
    if (gate > 0.56) {
      float bandStrength = (gate - 0.56) / 0.44;
      float dir = hash1(bandId * 53.1 + u_sliceParams.z * 11.3) * 2.0 - 1.0;
      sliceShiftX = bandStrength * dir * u_sliceParams.x;
      sliceSplitX = bandStrength * dir * u_sliceParams.w;
    }
  }

  vec2 totalSplit = u_rgbSplit + vec2(sliceSplitX, 0.0);
  int count = clamp(u_samples, 1, 32);
  float blurRad = u_blurParams.x;
  int blurMode = int(u_blurParams.w + 0.5);

  vec4 acc;
  if (count <= 1) {
    vec2 uv = transformPoseUv(u_pose1, baseP, aspect, invAspect, sliceShiftX);
    acc = sampleSplit(uv, totalSplit);
  } else {
    float dither = ign(gl_FragCoord.xy);
    float jitter = dither - 0.5;
    acc = vec4(0.0);
    for (int i = 0; i < 32; ++i) {
      if (i >= count) break;
      float s = clamp((float(i) + 0.5 + jitter) / float(count), 0.0, 1.0);
      vec4 pose = evalCurve(u_pose0, u_pose1, u_pose2, s);
      vec2 uv = transformPoseUv(pose, baseP, aspect, invAspect, sliceShiftX);
      if (blurRad > 1e-5) {
        vec2 bOff = vec2(0.0);
        if (blurMode == 1) {
          bOff = (s - 0.5) * blurRad * 2.2 * baseP;
        } else if (blurMode == 2) {
          float ang = float(i) * 2.3999632 + dither * 6.2831853;
          float rad = sqrt(clamp((float(i) + 0.5) / float(count), 0.0, 1.0)) * blurRad;
          bOff = vec2(cos(ang) * invAspect, sin(ang)) * rad;
        } else {
          bOff = (s - 0.5) * blurRad * 2.0 * u_blurParams.yz;
        }
        uv += bOff;
      }
      acc += sampleSplit(uv, totalSplit);
    }
    acc /= float(count);
  }

  vec3 col = acc.rgb;
  float colorMix = clamp(u_colorParams.x, 0.0, 1.0);
  if (colorMix > 1e-5) {
    int colorMode = int(u_colorParams.w + 0.5);
    float hdrScale = max(1.0, max(col.r, max(col.g, col.b)));
    vec3 ldr = col / hdrScale;
    vec3 fx = ldr;
    if (colorMode == 1) {
      float lum = dot(ldr, vec3(0.2126, 0.7152, 0.0722));
      fx = vec3(lum) * u_colorTint.rgb * u_colorTint.a * 1.45;
      vec3 hsv = rgbToHsv(max(fx, vec3(0.0)));
      hsv.y = clamp(hsv.y * u_colorParams.z, 0.0, 1.0);
      fx = hsvToRgb(hsv);
    } else if (colorMode == 2) {
      fx = max(vec3(1.0) - clamp(ldr, 0.0, 1.0), vec3(0.0));
    } else if (colorMode == 3) {
      fx = (u_colorSwapDir == 0) ? ldr.brg : ldr.gbr;
    } else {
      vec3 hsv = rgbToHsv(max(ldr, vec3(0.0)));
      hsv.x = fract(hsv.x + u_colorParams.y);
      hsv.y = clamp(hsv.y * mix(1.0, u_colorParams.z, colorMix), 0.0, 1.0);
      fx = hsvToRgb(hsv);
    }
    col = mix(col, fx * hdrScale, colorMix);
  }

  float lightDelta = u_lightParams.x;
  if (abs(lightDelta) > 1e-5) {
    float dist = length(baseP * vec2(aspect, 1.0)) * 1.41421356;
    if (lightDelta > 0.0) {
      float centerWeight = mix(1.0, clamp(1.25 - 0.55 * dist, 0.2, 1.25), u_lightParams.y);
      float boost = lightDelta * centerWeight;
      vec3 tintRgb = u_lightTint.rgb * u_lightTint.a;
      col = col * (1.0 + boost * tintRgb * 1.2) + tintRgb * (boost * 0.14 * acc.a);
    } else {
      float edgeWeight = mix(1.0, clamp(dist, 0.15, 1.6), u_lightParams.y);
      float darkScale = clamp(1.0 + lightDelta * edgeWeight, 0.02, 1.0);
      col *= darkScale;
    }
  }

  vec4 outCol = vec4(col, acc.a) * v_color;
  fragColor = vec4(outCol.rgb * u_hdrGain, clamp(outCol.a, 0.0, 1.0));
}
)glsl";

// Procedural GPU vertex shader for Bars element (paired with kBufferFrag).
inline constexpr const char* kBarsGpuVert = R"glsl(#version 450 core
uniform mat4 u_projView;
uniform sampler2D u_barHeightsTex;
uniform int u_barCount;
uniform int u_barTexRow;
uniform int u_curveMode;      // 0=None, 1=Linear, 2=CatmullRom, 3=CubicBSpline
uniform int u_curveSubs;      // 1..8
uniform int u_closedCurve;    // 0/1
uniform int u_closedShape;    // 0/1
uniform int u_renderCount;    // subdivided bar count
uniform int u_shapeKind;      // 0=Circle, 1=HorizontalLine
uniform vec4 u_rectCenterSize; // (cx, cy, rectW, rectH)
uniform float u_circleRad;
uniform float u_circleGap;
uniform int u_segKind;        // 0=Line, 1=Bars, 2=RoundBars, 3=SharpBars
uniform float u_heightMul;
uniform float u_fixedH;
uniform int u_hasFixed;       // 0/1
uniform int u_mirror;         // 0/1
uniform int u_flipEveryOther; // 0/1
uniform float u_halfWidth;
uniform vec4 u_colorFrom;
uniform vec4 u_colorTo;
uniform float u_colorOffset;
uniform int u_premulAlpha;    // 0/1

out vec4 v_color;
out vec2 v_uv;

const float kBarsPi = 3.14159265358979323846;
const float kBarsTwoPi = 6.28318530717958647692;

float sampleRawBar(int idx) {
  int n = max(u_barCount, 1);
  int clamped = (u_closedCurve != 0)
      ? (((idx % n) + n) % n)
      : clamp(idx, 0, n - 1);
  return texelFetch(u_barHeightsTex, ivec2(clamped, u_barTexRow), 0).r;
}

float sampleBarHeight(int b) {
  if (u_curveMode == 0 || u_curveSubs <= 1) {
    return sampleRawBar(b);
  }
  int subs = max(u_curveSubs, 1);
  int i = b / subs;
  int s = b - i * subs;
  float t = float(s) / float(subs);

  if (u_curveMode == 1) {
    float p1 = sampleRawBar(i);
    float p2 = sampleRawBar(i + 1);
    return mix(p1, p2, t);
  }

  float p0 = sampleRawBar(i - 1);
  float p1 = sampleRawBar(i);
  float p2 = sampleRawBar(i + 1);
  float p3 = sampleRawBar(i + 2);
  float t2 = t * t;
  float t3 = t2 * t;

  if (u_curveMode == 2) {
    float w0 = 0.5 * (-t + 2.0 * t2 - t3);
    float w1 = 0.5 * (2.0 - 5.0 * t2 + 3.0 * t3);
    float w2 = 0.5 * (t + 4.0 * t2 - 3.0 * t3);
    float w3 = 0.5 * (-t2 + t3);
    return p0 * w0 + p1 * w1 + p2 * w2 + p3 * w3;
  }

  float omt = 1.0 - t;
  float inv6 = 1.0 / 6.0;
  float w0 = (omt * omt * omt) * inv6;
  float w1 = (3.0 * t3 - 6.0 * t2 + 4.0) * inv6;
  float w2 = (-3.0 * t3 + 3.0 * t2 + 3.0 * t + 1.0) * inv6;
  float w3 = t3 * inv6;
  return p0 * w0 + p1 * w1 + p2 * w2 + p3 * w3;
}

void evalBarShapePoint(int b, out vec2 pt, out vec2 norm) {
  if (u_shapeKind == 1) {
    float t = (u_renderCount > 1) ? (float(b) / float(u_renderCount - 1)) : 0.5;
    pt = vec2(u_rectCenterSize.x - 0.5 * u_rectCenterSize.z + t * u_rectCenterSize.z,
              u_rectCenterSize.y);
    norm = vec2(0.0, -1.0);
    return;
  }
  float startAngle = -0.5 * kBarsPi + u_circleGap * kBarsPi;
  float sweep = (1.0 - u_circleGap) * kBarsTwoPi;
  float invDenom = (u_renderCount > 1 && u_circleGap > 1e-4)
      ? (1.0 / float(u_renderCount - 1))
      : (1.0 / float(max(u_renderCount, 1)));
  float ang = startAngle + (float(b) * invDenom) * sweep;
  norm = vec2(cos(ang), sin(ang));
  pt = u_rectCenterSize.xy + norm * u_circleRad;
}

void main() {
  int b = 0;
  vec2 pos = vec2(0.0);

  if (u_segKind == 0) {
    int iRaw = gl_VertexID / 2;
    int side = gl_VertexID - iRaw * 2;
    b = (u_closedShape != 0 && iRaw >= u_renderCount) ? 0 : iRaw;

    vec2 pt;
    vec2 norm;
    evalBarShapePoint(b, pt, norm);

    float h = sampleBarHeight(b) * u_heightMul;
    if (u_flipEveryOther != 0 && (b - (b / 2) * 2) != 0) {
      h = -h;
    }
    float hTarget = (side == 0)
        ? ((u_hasFixed != 0) ? h : ((u_mirror != 0) ? -h : 0.0))
        : ((u_hasFixed != 0) ? (h + u_fixedH) : h);
    pos = pt + norm * hTarget;
  } else if (u_segKind == 3) {
    b = gl_VertexID / 3;
    int v = gl_VertexID - b * 3;

    vec2 pt;
    vec2 norm;
    evalBarShapePoint(b, pt, norm);

    float rawH = sampleBarHeight(b) * u_heightMul;
    float hIn = (u_hasFixed != 0) ? rawH : ((u_mirror != 0) ? -rawH : 0.0);
    float hOut = (u_hasFixed != 0) ? (rawH + u_fixedH) : rawH;
    vec2 tanVec = vec2(-norm.y, norm.x) * u_halfWidth;

    if (v == 0) {
      pos = pt + norm * hIn - tanVec;
    } else if (v == 1) {
      pos = pt + norm * hIn + tanVec;
    } else {
      pos = pt + norm * hOut;
    }
  } else {
    b = gl_VertexID / 6;
    int triV = gl_VertexID - b * 6;
    int q = (triV == 0 || triV == 3) ? 0 : ((triV == 1) ? 1 : ((triV == 2 || triV == 4) ? 2 : 3));

    vec2 pt;
    vec2 norm;
    evalBarShapePoint(b, pt, norm);

    float rawH = sampleBarHeight(b) * u_heightMul;
    float hIn = (u_hasFixed != 0) ? rawH : ((u_mirror != 0) ? -rawH : 0.0);
    float hOut = (u_hasFixed != 0) ? (rawH + u_fixedH) : rawH;
    vec2 tanVec = vec2(-norm.y, norm.x) * u_halfWidth;
    float tipScale = (u_segKind == 2) ? 0.65 : 1.0;

    if (q == 0) {
      pos = pt + norm * hIn - tanVec;
    } else if (q == 1) {
      pos = pt + norm * hIn + tanVec;
    } else if (q == 2) {
      pos = pt + norm * hOut + tanVec * tipScale;
    } else {
      pos = pt + norm * hOut - tanVec * tipScale;
    }
  }

  float val = float(b) / float(max(1, u_renderCount - 1)) + u_colorOffset;
  float frac = val - floor(val);
  vec4 col = mix(u_colorFrom, u_colorTo, frac);
  if (u_premulAlpha != 0) {
    col.rgb *= col.a;
  }
  v_color = col;
  v_uv = vec2(0.5, 0.5);
  gl_Position = u_projView * vec4(pos, 0.0, 1.0);
}
)glsl";

// Instanced particle vertex shader (paired with kParticleFrag).
inline constexpr const char* kParticleInstancedVert = R"glsl(#version 450 core
layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec2 a_uvCorner;
layout(location = 2) in vec4 i_posSize;     // (cx, cy, halfW, halfH)
layout(location = 3) in vec3 i_angCocExtra; // (angle, coc, extraHalf)
layout(location = 4) in vec4 i_color;

uniform mat4 u_projView;
uniform float u_flipV;

out vec4 v_color;
out vec2 v_uv;
out float v_softness;

void main() {
  float ca = cos(i_angCocExtra.x);
  float sa = sin(i_angCocExtra.x);
  vec2 q = i_posSize.xy - vec2(ca, sa) * i_angCocExtra.z;
  vec2 rx = vec2(ca, sa) * i_posSize.z;
  vec2 ux = vec2(-sa, ca) * i_posSize.w;
  vec2 pos = q + rx * a_corner.x + ux * a_corner.y;

  v_color = i_color;
  v_uv = vec2(a_uvCorner.x, mix(a_uvCorner.y, 1.0 - a_uvCorner.y, u_flipV));
  v_softness = clamp(i_angCocExtra.y, 0.0, 1.0);
  gl_Position = u_projView * vec4(pos, 0.0, 1.0);
}
)glsl";

// Instanced 3D Particle Form vertex shader with GPU 3D fBM displacement & orbit camera
// (paired with kParticleFrag; GL 4.5 core & WebGL 2 compatible).
inline constexpr const char* kParticleFormVert = R"glsl(#version 450 core
layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec2 a_uvCorner;
layout(location = 2) in vec4 i_posSize;     // (baseX, baseY, baseZ, sizeScale)
layout(location = 3) in vec3 i_angCocExtra; // (u, v, w) normalized distribution coords
layout(location = 4) in vec4 i_color;

uniform mat4 u_projView;
uniform vec2 u_layerCenter;
uniform vec2 u_layerScale;
uniform float u_layerRot;
uniform vec3 u_formRotate;      // radians (X, Y, Z)
uniform float u_camOrbitYaw;    // radians
uniform float u_camOrbitPitch;  // radians
uniform float u_camDist;
uniform float u_focalPx;
uniform float u_particleSize;
uniform vec4 u_particleColor;
uniform float u_displaceStrength;
uniform float u_noiseScale;
uniform float u_time;
uniform float u_animSpeed;
uniform float u_timeOffset;
uniform int u_pfFieldCount;
uniform vec4 u_pfFieldA[8];
uniform vec4 u_pfFieldB[8];
uniform vec4 u_pfFieldC[8];

uniform sampler2D u_sourceMap;
uniform float u_srcEnabled;
uniform vec4 u_srcScaleOffset;  // (scaleX, scaleY, offsetX, offsetY)
uniform vec4 u_srcFlags;        // (flipX, flipY, isFbo, wrapRepeat)
uniform vec4 u_srcAspectColor;  // (aspectAdjX, aspectAdjY, colorMix, depthDisp)
uniform vec4 u_srcOpVis;        // (opChannel, opStrength, visChannel, visThreshold)
uniform vec4 u_srcSize;         // (sizeChannel, sizeMin, sizeMax, sizeInvert)
uniform vec4 u_dofParams;       // (focusDist, focusRange, maxBlur, bokehExpand)
uniform sampler2D u_spectrumTex;
uniform vec4 u_audioReact;      // (mode, strength, freqRange, harmonicWarp)
uniform vec4 u_shellParams;     // (clampRadius, rimFocus, audioSymmetry, 0.0)

out vec4 v_color;
out vec2 v_uv;
out float v_softness;

float pfHash31(vec3 p) {
  p = fract(p * 0.1031);
  p += dot(p, p.yzx + 33.33);
  return fract((p.x + p.y) * p.z);
}

float pfValueNoise3(vec3 p) {
  vec3 i = floor(p);
  vec3 f = fract(p);
  vec3 u = f * f * (3.0 - 2.0 * f);

  float n000 = pfHash31(i + vec3(0.0, 0.0, 0.0));
  float n100 = pfHash31(i + vec3(1.0, 0.0, 0.0));
  float n010 = pfHash31(i + vec3(0.0, 1.0, 0.0));
  float n110 = pfHash31(i + vec3(1.0, 1.0, 0.0));
  float n001 = pfHash31(i + vec3(0.0, 0.0, 1.0));
  float n101 = pfHash31(i + vec3(1.0, 0.0, 1.0));
  float n011 = pfHash31(i + vec3(0.0, 1.0, 1.0));
  float n111 = pfHash31(i + vec3(1.0, 1.0, 1.0));

  float nx00 = mix(n000, n100, u.x);
  float nx10 = mix(n010, n110, u.x);
  float nx01 = mix(n001, n101, u.x);
  float nx11 = mix(n011, n111, u.x);
  float nxy0 = mix(nx00, nx10, u.y);
  float nxy1 = mix(nx01, nx11, u.y);
  return mix(nxy0, nxy1, u.z) * 2.0 - 1.0;
}

float pfFbm3(vec3 p) {
  float sum = 0.0;
  float amp = 0.55;
  for (int o = 0; o < 3; ++o) {
    sum += pfValueNoise3(p) * amp;
    p = p * 2.03 + vec3(17.1, 31.7, 13.3);
    amp *= 0.5;
  }
  return sum;
}

vec3 pfRotX(vec3 v, float a) {
  float c = cos(a);
  float s = sin(a);
  return vec3(v.x, v.y * c - v.z * s, v.y * s + v.z * c);
}

vec3 pfRotY(vec3 v, float a) {
  float c = cos(a);
  float s = sin(a);
  return vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

vec3 pfRotZ(vec3 v, float a) {
  float c = cos(a);
  float s = sin(a);
  return vec3(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
}

vec3 pfEvalDisplacementField(int idx, vec3 pos, float time) {
  vec4 fa = u_pfFieldA[idx];
  vec4 fb = u_pfFieldB[idx];
  vec4 fc = u_pfFieldC[idx];
  int ftype = int(fa.x + 0.5);

  if (ftype == 1) {
    // Noise / Turbulence field (reuses pfFbm3)
    float strength = fa.y;
    if (strength <= 1e-4) return vec3(0.0);
    float scale = fa.z;
    float animSpeed = fa.w;
    float t = time * animSpeed + fb.w;
    float fi = float(idx);
    vec3 q = pos * scale + vec3(t * 0.45, t * 0.31, -t * 0.27) +
             vec3(fi * 23.7, fi * 11.3, -fi * 17.9);
    vec3 disp = vec3(
        pfFbm3(q),
        pfFbm3(q + vec3(19.7, 43.1, 11.3)),
        pfFbm3(q + vec3(-31.4, 17.9, 53.2)));
    return disp * strength * fb.xyz;
  }

  if (ftype == 2) {
    // Radial Wave field
    float amp = fa.y;
    if (abs(amp) <= 1e-4) return vec3(0.0);
    float wavelength = max(fa.z, 1.0);
    float animSpeed = fa.w;
    vec3 delta = pos - fb.xyz;
    float dist = length(delta);
    vec3 dir = (dist > 1e-3) ? (delta / dist) : vec3(0.0, 1.0, 0.0);
    float freq = max(fc.x, 0.01);
    float phase = (dist / wavelength) * 6.2831853 * freq - time * animSpeed * 6.2831853;
    float atten = exp(-max(fb.w, 0.0) * dist * 0.0025);
    return dir * (sin(phase) * amp * atten);
  }

  if (ftype == 3) {
    // Attractor / Repulsor point field (regularized near center)
    float strength = fa.y;
    if (strength <= 1e-4) return vec3(0.0);
    float radius = max(fa.z, 1.0);
    float modeSign = fa.w;  // -1.0 = Attract, +1.0 = Repel
    vec3 delta = pos - fb.xyz;
    float distSq = dot(delta, delta);
    float dist = sqrt(distSq);
    float safeDist = sqrt(distSq + 16.0);
    float u = clamp(safeDist / radius, 0.0, 1.0);
    float env = pow(1.0 - smoothstep(0.0, 1.0, u), max(fb.w, 0.1));
    float mag = strength * env;
    if (modeSign < 0.0) {
      mag = min(mag, dist * 0.92);
    }
    return (delta / safeDist) * (mag * modeSign);
  }

  return vec3(0.0);
}

float pfSelectSourceChannel(int ch, vec4 s, float luma) {
  if (ch == 1) return s.a;
  if (ch == 2) return luma;
  if (ch == 3) return luma * s.a;
  return 1.0;
}

void main() {
  vec3 pos = i_posSize.xyz;
  vec3 partRgb = i_color.rgb * u_particleColor.rgb;
  float partAlpha = i_color.a * u_particleColor.a;
  float sizeMul = 1.0;

  if (u_srcEnabled > 0.5) {
    vec2 uv = i_angCocExtra.xy;
    if (u_srcFlags.x > 0.5) uv.x = 1.0 - uv.x;
    if (u_srcFlags.y > 0.5) uv.y = 1.0 - uv.y;
    uv = (uv - 0.5) * u_srcAspectColor.xy + 0.5;
    uv = (uv - 0.5) / max(u_srcScaleOffset.xy, vec2(1e-3)) + 0.5 + u_srcScaleOffset.zw;

    bool outOfBounds = false;
    if (u_srcFlags.w > 0.5) {
      uv = fract(uv);
    } else {
      if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        outOfBounds = true;
      }
      uv = clamp(uv, 0.0, 1.0);
    }

    vec2 sampleUv = vec2(uv.x, (u_srcFlags.z > 0.5) ? (1.0 - uv.y) : uv.y);
    vec4 src = textureLod(u_sourceMap, sampleUv, 0.0);
    float luma = dot(src.rgb, vec3(0.2126, 0.7152, 0.0722));

    int visCh = int(u_srcOpVis.z + 0.5);
    float visVal = pfSelectSourceChannel(visCh, src, luma);
    if (outOfBounds || (visCh > 0 && visVal < u_srcOpVis.w)) {
      v_color = vec4(0.0);
      v_uv = a_uvCorner;
      v_softness = 0.0;
      gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
      return;
    }

    pos.z += (luma * src.a) * u_srcAspectColor.w;
    partRgb = mix(partRgb, src.rgb, clamp(u_srcAspectColor.z, 0.0, 1.0));

    int opCh = int(u_srcOpVis.x + 0.5);
    if (opCh > 0) {
      float opVal = pfSelectSourceChannel(opCh, src, luma);
      partAlpha *= mix(1.0, opVal, clamp(u_srcOpVis.y, 0.0, 1.0));
    }

    int szCh = int(u_srcSize.x + 0.5);
    if (szCh > 0) {
      float szVal = pfSelectSourceChannel(szCh, src, luma);
      if (u_srcSize.w > 0.5) szVal = 1.0 - szVal;
      sizeMul *= mix(u_srcSize.y, u_srcSize.z, clamp(szVal, 0.0, 1.0));
    }
  }

  if (u_displaceStrength > 1e-4) {
    float t = u_time * u_animSpeed + u_timeOffset;
    vec3 q = pos * u_noiseScale + vec3(t * 0.45, t * 0.31, -t * 0.27);
    vec3 disp = vec3(
        pfFbm3(q),
        pfFbm3(q + vec3(19.7, 43.1, 11.3)),
        pfFbm3(q + vec3(-31.4, 17.9, 53.2)));
    pos += disp * u_displaceStrength;
  }

  // Sequential composable displacement-field stack
  for (int fi = 0; fi < 8; ++fi) {
    if (fi >= u_pfFieldCount) break;
    pos += pfEvalDisplacementField(fi, pos, u_time);
  }

  // Per-particle GPU FFT Spectrum Audio React (reuses SceneRenderer's 256-bin spectrumTex)
  int arMode = int(u_audioReact.x + 0.5);
  if (arMode > 0 && u_audioReact.y > 1e-4) {
    float uSpec = i_angCocExtra.x;
    if (u_shellParams.z > 0.5) {
      uSpec = abs(uSpec * 2.0 - 1.0);
    }
    float freqBin = clamp(uSpec * clamp(u_audioReact.z, 0.05, 1.0), 0.0, 0.995);
    float specAmp = textureLod(u_spectrumTex, vec2(freqBin, 0.25), 0.0).r;
    float lat = i_angCocExtra.y;
    float foldEnv = 1.0;
    if (u_audioReact.w > 1e-4) {
      float wave = 0.55 + 0.45 * sin(lat * 6.2831853 * 2.0 - u_time * 1.8 + i_angCocExtra.x * 6.2831853 * 2.0);
      foldEnv = mix(1.0, wave, clamp(u_audioReact.w * 0.5, 0.0, 1.0));
    }
    // Smooth pole taper prevents longitude-seam tearing near spherical poles
    float poleTaper = smoothstep(0.0, 0.22, sin(clamp(lat, 0.0, 1.0) * 3.14159265));
    float dispMag = specAmp * u_audioReact.y * foldEnv * poleTaper;
    vec3 radDir = normalize(i_posSize.xyz + vec3(1e-5));
    if (arMode == 1) {
      // RadialInward (classic NCS silk ribbon fold inside a crisp ring)
      pos -= radDir * dispMag;
    } else if (arMode == 2) {
      // RadialOutward
      pos += radDir * dispMag;
    } else {
      // RadialBoth (oscillating inward/outward)
      float sgn = sin(lat * 6.2831853 * 2.0 + u_time * 2.2);
      pos += radDir * (dispMag * sgn);
    }
  }

  // Optional radial shell clamp: keeps outer sphere silhouette a razor-sharp unbroken circle
  if (u_shellParams.x > 0.5) {
    float origR = length(i_posSize.xyz);
    float curR = length(pos);
    if (origR > 1e-3 && curR > origR) {
      pos *= (origR / curR);
    }
  }

  // Form local Euler XYZ rotation
  pos = pfRotX(pos, u_formRotate.x);
  pos = pfRotY(pos, u_formRotate.y);
  pos = pfRotZ(pos, u_formRotate.z);

  // Orbit camera transform (camera sits at +Z = u_camDist looking toward origin)
  pos = pfRotY(pos, -u_camOrbitYaw);
  pos = pfRotX(pos, -u_camOrbitPitch);

  float depth = u_camDist - pos.z;
  if (depth <= 20.0) {
    v_color = vec4(0.0);
    v_uv = a_uvCorner;
    v_softness = 0.0;
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    return;
  }

  float projScale = u_focalPx / depth;
  vec2 offset = vec2(pos.x * projScale * u_layerScale.x,
                     -pos.y * projScale * u_layerScale.y);
  float cr = cos(u_layerRot);
  float sr = sin(u_layerRot);
  vec2 rotOffset = vec2(offset.x * cr - offset.y * sr,
                        offset.x * sr + offset.y * cr);
  vec2 centerPx = u_layerCenter + rotOffset;

  float coc = (u_dofParams.z > 1e-4)
                  ? clamp((abs(depth - u_dofParams.x) / max(u_dofParams.y, 1.0)) * u_dofParams.z, 0.0, 1.0)
                  : 0.0;
  float dofExpand = 1.0 + coc * max(u_dofParams.w, 0.0);
  float dofAlpha = 1.0 / (1.0 + coc * coc * 1.6);

  float avgScale = 0.5 * (abs(u_layerScale.x) + abs(u_layerScale.y));
  float halfSz = clamp(u_particleSize * i_posSize.w * sizeMul * dofExpand * projScale * max(avgScale, 0.01), 0.55, 160.0);
  vec2 screenPos = centerPx + a_corner * halfSz;

  float depthRatio = clamp(u_camDist / depth, 0.25, 1.5);
  float depthAlpha = mix(0.28, 1.0, smoothstep(0.30, 1.15, depthRatio));

  // Optional Fresnel / rim opacity focus (clear center, razor-sharp luminous grazing rim)
  float rimAlpha = 1.0;
  if (u_shellParams.y > 1e-4) {
    vec3 nrm = normalize(pos + vec3(1e-5));
    float facing = abs(nrm.z);
    float rim = pow(clamp(1.0 - facing, 0.0, 1.0), 2.3) * 2.6 + 0.05;
    // Compensate for spherical latitude-grid bunching at poles
    float poleComp = smoothstep(0.0, 0.28, sin(clamp(i_angCocExtra.y, 0.0, 1.0) * 3.14159265));
    rimAlpha = mix(1.0, rim * mix(0.25, 1.0, poleComp), clamp(u_shellParams.y, 0.0, 1.0));
  }

  v_color = vec4(partRgb, clamp(partAlpha * depthAlpha * dofAlpha * rimAlpha, 0.0, 1.0));
  v_uv = a_uvCorner;
  v_softness = coc;
  gl_Position = u_projView * vec4(screenPos, 0.0, 1.0);
}
)glsl";

// Planar YUV420P / YUVA420P / RGBA fallback video compositor fragment shader (GL45 & WebGL2 compatible).
inline constexpr const char* kVideoYuvFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform sampler2D u_texY;
uniform sampler2D u_texU;
uniform sampler2D u_texV;
uniform sampler2D u_texA;
uniform sampler2D u_texture2;

uniform float u_isRgba;
uniform float u_hasAlpha;
uniform int u_colorSpace;
uniform float u_fullRange;

uniform float maskadd;
uniform float maskmul;
uniform float mask_l_add;
uniform float mask_l_mul;
uniform float tex2_y_add;
uniform float tex2_y_mul;
uniform float u_maskSpaceCanvas;
uniform vec2 u_canvasSize;
uniform float u_maskIsFbo;
uniform float u_maskInvertFinal;
uniform float u_maskPremulRgb;
uniform float saturation;
uniform float u_hdrGain;

out vec4 fragColor;

void main() {
  vec4 c;
  if (u_isRgba > 0.5) {
    c = texture(u_texY, v_uv);
  } else {
    float y = texture(u_texY, v_uv).r;
    float u = texture(u_texU, v_uv).r - 0.5;
    float v = texture(u_texV, v_uv).r - 0.5;
    if (u_fullRange < 0.5) {
      y = clamp((y - 16.0 / 255.0) * (255.0 / 219.0), 0.0, 1.0);
      u *= (255.0 / 224.0);
      v *= (255.0 / 224.0);
    }
    vec3 rgb;
    if (u_colorSpace == 1) {
      // BT.601
      rgb = vec3(
          y + 1.402 * v,
          y - 0.344136 * u - 0.714136 * v,
          y + 1.772 * u);
    } else if (u_colorSpace == 2) {
      // BT.2020
      rgb = vec3(
          y + 1.4746 * v,
          y - 0.164553 * u - 0.571353 * v,
          y + 1.8814 * u);
    } else {
      // BT.709
      rgb = vec3(
          y + 1.5748 * v,
          y - 0.187324 * u - 0.468124 * v,
          y + 1.8556 * u);
    }
    float a = (u_hasAlpha > 0.5) ? texture(u_texA, v_uv).r : 1.0;
    c = vec4(clamp(rgb, 0.0, 1.0), clamp(a, 0.0, 1.0));
  }

  float luma = dot(c.rgb, vec3(0.2125, 0.7154, 0.0721));
  c.rgb = mix(vec3(luma), c.rgb, saturation);
  c *= v_color;

  vec2 maskUv = vec2(v_uv.x, tex2_y_add + v_uv.y * tex2_y_mul);
  if (u_maskSpaceCanvas > 0.5) {
    vec2 screenUv = gl_FragCoord.xy / max(u_canvasSize, vec2(1.0));
    maskUv = (u_maskIsFbo > 0.5) ? screenUv : vec2(screenUv.x, 1.0 - screenUv.y);
  }
  vec4 m = texture(u_texture2, maskUv);
  float mAlpha = clamp(maskadd + m.a * maskmul, 0.0, 1.0);
  float mLuma = dot(m.rgb, vec3(0.2125, 0.7154, 0.0721));
  float mLight = clamp(mask_l_add + mLuma * mask_l_mul, 0.0, 1.0);
  float rawMask = mAlpha * mLight;
  float maskFactor = mix(rawMask, 1.0 - rawMask, u_maskInvertFinal);
  float rgbMask = mix(1.0, maskFactor, u_maskPremulRgb);

  fragColor = vec4(c.rgb * rgbMask * u_hdrGain, clamp(c.a * maskFactor, 0.0, 1.0));
}
)glsl";

// Analytic 2D SDF vector shape shader with Trim Paths, dashes, gradients, and masking (GL45 & WebGL2 compatible).
inline constexpr const char* kShapeSdfFrag = R"glsl(#version 450 core
in vec4 v_color;
in vec2 v_uv;

uniform vec4 u_shapeGeom;   // (sizePx.x, sizePx.y, shapeKind 0..5, featherPx)
uniform vec4 u_shapeParams; // (param0, param1, param2, unused)
uniform vec4 u_fillColor0;
uniform vec4 u_fillColor1;
uniform vec4 u_fillCfg;     // (fillEnabled, fillType 0=Solid 1=Linear 2=Radial, gradAngleRad, fillOpacity)
uniform vec4 u_strokeColor;
uniform vec4 u_strokeCfg;   // (strokeEnabled, strokeWidthPx, strokeAlign 0=Center 1=Inside 2=Outside, strokeOpacity)
uniform vec4 u_trimCfg;     // (trimStart, trimEnd, trimOffset, strokeCap 0=Butt 1=Round)
uniform vec4 u_dashCfg;     // (dashCount, dashDuty, dashOffset, u_hdrGain)

uniform sampler2D u_texture2;
uniform float maskadd;
uniform float maskmul;
uniform float mask_l_add;
uniform float mask_l_mul;
uniform float tex2_y_add;
uniform float tex2_y_mul;
uniform float u_maskSpaceCanvas;
uniform vec2 u_canvasSize;
uniform float u_maskIsFbo;
uniform float u_maskInvertFinal;
uniform float u_maskPremulRgb;

out vec4 fragColor;

float safeAtan(float y, float x) {
  return atan(y, (abs(x) < 1e-6 && abs(y) < 1e-6) ? 1e-6 : x);
}

float evalTrimDistPx(float dRadPx, float dCenterAbs, float strokeHalfW, float sNorm, float winLen, float perimPx, float roundCap) {
  if (winLen <= 1e-4) {
    return 1e5;
  }
  if (winLen >= 0.9999) {
    return dRadPx;
  }
  float dPastEnd = max(0.0, sNorm - winLen);
  float dBeforeStart = max(0.0, 1.0 - sNorm);
  float dArcPx = min(dPastEnd, dBeforeStart) * perimPx;
  if (roundCap > 0.5) {
    float capDist = length(vec2(dCenterAbs, dArcPx)) - strokeHalfW;
    return max(dRadPx, capDist);
  }
  return max(dRadPx, dArcPx);
}

void main() {
  vec2 sizePx = max(u_shapeGeom.xy, vec2(2.0));
  vec2 hs = 0.5 * sizePx;
  float minHalf = min(hs.x, hs.y);
  vec2 p = (v_uv - 0.5) * sizePx;
  int kind = int(u_shapeGeom.z + 0.5);
  float featherPx = max(0.0, u_shapeGeom.w);

  float dPx = 0.0;
  float arcNorm = 0.0;
  float perimPx = 1.0;

  if (kind == 0) {
    // 0: Rectangle (rounded)
    float r = clamp(u_shapeParams.x * 2.0 * minHalf, 0.0, max(0.0, minHalf - 0.5));
    vec2 b = max(hs - vec2(r), vec2(0.5));
    vec2 q = abs(p) - b;
    dPx = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;

    float sx = max(0.0, hs.x - r);
    float sy = max(0.0, hs.y - r);
    float arcQ = 1.5707963 * r;
    perimPx = max(4.0, 4.0 * (sx + sy) + 4.0 * arcQ);
    float sPx = 0.0;
    if (p.y < 0.0 && p.x >= 0.0 && p.x <= sx) {
      sPx = p.x;
    } else if (p.x > sx && p.y < -sy) {
      sPx = sx + r * safeAtan(p.x - sx, -sy - p.y);
    } else if (p.x >= 0.0 && abs(p.y) <= sy) {
      sPx = sx + arcQ + (p.y + sy);
    } else if (p.x > sx && p.y > sy) {
      sPx = sx + arcQ + 2.0 * sy + r * safeAtan(p.y - sy, p.x - sx);
    } else if (p.y > 0.0 && abs(p.x) <= sx) {
      sPx = sx + 2.0 * arcQ + 2.0 * sy + (sx - p.x);
    } else if (p.x < -sx && p.y > sy) {
      sPx = 3.0 * sx + 2.0 * arcQ + 2.0 * sy + r * safeAtan(-sx - p.x, p.y - sy);
    } else if (p.x < 0.0 && abs(p.y) <= sy) {
      sPx = 3.0 * sx + 3.0 * arcQ + 2.0 * sy + (sy - p.y);
    } else if (p.x < -sx && p.y < -sy) {
      sPx = 3.0 * sx + 3.0 * arcQ + 4.0 * sy + r * safeAtan(-sy - p.y, -sx - p.x);
    } else {
      sPx = 3.0 * sx + 4.0 * arcQ + 4.0 * sy + (p.x + sx);
    }
    arcNorm = fract(sPx / perimPx);
  } else if (kind == 1) {
    // 1: Ellipse
    vec2 ab = max(hs, vec2(1.0));
    float k0 = length(p / ab);
    float k1 = length(p / (ab * ab));
    dPx = (k0 < 1e-4) ? -min(ab.x, ab.y) : (k0 * (k0 - 1.0) / max(k1, 1e-6));
    perimPx = max(4.0, 3.14159265 * (3.0 * (ab.x + ab.y) - sqrt((3.0 * ab.x + ab.y) * (ab.x + 3.0 * ab.y))));
    arcNorm = fract(safeAtan(p.x / ab.x, -p.y / ab.y) / 6.2831853);
  } else if (kind == 2) {
    // 2: Ring / Arc
    float outerR = max(minHalf, 2.0);
    float innerR = clamp(u_shapeParams.x, 0.0, 0.98) * outerR;
    float rm = 0.5 * (outerR + innerR);
    float rt = max(0.5 * (outerR - innerR), 0.5);
    float sweepDeg = clamp(u_shapeParams.z, 0.0, 360.0);
    float startRad = radians(u_shapeParams.y);
    float cwAng = safeAtan(p.x, -p.y);
    if (sweepDeg >= 359.5) {
      dPx = abs(length(p) - rm) - rt;
      perimPx = max(4.0, 6.2831853 * rm);
      arcNorm = fract((cwAng - startRad) / 6.2831853);
    } else {
      float halfSweep = radians(0.5 * max(sweepDeg, 1.0));
      float midRad = startRad + halfSweep;
      float cMid = cos(midRad);
      float sMid = sin(midRad);
      // Local frame where +Y points along arc midpoint (cwAng - midRad = 0)
      vec2 pr = vec2(p.x * cMid + p.y * sMid, -p.x * sMid + p.y * cMid);
      float locAng = safeAtan(pr.x, -pr.y);
      float absAng = abs(locAng);
      vec2 sc = vec2(sin(halfSweep), cos(halfSweep));
      if (absAng > halfSweep) {
        vec2 prTip = vec2(abs(pr.x), pr.y);
        dPx = length(prTip - vec2(sc.x, -sc.y) * rm) - rt;
      } else {
        dPx = abs(length(pr) - rm) - rt;
      }
      perimPx = max(4.0, rm * 2.0 * halfSweep);
      arcNorm = clamp((locAng + halfSweep) / (2.0 * halfSweep), 0.0, 0.9999);
    }
  } else if (kind == 3) {
    // 3: Polygon
    float n = clamp(floor(u_shapeParams.x + 0.5), 3.0, 24.0);
    float outerR = max(minHalf, 2.0);
    float roundPx = clamp(u_shapeParams.y, 0.0, 0.5) * 0.5 * outerR;
    float sector = 6.2831853 / n;
    float halfSec = 0.5 * sector;
    float apothem = max(1.0, (outerR - roundPx) * cos(halfSec));
    float halfEdge = apothem * tan(halfSec);

    float cwAng = mod(safeAtan(p.x, -p.y) + 6.2831853, 6.2831853);
    float fa = mod(cwAng + halfSec, sector) - halfSec;
    float pr = length(p);
    vec2 q = pr * vec2(cos(fa), abs(sin(fa)));
    vec2 w = q - vec2(apothem, clamp(q.y, 0.0, halfEdge));
    dPx = length(w) * (q.x >= apothem ? 1.0 : -1.0) - roundPx;
    perimPx = max(4.0, 2.0 * n * halfEdge);
    arcNorm = fract(cwAng / 6.2831853);
  } else if (kind == 4) {
    // 4: Star
    float n = clamp(floor(u_shapeParams.x + 0.5), 3.0, 24.0);
    float outerR = max(minHalf, 2.0);
    float roundPx = clamp(u_shapeParams.z, 0.0, 0.45) * 0.4 * outerR;
    float innerRatio = clamp(u_shapeParams.y, 0.05, 0.95);
    float effR = max(2.0, outerR - roundPx);
    float halfSec = 3.14159265 / n;

    vec2 A = vec2(effR, 0.0);
    vec2 B = vec2(cos(halfSec), sin(halfSec)) * (effR * innerRatio);
    vec2 ba = B - A;
    float cwAng = mod(safeAtan(p.x, -p.y) + 6.2831853, 6.2831853);
    float fa = abs(mod(cwAng, 2.0 * halfSec) - halfSec);
    vec2 q = length(p) * vec2(cos(fa), sin(fa));
    vec2 pa = q - A;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    float crossSign = (pa.x * ba.y - pa.y * ba.x) >= 0.0 ? 1.0 : -1.0;
    dPx = length(pa - ba * h) * crossSign - roundPx;
    perimPx = max(4.0, 2.0 * n * length(ba));
    arcNorm = fract(cwAng / 6.2831853);
  } else {
    // 5: Line (open path)
    float theta = radians(u_shapeParams.x);
    float L = max(2.0, min(sizePx.x, sizePx.y) * clamp(u_shapeParams.y, 0.01, 1.0));
    vec2 dir = vec2(cos(theta), sin(theta));
    float proj = dot(p, dir);
    float cProj = clamp(proj, -0.5 * L, 0.5 * L);
    dPx = length(p - dir * cProj);
    perimPx = L;
    arcNorm = (cProj + 0.5 * L) / L;
  }

  float fw = fwidth(dPx);
  float aa = clamp(fw, 0.5, 2.5);
  float soft = max(aa, featherPx + aa);

  // Fill evaluation (Line primitive is stroke-only)
  float fillCov = 0.0;
  vec4 fillCol = u_fillColor0;
  if (u_fillCfg.x > 0.5 && kind < 5) {
    fillCov = smoothstep(soft, -soft, dPx) * clamp(u_fillCfg.w, 0.0, 1.0);
    int fType = int(u_fillCfg.y + 0.5);
    if (fType == 1) {
      vec2 gd = vec2(cos(u_fillCfg.z), sin(u_fillCfg.z));
      float gt = clamp(0.5 + dot(p / max(sizePx, vec2(2.0)), gd), 0.0, 1.0);
      fillCol = mix(u_fillColor0, u_fillColor1, gt);
    } else if (fType == 2) {
      float gt = clamp(length(p / max(hs, vec2(1.0))), 0.0, 1.0);
      fillCol = mix(u_fillColor0, u_fillColor1, gt);
    }
  }

  // Stroke evaluation (Alignment + Trim Paths + Dashes)
  float strokeCov = 0.0;
  if (u_strokeCfg.x > 0.5 && u_strokeCfg.y > 0.05 && u_strokeCfg.w > 0.001) {
    float sw = u_strokeCfg.y;
    float halfW = 0.5 * sw;
    int alignMode = (kind == 5) ? 0 : int(u_strokeCfg.z + 0.5);
    float centerOffset = (alignMode == 1) ? -halfW : ((alignMode == 2) ? halfW : 0.0);
    float dCenterAbs = abs(dPx - centerOffset);
    float dStroke = dCenterAbs - halfW;

    // Trim Paths
    float tMin = min(u_trimCfg.x, u_trimCfg.y);
    float tMax = max(u_trimCfg.x, u_trimCfg.y);
    float trimSpan = clamp(tMax - tMin, 0.0, 1.0);
    float sTrim = fract(arcNorm - tMin - u_trimCfg.z);
    if (kind == 5) {
      // Non-wrapping linear trim when TrimOffset == 0 for open Line primitives
      float shifted = arcNorm - u_trimCfg.z;
      float openOff = shifted - tMin;
      if (trimSpan <= 1e-4) {
        dStroke = 1e5;
      } else if (openOff < 0.0 || openOff > trimSpan) {
        float dEdge = (openOff < 0.0) ? (-openOff) : (openOff - trimSpan);
        float dArcPx = dEdge * perimPx;
        dStroke = (u_trimCfg.w > 0.5)
                      ? max(dStroke, length(vec2(dCenterAbs, dArcPx)) - halfW)
                      : max(dStroke, dArcPx);
      }
    } else {
      dStroke = evalTrimDistPx(dStroke, dCenterAbs, halfW, sTrim, trimSpan, perimPx, u_trimCfg.w);
    }

    // Dashes
    if (u_dashCfg.x >= 0.5) {
      float dc = u_dashCfg.x;
      float sDash = fract(arcNorm * dc - u_dashCfg.z);
      dStroke = evalTrimDistPx(dStroke, dCenterAbs, halfW, sDash, clamp(u_dashCfg.y, 0.02, 0.98), perimPx / dc, u_trimCfg.w);
    }

    strokeCov = smoothstep(soft, -soft, dStroke) * clamp(u_strokeCfg.w, 0.0, 1.0);
  }

  float fillA = fillCol.a * fillCov;
  float strokeA = u_strokeColor.a * strokeCov;
  float outA = strokeA + fillA * (1.0 - strokeA);
  vec3 outRgb = (outA > 1e-4)
                    ? ((u_strokeColor.rgb * strokeA + fillCol.rgb * fillA * (1.0 - strokeA)) / outA)
                    : vec3(0.0);

  vec4 c = vec4(outRgb * mix(1.0, outA, u_maskPremulRgb), outA) * v_color;

  vec2 maskUv = vec2(v_uv.x, tex2_y_add + v_uv.y * tex2_y_mul);
  if (u_maskSpaceCanvas > 0.5) {
    vec2 screenUv = gl_FragCoord.xy / max(u_canvasSize, vec2(1.0));
    maskUv = (u_maskIsFbo > 0.5) ? screenUv : vec2(screenUv.x, 1.0 - screenUv.y);
  }
  vec4 m = texture(u_texture2, maskUv);
  float mAlpha = clamp(maskadd + m.a * maskmul, 0.0, 1.0);
  float mLuma = dot(m.rgb, vec3(0.2125, 0.7154, 0.0721));
  float mLight = clamp(mask_l_add + mLuma * mask_l_mul, 0.0, 1.0);
  float rawMask = mAlpha * mLight;
  float maskFactor = mix(rawMask, 1.0 - rawMask, u_maskInvertFinal);
  float rgbMask = mix(1.0, maskFactor, u_maskPremulRgb);

  fragColor = vec4(c.rgb * rgbMask * u_dashCfg.w, clamp(c.a * maskFactor, 0.0, 1.0));
}
)glsl";

// Programmable AE / Photoshop blend mode composite shader (Multiply..Darken).
inline constexpr const char* kProgBlendFrag = R"glsl(
#version 450 core
in vec2 v_uv;
in vec4 v_color;
out vec4 fragColor;

uniform sampler2D u_src;
uniform sampler2D u_dst;
uniform int u_blendOp; // 0=Multiply, 1=Overlay, 2=SoftLight, 3=HardLight, 4=ColorDodge, 5=Difference, 6=Exclusion, 7=Subtract, 8=Lighten, 9=Darken

vec3 blendOverlay(vec3 b, vec3 s) {
  return mix(2.0 * b * s, 1.0 - 2.0 * (1.0 - b) * (1.0 - s), step(0.5, b));
}

vec3 blendSoftLight(vec3 b, vec3 s) {
  vec3 d = mix(((16.0 * b - 12.0) * b + 4.0) * b, sqrt(max(b, vec3(0.0))), step(0.25, b));
  return mix(b - (1.0 - 2.0 * s) * b * (1.0 - b), b + (2.0 * s - 1.0) * (d - b), step(0.5, s));
}

vec3 blendHardLight(vec3 b, vec3 s) {
  return blendOverlay(s, b);
}

vec3 blendColorDodge(vec3 b, vec3 s) {
  return min(vec3(1.0), b / max(vec3(1e-4), 1.0 - s));
}

void main() {
  vec4 src = texture(u_src, v_uv);
  vec4 dst = texture(u_dst, v_uv);
  float sa = clamp(src.a, 0.0, 1.0);
  if (sa <= 1e-5) {
    fragColor = dst;
    return;
  }
  vec3 sRgb = src.rgb / max(sa, 1e-4);
  vec3 dRgb = dst.rgb;
  vec3 sClamped = clamp(sRgb, vec3(0.0), vec3(1.0));
  vec3 dClamped = clamp(dRgb, vec3(0.0), vec3(1.0));

  vec3 blended = sRgb;
  if (u_blendOp == 0) {
    blended = dRgb * sRgb;
  } else if (u_blendOp == 1) {
    blended = blendOverlay(dClamped, sClamped);
  } else if (u_blendOp == 2) {
    blended = blendSoftLight(dClamped, sClamped);
  } else if (u_blendOp == 3) {
    blended = blendHardLight(dClamped, sClamped);
  } else if (u_blendOp == 4) {
    blended = blendColorDodge(dClamped, sClamped);
  } else if (u_blendOp == 5) {
    blended = abs(dRgb - sRgb);
  } else if (u_blendOp == 6) {
    blended = dClamped + sClamped - 2.0 * dClamped * sClamped;
  } else if (u_blendOp == 7) {
    blended = max(vec3(0.0), dRgb - sRgb);
  } else if (u_blendOp == 8) {
    blended = max(dRgb, sRgb);
  } else if (u_blendOp == 9) {
    blended = min(dRgb, sRgb);
  }

  vec3 outRgb = mix(dRgb, blended, sa);
  float outA = clamp(sa + dst.a * (1.0 - sa), 0.0, 1.0);
  fragColor = vec4(outRgb, outA);
}
)glsl";

// Projects a 6-face hardware cubemap into a 2:1 equirectangular preview texture.
inline constexpr const char* kCubemapEquirectPreviewFrag = R"glsl(
#version 450 core
in vec2 v_uv;
in vec4 v_color;
out vec4 fragColor;

uniform samplerCube u_envCubemap;

void main() {
  float lon = (v_uv.x - 0.5) * 6.28318530718;
  float lat = (v_uv.y - 0.5) * 3.14159265359;
  vec3 dir = vec3(cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon));
  fragColor = vec4(texture(u_envCubemap, dir).rgb, 1.0);
}
)glsl";

}  // namespace iota::engine::shaders
