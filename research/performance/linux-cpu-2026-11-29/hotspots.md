# Ranked CPU Bottlenecks & Hotspot Analysis (`perf` Self vs Inclusive)

> **Reading note:** `Inclusive (Children)` shares represent total cycles spent inside a function and its callees (nested callers sum to >100% — never add inclusive rows together). `Self` percentages represent cycles directly inside each leaf function's own instructions (`--no-children`), which partition 100% of sampled CPU cycles.

---

## Rank 1 — `iota::dsp::AudioAnalyzer::process()` (Audio DSP Goertzel Filterbank)

- **Measured CPU Share (`TID 11567` Self / `PID 11567` Self):**
  - **S1 (Playing):** `80.27%` (`TID`) / `80.79%` (`PID`) — `2,674` / `2,577` samples
  - **S2 (Paused @ `0.0s`):** `79.87%` (`TID`) / `78.85%` (`PID`) — `2,240` / `2,496` samples
  - **S3 (Particles + Paused):** `64.45%` (`TID`) / `68.31%` (`PID`) — `2,281` / `2,311` samples
  - **S4 (Combined Play + Particles):** `70.10%` (`TID`) / `67.67%` (`PID`) — `2,305` / `2,380` samples
- **Confirmed Implementation Cause:**
  - `Beyond SDR.mcp.iota` defines **9 separate `AudioProvider` layers** (`sampleProvider = Spectrum2`, `sampleOutCount = 256`, `highQualityAudioCapture = true`, `higherHz = 460 Hz`) differing only in `audioDurationMs` (`110–210 ms`, `62,840` PCM samples total @ 44.1 kHz).
  - `SceneRenderer::renderFrame()` ([scene_renderer.cpp:3269-3297](../../../libs/engine/src/scene_renderer.cpp#L3269-L3297)) re-runs all 9 providers serially every frame **even while paused (`S2`/`S3`)**, executing `16,087,040` `double`-precision Goertzel recurrences per frame (`~965M/s` at 60 FPS).
  - **`perf annotate` ([reports/s1-tid11567-annotate.txt](reports/s1-tid11567-annotate.txt)):** Almost 100% of `AudioAnalyzer::process` sits inside `sample_providers.cpp:639–649` (`0x3d5990–0x3d5a0d`), which under `-march=x86-64` compiled into **4 scalar SSE2 `mulsd`/`addsd`/`subsd` chains + `movapd` swaps + inner-loop `cvtss2sd` float→double conversions** (`0` packed `mulpd` or AVX2 `vfmadd` instructions).

---

## Rank 2 — `ParticleSystem` Curl Turbulence (`hashGrad3DWithDeriv` & `gradientNoise3DDeriv`)

*(Active in S3 & S4; 0% when Comp 5 Particles are hidden in S1 & S2)*

- **Measured CPU Share (Inclusive tree under `renderParticlesElement` → `stepSubstep` → `curlNoise3D`):**
  - **S3 (`TID 11567`):** `18.38%` inclusive (`stepSubstep` `16.48%` incl)
    - **`hashGrad3DWithDeriv`:** **`12.08%` self** (`428` samples)
    - **`gradientNoise3DDeriv`:** **`4.74%` self** (`161` samples, `13.08%` incl)
    - **`stepSubstep` (integrator loop):** **`0.71%` self** (`25` samples)
    - **`ParticleSystem::buildGeometry`:** **`0.68%` incl** (`0.37%` self)
  - **S4 (`TID 11567`):** `13.92%` inclusive (`hashGrad3DWithDeriv` `9.35%` self, `gradientNoise3DDeriv` `3.48%` self, `stepSubstep` `0.46%` self)
- **Smoking-Gun PMU + `perf annotate` Finding:**
  - Enabling particles caused **`branch-misses:u` to jump 14.3×** from `0.3%` (`10.0M`/10s in S1) to **`4.3%` (`169.1M`/10s in S4)** and `stalled-cycles-frontend:u` to quadruple (`0.02 → 0.08`), reducing IPC from `2.7 → 2.5`.
  - **`perf annotate` ([reports/s3-tid11567-annotate.txt](reports/s3-tid11567-annotate.txt)):** Inside `hashGrad3DWithDeriv()` ([particle_system.cpp:76-102](../../../libs/engine/src/particle_system.cpp#L76-L102)), **62.1% of samples** hit unpredictable random-hash branches:
    - `26.01%` on line 84 (`test $0x2, %al` — `sv` sign)
    - `21.31%` on line 89 (`test $0x8, %al` — `if (g < 8)`)
    - `8.18%` on line 96 (`and $0xd; cmp $0xc` — `else if (g == 12 || g == 14)`)
    - `6.54%` on line 94 (`test $0xc, %al` — `if (g < 4)`)
  - Compounded by running full 3-octave 3D curl (`9 × gradientNoise3DDeriv` = `72` lattice hashes per particle per substep) even though Comp 5 only enables `turbulenceAffectSize` (`turbulenceAffectPos == 0 && turbulenceAffectOpacity == 0`).

---

## Rank 3 — `renderBarsElement()` (`interpolateBarCurve`, `renderSegment`, `lroundf32`, `buildShapePathPoints`)

- **Measured CPU Share (under `renderBarsElement` Inclusive):**
  - **S1:** `13.56%` (`TID`) | **S2:** `13.86%` (`TID`) | **S3:** `9.12%` (`TID`) | **S4:** `9.48%` (`TID`)
- **Sub-component Self Breakdown (across S1–S4):**
  1. **`renderSegment()` (`2.42%–3.88%` Self, `3.53%–5.15%` Incl):** [scene_renderer.cpp:1569-1656](../../../libs/engine/src/scene_renderer.cpp#L1569-L1656) generating `9 × 2,048` quad-strip vertices/indices/colors per frame (`PreMulAlpha` divide-by-255 `mov $0x80808081` + `std::fmod`).
  2. **`renderBarsElement()` + `interpolateBarCurve()` (`2.48%–3.34%` Self):** [filters.hpp:478-535](../../../libs/dsp/include/iota/dsp/filters.hpp#L478-L535) running `CubicBSpline` (`subdivisions = 8`). `perf annotate` confirms hot time on **`idiv %ebx`** (`4.50%` + `1.79%` local in `renderBarsElement` for `% n` modular wrap in `sampleAt`, `filters.hpp:492-493`) and unreserved `std::vector::push_back` capacity checks (`8.14%` + `5.42%` local at `stl_vector.h:1360` / `vector.tcc:118`).
  3. **`lroundf32` in `libm.so.6` (`1.31%–2.16%` Self):** Called 4× per vertex from `ColorRgba::lerp()` (`types.cpp:68`, confirmed at `0x21191f`, `0x211954` in `renderSegment` — **`73,728` PLT calls/frame** in `Beyond SDR` even when `colorFrom == colorTo`!).
  4. **`std::vector<uint32_t>::emplace_back` (`0.61%–1.05%` Self):** Pushes `6` indices per quad (`~110k` pushes/frame across 9 rings) without pre-reserving or bulk writing.
  5. **`buildShapePathPoints()` (`0.33%–1.27%` Self):** Recomputes `18,432` `std::cos` / `std::sin` pairs (`scene_renderer.cpp:434-442`) every frame for identical static circles.

---

## Rank 4 — `Gl45RenderDevice::drawIndexed()` CPU Staging `memcpy` (`libc.so.6`)

- **Measured CPU Share:** **`~2.3%–3.5%` Inclusive (`libc.so.6` `__memmove_avx_unaligned_erms` offsets `0x176933–0x17694e`)** across S1–S4.
- **Cause:** Copying `~18,432 × 2 = 36,864` `VertexPosColUv` vertices (`884 KB/frame`, `~53 MB/s` @ 60 FPS) + `~110k` indices into the persistently mapped triple-buffered GL ring buffer ([gl45_device.cpp:1049-1054](../../../libs/rhi_gl45/src/gl45_device.cpp#L1049-L1054)) every frame because `Line`-strip Bars and static `ShapePath` geometry are rebuilt on CPU every tick rather than cached or generated GPU-side.

---

## Rank 5 — Everything Else (ImGui UI, Audio Thread, Wayland, Mesa GL Driver)

- **Measured Combined Share:** **`~5%–7%` of `TID 11567`**, plus `~1.0–1.2%` across Mesa driver threads (`cs0`, `gdrv0`, `gl0`) and `0.2–0.3%` on `miniaudio` audio thread (`TID 11847`).
- Confirmed via S1–S4 `callgraph`: `EditorApp::drawHierarchyPanel()` is `0.54%`, `WaylandFramePacer` is `0.55%`, and OpenGL draw submission / driver overhead is minor (`14%` RX 7600 GPU busy).

---

## Confirmed Bottlenecks vs Hypotheses / Scope Limits

| Category | Status | Notes |
|---|---|---|
| 9× `Spectrum2` Goertzel scalar SSE2 inner loop & uncached paused evaluation | **Confirmed Bottleneck** | Proven by S1–S4 `perf report`, `perf annotate`, `objdump`, MCP props, `perf stat` |
| `hashGrad3DWithDeriv` unpredictable hash branching + 3-octave 3D curl noise | **Confirmed Bottleneck** | Proven by S3/S4 `perf report`, `perf annotate`, and 14.3× `branch-misses` spike |
| `renderBarsElement` / `ColorRgba::lerp` (`lroundf32`) / `CubicBSpline` (`idiv`, `push_back`) / `sin`+`cos` | **Confirmed Bottleneck** | Proven by S1–S4 `perf report` & `perf annotate` |
| Scaling behavior at `50,000` particles or active `LayerMask` GPU readback | **Hypothesis (Extrapolated)** | Comp 5 in `Beyond SDR` used `Box3D` emitters capped at `2500 + 579` particles; `50,000` particles would multiply `curlNoise3D` ~16×; `LayerMask` calls 64×64 PBO readback |
| Custom GLSL / `MotionBlurEffect` (64-tap) GPU-side limits | **Out of Scope / Not CPU-Bound** | RX 7600 remained at `9–14%` busy (`~1.15 GiB` VRAM) in all active tests |
