# Prioritized Optimization Proposals

All proposals below are strictly grounded in S1–S4 profiling data (`PID 11567` / `TID 11567`) and source/disassembly inspection. **No code has been modified.**

---

## Tier 1 — Highest Return on Investment (Algorithmic & Hot-Loop Eliminations)

### 1.1 Dirty / Cached Audio Evaluation When Paused & Deduplicated PCM Extraction
- **Supporting Evidence:** In **S2 (`audio_playing: false`)**, `AudioAnalyzer::process()` still consumed **`79.87%` self CPU** (`TID 11567`), keeping total CPU at `~78%` while idle on screen. `SceneRenderer::renderFrame()` (`scene_renderer.cpp:3268-3297`) calls `extractMonoWindow()` + `process()` 9 times/frame regardless of playback state or timestamp change.
- **Optimization:** Cache `{lastQueryTime, visOffsetMs, configHash, paused}` per analyzer slot (or pause temporal decay cleanly when paused so static frames reuse `lastResult()` without re-running Goertzel), and extract the longest requested PCM span **once** per frame (`max(reqSamples)`) and pass sub-spans (`std::span<const float>`) to each analyzer.
- **Expected Benefit:** Drops paused idle CPU from **~80% → ~10–15%** (nearly **100% elimination** of `AudioAnalyzer::process` when paused), and removes 8 redundant `trackMutex` locks + ~210 KB/frame PCM copies during playback.
- **Complexity & Risk:** Low. Watch `AgcEnvelope` / `BarHistoryRing` behavior during live slider edits (`configHash` invalidates cache on property edits).

### 1.2 Replace / Decimate `Spectrum2` Goertzel Filterbank (Multirate + Explicit SIMD or Shared FFT)
- **Supporting Evidence:** `AudioAnalyzer::process()` consumes **`64.5%–80.8%` self CPU** (`~965M` Goertzel steps/s across 9 providers in `Beyond SDR`). In `Beyond SDR`, all 9 providers analyze **`0.1–460 Hz`** at `44,100 Hz` without decimation (`16.09M` scalar `mulsd`/`addsd`/`subsd` + `cvtss2sd` ops/frame).
- **Optimization Paths:**
  1. **Multirate Decimation when `higherHz` is low:** If `higherHz * 2.5 < fs / 4` (e.g. `460 Hz` vs `44,100 Hz`), run a fast FIR/CIC anti-aliased downsample (`4×` to `16×`) on `monoPcm` before Goertzel — shrinking `nSamples` from `9,261` down to `~580–2,300` (**4×–16× speedup** with *better* low-frequency numeric stability!).
  2. **Convert PCM to `double` (or keep float32 for higher bands) once** outside the `b` loop, and rewrite the 4-wide Goertzel loop (`sample_providers.cpp:629-664`) using contiguous 4-element arrays / explicit SSE2 (`__m128d`) or AVX2+FMA (`__m256d`) intrinsics (avoiding `movapd` scalar register traps) — **2×–4× speedup** even without decimation.
  3. **FFT / CZT / Shared STFT:** When `barCount * nSamples` exceeds FFT cost (`~4 * fftN * log2(fftN)`), evaluate bars via zero-padded real FFT (`pffft`) or shared multi-window STFT when multiple `AudioProvider`s analyze the same track.
- **Expected Benefit:** Combined multirate + SIMD cuts `AudioAnalyzer::process()` CPU by **75%–95%** (turning `80%` core load into `<5–15%`).
- **Behavioral / Parity Risk:** Low–Medium. Multirate decimation changes floating-point rounding in ULP; strict Avee presets relying on exact Goertzel phase/skirt response could keep an opt-out or tolerance check, while `Spectrum2` visual output stays identical within perceptual tolerances.

### 1.3 Eliminate Unpredictable Branches & Redundant Octaves in `ParticleSystem` Curl Noise
- **Supporting Evidence:** In **S3/S4**, `hashGrad3DWithDeriv()` + `gradientNoise3DDeriv()` consumed **`~13–17%` CPU** and caused **`branch-misses:u` to spike 14.3× (`10M → 169M`/10s)**, with `62%` of `hashGrad3DWithDeriv` spent on `test` + conditional jumps (`particle_system.cpp:84, 89, 94, 96`). Moreover, Comp 5 sets `turbulenceAffectSize != 0` with `AffectPos == 0` and `AffectOpacity == 0`, yet runs full 3-octave 3D curl (`9 × gradientNoise3DDeriv`).
- **Optimization:**
  1. **16-entry `constexpr` lookup table for `hashGrad3DWithDeriv`:** Store `struct GradVec { float gx, gy, gz; }` in a `constexpr GradVec kGrad16[16]` table (or use 16-entry bit-packed floats), replacing all 4 unpredictable `if/else` chains with a single `kGrad16[h & 15u]` read (`0` branches!).
  2. **Demand-driven noise components:** When `turbulenceAffectPos == 0 && turbulenceAffectOpacity == 0` (only `Size` modulated), compute 1 scalar 3D value/gradient noise (`1×` cost) instead of 3-field 3D curl (`3×` cost), or skip `dPx` if only `curl.x` & `curl.y` are needed.
- **Expected Benefit:** Eliminates `~159M`/10s branch mispredictions, recovers `0.2+` IPC, and cuts particle turbulence cost by **2×–5×** (`~16.5% → ~3–7%` CPU in S3, and scales linearly to save huge CPU at `10k–50k` particles).
- **Complexity & Risk:** Very Low (pure refactor inside `particle_system.cpp` anonymous namespace; bit-exact behavior for `curlNoise3D`, slight value change only if optimizing `AffectSize`-only noise, or keep exact `curl.x = dPz.dy - dPy.dz` which still drops `dPx` cleanly for a 33% exact saving!).

### 1.4 Optimize `renderBarsElement()` (`ColorRgba::lerp`, `fmod`, `interpolateBarCurve`, `buildShapePathPoints`)
- **Supporting Evidence:** Across **S1–S4**, `renderBarsElement` accounts for **`9.1%–13.9%` inclusive** (`lroundf32` `1.3–2.2%`, `interpolateBarCurve` `2.5–3.3%`, `renderSegment` `3.5–5.2%`, `buildShapePathPoints` `1.0–1.3%`).
- **Optimizations:**
  1. **Fast inline byte lerp & pre-mul (`types.cpp:65-71`):** Replace `std::lround((1 - u)*a + u*b)` (`4 × libm lroundf` PLT calls per vertex!) with integer fixed-point or `static_cast<uint8_t>(x + 0.5f)` (and fast-path `if (cFrom == cTo)` before loop in `renderSegment`!). Remove `std::fmod` (`fmodf@PLT`) in favor of `t -= std::floor(t)` (or skip completely when `cFrom == cTo`).
  2. **Optimize `interpolateBarCurve` (`filters.hpp:478-535`):** Precompute the `subs` B-spline weights `[b0, b1, b2, b3]` once outside the outer loop; slide `[p0, p1, p2, p3]` registers across segments instead of 4× `sampleAt()` (`% n` `idiv`); and call `outHeights.resize(targetCount)` once instead of `push_back` capacity checks (`8.14%` local hot line in `renderBarsElement`!).
  3. **Cache `ShapePoint` unit vectors / reuse across frames (`buildShapePathPoints`):** Cache `(cos, sin)` table keyed by `(shapeKind, count, radius, gap)` so `18,432` `sin/cos` calls/frame become cached translates/scales (`O(N)` multiply-adds) or rotation recurrence. Pre-reserve `scratchVerts`/`scratchIndices` and resize/index-write instead of `emplace_back`.
- **Expected Benefit:** Cuts `renderBarsElement` CPU by **50%–70%** (eliminates `lroundf32` and `idiv`/`push_back` bottlenecks cleanly).
- **Complexity & Risk:** Low; pixel output identical.

---

## Tier 2 — Data-Oriented Layout, SIMD & Multi-Core Parallelism

### 2.1 Multi-Thread `AudioAnalyzer::process()` & `ParticleSystem::stepSubstep()` Across Idle Cores
- **Supporting Evidence:** Ryzen 5 3600 has **12 logical CPUs (`87.15%` idle in `mpstat`)** while **`TID 11567` does `98.3%` of all work on 1 core**. Multi-provider projects (`9` providers in `Beyond SDR`) and multi-particle layers (`2–50k` particles) have zero cross-item data dependencies within `process()` and within particle physics.
- **Design:** A lightweight persistent thread pool (or job system pinned within a CCX for small jobs, `#ifndef __EMSCRIPTEN__`):
  - Fan out independent `AudioProvider` slots (`analyzers[0..P-1]`) in parallel before `SoundKeys` runs.
  - Partition `ParticleSystem` slices (`[start, end)`) across worker threads for `curlNoise3D` + physics integration (reducing to thread-local `pendingAux` merged serially at substep end).
- **Expected Benefit:** Up to **4×–6×** wall-clock reduction on multi-provider scenes and heavy (`>5k`) particle counts.
- **Complexity & Risks:** Moderate. Requires deterministic RNG seeding per particle (not shared `rng_` mutation during step) to keep multi-threaded + export behavior deterministic, and WebAssembly (`__EMSCRIPTEN__`) single-thread fallback.

### 2.2 Structure-of-Arrays (`SoA`) + Explicit AVX2/SIMD for `ParticleSystem`
- **Supporting Evidence:** Current `Particle` struct (`~108 B` AoS) carries unused fields (`orbitAxisU/V`, `wave*`, `customAbgr`) in every cache line; `gradientNoise3DDeriv` runs scalar SSE2.
- **Design:** Split hot physics arrays (`x, y, z, vx, vy, vz, age, maxAge, turbSizeMod, turbAlphaMod`) into cache-aligned contiguous `float` vectors (`SoA`) with cold attributes (`hueShift, orbitAxis...`) separate, plus 8-wide AVX2 or 4-wide SSE2 evaluation of `gradientNoise3DDeriv`.
- **Expected Benefit:** **2×–4×** faster particle simulation per thread; better L1/L2 utilization when scaling to `10k–50k` particles.
- **Complexity & Risk:** Medium (swap-and-pop removal must stay synced across arrays or use a sparse index).

### 2.3 Target-Specific Vectorization (`__attribute__((target_clones("default,avx2,fma")))`) / Build Flags
- **Supporting Evidence:** Arch package builds use `-march=x86-64` (`0` AVX2 / `0` FMA instructions across `/usr/bin/iota_studio`), leaving 256-bit AVX2 + FMA hardware on Zen 2 untouched.
- **Optimization:** Annotate pure-compute kernels (`AudioAnalyzer` Goertzel loop, `curlNoise3D`/`gradientNoise3DDeriv`, `interpolateBarCurve`) with GCC/Clang function multi-versioning (`target_clones("default,avx2,fma")`) or runtime CPUID dispatch. Keep generic `-march=x86-64` baseline for Arch/portable releases while automatically running AVX2+FMA on modern CPUs!
- **Complexity & Risk:** Low; test fallback on non-AVX2 hosts (`default` clone).

---

## Tier 3 — Architecture & Optional GPU Offload

### 3.1 GPU Instancing / Compute Shader Offload on Idle RX 7600 (`86–91%` Idle GPU)
- **Supporting Evidence:** RX 7600 measured only **`9%–14%` busy** across S1–S4 while CPU spent **~14–16 ms/frame** building & `memcpy`ing vertices (`3.5%` in `Gl45RenderDevice::drawIndexed`).
- **Opportunities:**
  - **GL 4.3 SSBO / Instanced Quads (`ParticleSystem` & `Bars`):** Upload compact per-particle/per-bar state (`float4 pos, vel, size, color`) or use instanced drawing (`glDrawArraysInstanced` / `gl_VertexID`), eliminating `4×` vertex / `6×` index CPU expansion (`buildGeometry`, `renderSegment`) and reducing PCIe/RING `memcpy` by ~4×–6×.
  - **Optional GL 4.3 Compute Shader for Particles (`#ifndef __EMSCRIPTEN__`):** Move advection + `curlNoise3D` onto GPU SSBOs for `>5k` particle workloads.
- **Complexity & Risk:** High. Requires extending `IRenderDevice` with instancing/SSBO/compute abstractions and maintaining a CPU fallback for WebGL2 / Web Studio (`apps/web_studio`).

### 3.2 Cached / Pre-Compiled Frame Property Access in `SceneRenderer`
- **Supporting Evidence:** `SceneRenderer` performs repeated case-insensitive linear scans (`findPropCI`) on `PropertyBag` every tick for every element and composition.
- **Design:** Cache resolved frame property pointers/indices per `Project` generation counter (`evalCache`), eliminating per-frame string comparisons cleanly.
- **Expected Benefit:** Modest today (`<1–2%`), grows cleanly as scenes add layers/effects.
