# Baseline Measurements & Workload Scenarios

All measurements below were captured on the exact same uninterrupted live Iota Studio instance (**PID `11567`**) running `Beyond SDR.mcp.iota` at `1920 × 1080`, `60` target FPS.

---

## 1. Reproducible Scenario Matrix

| Scenario | Audio State (MCP) | Comp 5 Particles | Main Window State | Primary Artifacts |
|---|---|---|---|---|
| **S1 — Playing (Audio + Bars)** | `audio_playing: true` (`35s → 298s`) | Hidden (`false`) | Visible (60 FPS) | `s1-pidstat`, `s1-perf-stat-{pid,tid}`, `s1-current-{pid,tid}11567.perf.data` |
| **S2 — Audio Paused** | `audio_playing: false` (`0.0s`) | Hidden (`false`) | Visible during `perf record` & `pidstat`; occluded during part of `s2-perf-stat-tid` | `s2-pidstat`, `s2-perf-stat-{pid,tid}`, `s2-paused-{pid,tid}11567.perf.data` |
| **S3 — Particles Only (Audio Paused)** | Paused | **Visible** (`Soft Glow` + `Starburst`) | Visible (60 FPS) | `s3-particles-paused-{pid,tid}11567.perf.data` |
| **S4 — Combined (Audio + Particles)** | `audio_playing: true` (`113.5s`) | **Visible** (`Soft Glow` + `Starburst`) | Visible during `pidstat`/`perf` captures | `s4-pidstat`, `s4-perf-stat-tid`, `s4-combined-{pid,tid}11567.perf.data` |

*(Limitation documented: `s3-pidstat` and `s3-perf-stat-tid` were skipped by the user during S3 execution, though both 20 s `s3-particles-paused-{pid,tid}11567.perf.data` captures completed cleanly with `0` lost samples and `~61B–63.8B` recorded cycle events, showing full 60 FPS particle load.)*

---

## 2. Quantitative OS & PMU Comparison Across Scenarios

| Metric | S1 (Audio Play, No Particles) | S2 (Audio Paused, No Particles) | S3 (Particles, Audio Paused) | S4 (Audio Play + Particles) |
|---|---|---|---|---|
| **Process CPU % (`pidstat` 10s, PID `11567`)** | **83.80%** (`83.10%` usr / `0.70%` sys) | **79.10%** (`78.20%` usr / `0.90%` sys) | — *(not recorded)* | **77.32%** (`76.82%` usr / `0.50%` sys) |
| **Main Thread CPU % (`pidstat` 10s, TID `11567`)** | **82.40%** (`98.3%` of proc) | **77.70%** (`98.2%` of proc) | — *(not recorded)* | **76.02%** (`98.3%` of proc) |
| **Audio Thread `11847` CPU %** | `0.30%` | `0.30%` | — | `0.20%` |
| **Mesa `cs0` + `gdrv0` + `gl0` CPU %** | `1.00%` | `1.20%` | — | `1.00%` |
| **TID `11567` `task-clock:u` (10s `perf stat`)** | `8,379.12 ms` (`0.84` CPUs) | `2,296.04 ms` (`0.23` CPUs)* | — | **`8,994.68 ms` (`0.90` CPUs)** |
| **TID `11567` `cpu-cycles:u` (10s)** | `29.38 B` (`3.5 GHz`) | `8.04 B` (`3.5 GHz`)* | — | **`31.68 B` (`3.5 GHz`)** |
| **TID `11567` `instructions:u` (10s)** | `80.43 B` | `21.85 B`* | — | `78.49 B` |
| **TID `11567` IPC (`insn / cycle`)** | **`2.7`** | `2.7` | — | **`2.5`** *(dropped by particles)* |
| **TID `11567` `branch-misses:u`** | `10.04 M` (**`0.3%`**) | `2.67 M` (**`0.3%`**) | — | **`169.06 M` (`4.3%` — 14.3×!)** |
| **TID `11567` `stalled-cycles-frontend:u`** | `0.02` (`531 M`) | `0.02` (`156 M`) | — | **`0.08` (`2,614 M` — 4×!)** |
| **TID `11567` `L1-dcache-load-misses:u`** | `2.8%` (`152.4 M`) | `3.0%` (`43.3 M`) | — | `2.0%` (`136.3 M`) |
| **RX 7600 `gpu_busy_percent` (Snapshot)** | `8% → 14%` | `13%` | — | `9%` |
| **RX 7600 `mem_info_vram_used`** | `1,112–1,120 MB` (`1.04 GiB`) | `1,212 MB` (`1.13 GiB`) | — | `1,236 MB` (`1.15 GiB`) |
| **PID `11567` `VmRSS`** | `440,012 kB` (`430 MiB`) | `440,012 kB` (`430 MiB`) | — | `446,292 kB` (`436 MiB`) |
| **`perf record` TID `11567` Samples / Cycles (20s)** | `3K` / `60.45 B` (`0` lost) | `2K` / `51.37 B` (`0` lost) | `3K` / **`63.80 B`** (`0` lost) | `3K` / `59.66 B` (`0` lost) |

*\*Note on S2 `s2-perf-stat-tid11567`: During that 10 s window (`02:22:27–02:22:37`), the window briefly triggered `WaylandFramePacer` throttling (~20 Hz when occluded on Hyprland), whereas `s2-perf-stat-pid11567` immediately prior (`02:22:17–02:22:27`) measured `8,207.08 ms` / `28.41 B` cycles / `76.96 B` instructions (`2.7` IPC), and a follow-up `pidstat` confirmed `80%` on `TID 11567` while visible.*

---

## 3. Capture Timestamps Log

- **S1 `proc` / `pidstat` / `mpstat` / `perf stat`:** `2026-11-29T02:12:56+01:00` → `02:13:31+01:00`
- **S1 `perf record` (PID & TID, 20 s each):** finished `02:17:50` / `02:18:xx` (`sample duration: 19,995.97 ms`)
- **S2 `perf record` (PID & TID, 20 s each):** finished `02:20:54` / `02:21:xx` (`sample duration: 19,984.73 ms`)
- **S2 `mcp` / `pidstat` / `perf stat`:** `2026-11-29T02:22:06+01:00` → `02:22:37+01:00`
- **S3 `perf record` (PID & TID, 20 s each):** finished `02:25:04` (`sample duration: 19,993.79 ms`)
- **S4 `pidstat` / `perf stat` / `perf record`:** `02:26:36` → `02:27:17` (`sample duration: 19,993.31 ms`)
- **S4 `mcp` & `proc` snapshot:** `2026-11-29T02:28:24+01:00` → `02:28:27+01:00`

---

## 4. Reconciliation With Prior User-Provided Evidence

| Prior Evidence Observation | S1–S4 Measurement Verification | Root Cause Confirmed |
|---|---|---|
| `SceneRenderer::renderFrame()`: `97.45%` Children / `0.15%` Self | **Confirmed:** `95.24%` (S1), `95.22%` (S2), `93.02%` (S3), `94.78%` (S4) Children | Main-thread orchestrator of all DSP + simulation + GL draw calls |
| `AudioAnalyzer::process()`: `80.75%` Children / `79.92%` Self | **Confirmed:** `80.27–80.79%` (S1), `78.85–79.87%` (S2), `64.45–68.31%` (S3), `67.67–70.10%` (S4) Self | 9× `Spectrum2` scalar Goertzel filterbanks on `TID 11567` |
| `lroundf32`: `2.58%` Children / `2.23%` Self | **Confirmed:** `1.96–2.03%` (S1), `1.90–1.96%` (S2), `1.31–2.01%` (S3), `1.77–2.16%` (S4) Self | `ColorRgba::lerp()` (`types.cpp:68`) called 4× per vertex in `renderSegment` |
| `ParticleSystem::stepSubstep`, `curlNoise3D`, gradient-noise hash | **Confirmed (S3 & S4):** `stepSubstep` `16.48%` incl (`16.40%` `curlNoise3D`, **`12.08%` self `hashGrad3DWithDeriv`**, `4.74%` self `gradientNoise3DDeriv`) + **14× `branch-misses` spike** | 3-octave 3D curl noise + unpredictable `if (g < ...)` branches in `hashGrad3DWithDeriv` (`particle_system.cpp:89-100`) |
| `renderBarsElement`, `interpolateBarCurve`, vertex gen, `std::fmod` | **Confirmed:** `renderBarsElement` `9.12–13.86%` incl (`3.30%` `interpolateBarCurve`, `4.44–5.15%` `renderSegment`, `1.27–1.34%` `buildShapePathPoints`, `3.50%` `drawIndexed` `memcpy`) | `CubicBSpline` (`subdivisions=8`) × 9 rings, uncached `% n` `idiv`, `std::fmod` in `packColor`, per-frame `sin`/`cos` |
