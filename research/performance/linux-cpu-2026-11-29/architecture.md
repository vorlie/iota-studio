# Architecture & Hot-Path Implementation Analysis

This document traces the exact C++ implementations and compiled machine code behind the three investigation targets (Audio Analysis, Particle Simulation, Rendering/Vertex Generation).

---

## 1. Audio Analysis (`AudioAnalyzer::process` & `SoundKeysProcessor`)

**Files:**
- [libs/dsp/src/sample_providers.cpp](../../../libs/dsp/src/sample_providers.cpp) (`AudioAnalyzer::process`, lines 417–702)
- [libs/dsp/include/iota/dsp/filters.hpp](../../../libs/dsp/include/iota/dsp/filters.hpp) (`expSmoothingAlphaMs`, `frameRateIndependentAlpha`, `SharpenKernel`, `GaussianImpulseKernel`, `FrequencySmoother`, `BarHistoryRing`, `interpolateBarCurve`)
- [libs/dsp/src/sound_keys.cpp](../../../libs/dsp/src/sound_keys.cpp) (`SoundKeysProcessor::process`, lines 100–212)
- [libs/engine/src/scene_renderer.cpp](../../../libs/engine/src/scene_renderer.cpp#L3268-L3297) (multi-provider dispatch loop)
- [libs/audio/src/audio_engine.cpp](../../../libs/audio/src/audio_engine.cpp#L197) (44,100 Hz decode target)

### 1.1 Why `Spectrum2` Dominates CPU (`O(P × B × N)` Goertzel)

In `SceneRenderer::renderFrame()`, lines 3269–3297 iterate sequentially on the main thread over every `AudioProvider` in the project (9 in `Beyond SDR.mcp.iota`):
1. **Repeated PCM Extraction Under Lock (`audio.extractMonoWindow`):** Acquires `trackMutex` 9 separate times per frame and copies up to `9,261` floats (`62,840` total floats/frame) even though all 9 windows end at the same `queryTime` and simply have different lengths (`110–210 ms`).
2. **Per-Frame Amplitude Scan (`lines 428–439`):** Walks `monoPcm` computing RMS in `double` (`cvtss2sd`) + peak `abs` even though `decimation == 1` `windowedPcm` will immediately re-read the exact same array.
3. **Why Goertzel (`Spectrum2`, lines 593–685) is ~100× More Work Than FFT (`Spectrum`):**
   - For `N = 9,261` samples and `B = 256` bars, an **FFT (`Spectrum`)** costs `O(N log N)` (~`16,384 × 14 ≈ 229k` ops regardless of bar count `B`) — and runs at sample rate / 2 if `highQualityAudioCapture == false`.
   - **`Spectrum2` (Goertzel)** runs a direct 2nd-order IIR filter for *each* of the `B = 256` frequencies across *every* sample `n = 0..nSamples-1` with **no decimation** (`highQualityAudioCapture = true`):
     - Work per provider = `N × B` steps (`9,261 × 256 = 2.37M` steps for Feed 1; `16.09M` steps across all 9 providers/frame; **`965M` steps/sec** at 60 FPS).
4. **Why the "4-Wide" Goertzel Loop (`lines 629–664`) Emits Scalar SSE2:**
   - Verified in [raw/binary-goertzel-loop.txt](raw/binary-goertzel-loop.txt) (`0x3d59aa–0x3d5a0d`):
     - Compiling with Arch's `-march=x86-64` forbids AVX2/FMA (`%ymm` count = 0).
     - Using 4 separate local `double` variables (`s10..s13`, `s20..s23`) instead of an explicit `double[4]`/SIMD type prevented GCC 16.2.1 from packing even 2-wide SSE2 `mulpd`/`addpd` (**0 packed PD ops emitted**).
     - Inside the `nSamples` loop (`lines 639–649`), `cvtss2sd` converts `xPtr[n]` (`float`) to `double` **on every outer-loop chunk `b/4`** (`64 × 62,840 = 4.02M` extra `cvtss2sd` conversions/frame).
     - Furthermore, each recurrence chain (`t = x + tc*s1 - s2`) updates 4 scalar accumulators with register-to-register `movapd` swaps (`20+` scalar FP uops per 4 samples).
   - **Double vs Float precision question:** `double` is mathematically justified at low frequencies (`lowerHz = 0.1–20 Hz` at `fs = 44,100 Hz`, where `2*cos(omega) ≈ 2 - 1e-8` and float32 Goertzel loses mantissa precision over 9,000 samples). However, computing **sub-bass/low-frequency bars via decimated multirate low-pass** (e.g., 4× or 8× downsample before Goertzel when `higherHz <= 2500 Hz` — notice `Beyond SDR` has `higherHz = 460 Hz`!!) cuts `nSamples` by **16×–32×** with **better** frequency resolution and dramatically lower numerical drift!
   - Alternatively, **zero-padded real FFT (`pffft` / `kiss_fftr`)** computes all frequencies up to Nyquist in a fraction of a millisecond, or **precomputing/reusing one shared FFT/STFT across all 9 `AudioProvider`s** when `audioDurationMs` varies (e.g., sliding STFT or 1 FFT per unique window length) removes the `9×` duplication.

### 1.2 Other DSP Costs Observed in Code
- **`AgcEnvelope::update()` (`lines 299–312`) and `AudioAnalyzer::process()`:** Calls `std::pow` (via `frameRateIndependentAlpha`, `filters.hpp:54`) `2–3×` per provider per frame (`powf@GLIBC_2.27` PLT call confirmed at `0x3d54fb`).
- **Beat detector (`lines 322–374`) & `BarHistoryRing::pushFrame` (`filters.hpp:331`):** Linear scans over 256 smoothed bars (`BeatDetectorState::update`) + `vector::assign` copy of 256 floats into the 64-entry ring buffer every frame × 9 providers. Negligible compared to Goertzel, though `std::lround` is called in `BeatDetectorState::update` lines 332–333.
- **`SoundKeysProcessor::process` (`sound_keys.cpp:100–212`):** Executes only **once per frame** (on provider 1) over 3 ranges × `~95` bars. Completely trivial CPU cost compared to `AudioAnalyzer`.

---

## 2. Particle System (`ParticleSystem::stepSubstep`, `curlNoise3D`, `buildGeometry`)

**Files:**
- [libs/engine/include/iota/engine/particle_system.hpp](../../../libs/engine/include/iota/engine/particle_system.hpp) (`Particle`, `ParticleSimConfig`, `DrawItem`)
- [libs/engine/src/particle_system.cpp](../../../libs/engine/src/particle_system.cpp) (`gradientNoise3DDeriv` L110, `curlNoise3D` L305, `stepSubstep` L597, `buildGeometry` L819)

### 2.1 Structural Bottlenecks in `stepSubstep()`
1. **Array-of-Structures (`AoS`) Layout (`Particle` struct):**
   - `std::vector<Particle>` stores 25+ fields per particle (`x,y,z,vx,vy,vz,age,maxAge,...` plus two `Vec3` `orbitAxisU/V` = ~108 bytes/particle) interleaved even when features (`orbitalSpin`, `sideSineWave`, `aux`, `customColor`) are disabled.
   - Prevents compiler auto-vectorization across `4–8` particles at once and wastes cache lines during `curlNoise3D` and drag updates.
2. **Unnecessary 3D Curl Noise Work (`lines 305–328`, `718–733`):**
   - When `hasTurbulence` is true (even if only `turbulenceAffectSize != 0` with `AffectPos == 0` and `AffectOpacity == 0`, as in **`Beyond SDR.mcp.iota` Comp 5!**):
     - `curlNoise3D` evaluates **`3 × octaves`** full calls to `gradientNoise3DDeriv()` (`9` calls for 3 octaves!).
     - Each `gradientNoise3DDeriv()` computes **8 `hashGrad3DWithDeriv` corners** (72 lattice gradient hashes per particle per substep!). For `2,500 + 579 = 3,079` particles × 1–2 substeps @ 60 FPS = **13.3M–26.6M 3D hash evaluations/sec**!
     - **`perf annotate` + PMU confirmation (`reports/s3-tid11567-annotate.txt`, `raw/s4-perf-stat-tid11567.txt`):** `hashGrad3DWithDeriv()` (`12.08%` self CPU in S3; `9.35%` self in S4) feeds pseudorandom hash bits (`h & 15u`) into nested conditional branches (`particle_system.cpp:84, 89, 94, 96`), which consume **62.1% of all samples inside `hashGrad3DWithDeriv`** (`26.01%` on line 84, `21.31%` on line 89, `8.18%` on line 96, `6.54%` on line 94) and caused **`branch-misses:u` to jump 14.3× (`0.3%` → `4.3%`, `169.1M` misses / 10 s in S4)**!
     - Disassembly ([raw/binary-hotfn-disasm.txt](raw/binary-hotfn-disasm.txt)) shows `gradientNoise3DDeriv` runs purely in scalar SSE (`mulss`, `addss`, `subss`, `cvttss2si` for `std::floor`), with **zero** SIMD packing across the 8 corners or across particles.
     - Additionally, when `turbulenceAffectPos == 0 && turbulenceAffectOpacity == 0` (only `AffectSize` is enabled, like in `Beyond SDR`), `curl.y` and `curl.z` (and `dPy`!) are only partially used or `curl.x = dPz.dy - dPy.dz` doesn't even need `dPx`! Better yet, `gradientNoise3D` scalar value noise (1× cost instead of 3× curl vector) wasn't separated from vector curl.
3. **Per-Particle Transcendentals & Branches Inside Substep Loop (`lines 656–802`):**
   - Optional `sqrt` + `atan2` / `sin` / `cos` inside orbital spin (`lines 745–746`), side-sine wave (`lines 758–759`), force fields (`line 683`).
   - Serial single-threaded execution in `SceneRenderer::renderParticlesElement()`, despite each particle's force/turbulence update being 100% embarrassingly parallel until `pendingAux_` append.
4. **Vector `preRun` Simulation Stalls:**
   - Not hit every frame after initial warmup, only on reset (`preRunSec / dt` substeps).

### 2.2 `buildGeometry()` Costs (`lines 819–1062`)
1. **Per-Particle Color Math (`lines 940–980`):**
   - Computes `ColorHslaNorm::lerp()` → `std::fmod` (`if hueShift`) → **`ColorHslaNorm::toRgba()` → `ColorRgba::fromFloat4()`**, which invokes **`std::lround` 4× per alive particle per frame** (`types.cpp:60`). When `aux` is active, calls `std::lround` 3 more times (`lines 966–968`).
2. **Per-Particle Trig (`lines 1014–1015`):**
   - Always computes `std::cos(it.angle)` and `std::sin(it.angle)` per particle even when `angle == 0.0f` and even when emitting axis-aligned or unrotated `GlowSphere`/`Sprite` quads.
3. **CPU Back-to-Front `std::stable_sort` (`line 1004`):** Uses `std::stable_sort` (allocates temporary merge buffer when heap permits) on `DrawItem` (`40` bytes each) whenever `Alpha`/`PreMulAlpha` + 3D depth is enabled.
4. **CPU-Side Quad Expansion (`lines 1026–1036`):** Generates 4 × 24-byte vertices + 6 `uint32_t` indices (120 bytes/particle) every frame on CPU into `scratchVerts`/`scratchIndices` and `memcpy`s into `Gl45RenderDevice`'s mapped persistent ring (`gl45_device.cpp:1049-1054`), rather than GPU instancing / geometry-less quad expansion (`gl_VertexID`).

---

## 3. Rendering & Vertex Generation (`renderBarsElement`, `interpolateBarCurve`, `lroundf32`, `std::fmod`)

**Files:**
- [libs/engine/src/scene_renderer.cpp](../../../libs/engine/src/scene_renderer.cpp) (`renderSegment` L1569–1713, `renderBarsElement` L1715–1808, `buildShapePathPoints` L330–443)
- [libs/dsp/include/iota/dsp/filters.hpp](../../../libs/dsp/include/iota/dsp/filters.hpp#L478-L535) (`interpolateBarCurve`)
- [libs/core/src/types.cpp](../../../libs/core/src/types.cpp#L60-L71) (`ColorRgba::fromFloat4`, `ColorRgba::lerp`)

### Verified Root Causes of Rendering Hotspots

1. **`lroundf32` (`ColorRgba::lerp` & `ColorRgba::fromFloat4`):**
   - `libs/core/src/types.cpp:68` implements byte mixing as `std::lround((1.0f - u) * a + u * b)` (`4` calls per `ColorRgba::lerp`).
   - Because Arch builds without fast-math/inline rounding, GCC emits a **`libm` PLT call (`lroundf@PLT`)** instead of an inline `cvtss2si` or `(int)(x + 0.5f)`!
   - In `Beyond SDR.mcp.iota`: **9 `Bars` rings × 2,048 vertices = 18,432 vertices/frame → `73,728` calls to `std::lround` per frame (`4.42M` libm calls/sec)** inside `renderSegment::packColor()` — **even when `cFrom == cTo`** (`Ring 1` is solid `#FFFFFFFF`, `Ring 9` is solid `#FF1EFF00`)!
2. **`std::fmod` (`renderSegment::packColor`, line 1612):**
   - Calls `std::fmod(idx / (count - 1) + colorOffset, 1.0f)` (`fmodf@PLT` libm call!) on every single vertex (`18,432` times/frame = `1.11M` calls/sec) even when `colorOffset == 0.0f` and `cFrom == cTo`!
3. **Per-Frame Trig & Normal Recomputation (`buildShapePathPoints`, lines 434–442):**
   - Recomputes `count` (up to `2,048` per ring × 9 rings = `18,432`/frame = `1.11M`/sec) pairs of **`std::cos(ang)` + `std::sin(ang)`** every single frame even when `ShapePath` (`Circle`, `count`, `radius`, `gap`, `rect`) has not changed between frames (or even simpler: unit-circle LUT / recurrence `(c, s)` rotation matrix!).
   - In `Line` mode (`lines 1628–1656`), `renderSegment` iterates with `scratchVerts.push_back` (branching on capacity) and packs duplicate vertices/colors on a CPU vertex buffer every frame.
4. **`interpolateBarCurve` (`filters.hpp:478–535`):**
   - `CubicBSpline` with `subdivisions = 8` expands `256` bars → `2,048` points per ring (`18,432` scalar cubic spline evaluations/frame) with modular `% n` wrap per sample (`sampleAt` called `4×` per outer segment instead of sliding `[p0, p1, p2, p3]` registers) and recomputes basis polynomials `(b0, b1, b2, b3)` inside the `i` loop even though `b0[s], b1[s], b2[s], b3[s]` depend **only on `s = 0..subs-1`**, not `i`!
5. **`SceneRenderer` Property Lookups (`findPropCI`):**
   - Every frame, `SceneRenderer` executes case-insensitive string linear scans (`findPropCI`) across `PropertyBag::items_` for every visible element's properties without a compiled/cached property view or frame index.
6. **Composition Render Target Management (`ensureRenderTargets` & `computeCompositionOrder`):**
   - Holds dedicated persistent FBOs (`8` `compTargets` + `blurFullA/B` + `canvasSnapshotRt` + pyramids) without pooling or aliasing; `MotionBlurEffect` in Comp 7 uses `blurSamples = 64` shader taps on GPU (`14%` GPU busy — GPU is not the bottleneck).
