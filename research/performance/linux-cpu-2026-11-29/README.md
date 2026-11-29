# Iota Studio — Linux CPU Performance Research & Evidence Collection

**Date:** `2026-11-29`  
**Target Process:** `/usr/bin/iota_studio` (**PID `11567`**, kept running continuously without interruption or source changes)  
**Target Binary:** `iota-studio-git 1.15.1.r65.g58082c7-1` (`iota-studio-git-debug` detached DWARF symbols installed)  
**Environment:** AMD Ryzen 5 3600 (6C/12T), AMD Radeon RX 7600 8 GB (Mesa `26.3.1`), Arch Linux (`7.3.6-zen1-1-zen`), Hyprland / Wayland  
**MCP Live Bridge:** Connected read-only via `/run/user/1000/iota_studio_mcp.sock`

---

## Executive Summary

1. **Extreme Single-Thread Saturation While 11/12 CPU Threads & RX 7600 GPU Sit Idle:** Across all active 60 FPS workloads, main thread **`TID 11567`** consumes **`97–99%` of total process CPU** (`76–82.4%` of one logical core; **`~80.4B` instructions / `10s` at `2.7` IPC**, `3.5 GHz`), while system CPU is **`87.15%` idle** and RX 7600 GPU utilization is **`9–14%`**.
2. **Primary Bottleneck (`64.5%–80.8%` Self CPU) — `AudioAnalyzer::process()` (`Spectrum2` Goertzel):**
   - Read-only MCP inspection revealed the active `Beyond SDR.mcp.iota` project contains **9 active `AudioProvider` layers** (`sampleProvider = Spectrum2`, `256` bars each, `110–210 ms` windows totaling `62,840` PCM samples/frame @ 44.1 kHz).
   - That executes **`16,087,040` Goertzel steps/frame (~965M/s at 60 FPS)** serially on `TID 11567`, **even when audio is paused/stopped at `0.0s`** (`S2`: `79.87%` self), because `SceneRenderer::renderFrame()` has no paused/timestamp cache.
   - Binary disassembly proves `/usr/bin/iota_studio` was built with baseline `-march=x86-64` (`0` `%ymm` AVX2 ops, `0` `vfmadd`), and GCC compiled the 4-wide Goertzel inner loop (`sample_providers.cpp:639–649`) into **scalar** `mulsd`/`addsd`/`subsd` (`0` packed `mulpd`), plus repeated inner-loop `cvtss2sd` casts.
3. **Secondary Bottleneck in Audio/Bars (`9.1%–13.9%` Inclusive) — `renderBarsElement()`:**
   - Driven by **9 `Bars` rings** (`CubicBSpline`, `curveSubdivisions = 8` → `18,432` vertices/frame): `renderSegment()` (`2.4%–3.9%` self), **`libm` `lroundf32` (`1.3%–2.2%` self)** from `ColorRgba::lerp()` (`types.cpp:68` called 4× per vertex even when `colorFrom == colorTo`), `interpolateBarCurve()` (`~3.1%–3.3%` inclusive, `idiv` `% n` per tap), `buildShapePathPoints()` (`~1%`, 18,432 `sin`/`cos` calls/frame), and `Gl45RenderDevice::drawIndexed` `memcpy` (`~2.3%–3.5%`).
4. **Particle Workload (`13.9%–18.4%` Inclusive in S3/S4) — Random Branching Inside `hashGrad3DWithDeriv()`:**
   - Enabling Comp 5's `Soft Glow` (`2500`) + `Starburst` (`579`) particles with `turbulenceOctaves = 3` (only `turbulenceAffectSize != 0`, yet running full 9× `gradientNoise3DDeriv`) caused **`branch-misses:u` to spike 14.3×** from **`0.3%` (`10M`/10s)** to **`4.3%` (`169.1M`/10s)** and lowered IPC from **`2.7` → `2.5`**.
   - `perf annotate` proves **62%+ of `hashGrad3DWithDeriv()`** (`particle_system.cpp:84, 89, 94, 96`) is stalled on `test` + conditional jumps fed by pseudorandom hash bits (`h & 15u`).

---

## Methodology & Constraints Honored

- **Strict non-mutation:** Zero changes to source code, build config, `.gitignore`, system `sysctl`/governors, or project files. PID `11567` remained alive cleanly throughout all captures (`02:08–02:30 CET`).
- **Four reproducible scenarios captured on live PID `11567`:**
  - **S1:** Audio Playing + 9× `Spectrum2` + 9× `Bars` (Particles hidden)
  - **S2:** Audio Paused (`audio_time_sec = 0.0`) + 9× `Spectrum2` + 9× `Bars` (Particles hidden)
  - **S3:** Audio Paused + Comp 5 Particles Visible (`Visible = true`)
  - **S4:** Combined — Audio Playing + Comp 5 Particles Visible
- **Whole-process (`-p 11567`) vs main-thread (`-t 11567`) `perf record -F 199 -g --call-graph dwarf`** (`0` lost samples across all 8 `.perf.data` captures) + `perf stat -d -d` + `pidstat -t -p 11567` + read-only MCP snapshots.

---

## Deliverable Index

| File | Contents |
|---|---|
| [README.md](README.md) | Research overview, methodology, and executive findings (this file) |
| [environment.md](environment.md) | Hardware topology (`lscpu`/`lstopo`), RX 7600, Arch kernel/packages, compiler flags & ISA disassembly proof |
| [runtime-process.md](runtime-process.md) | PID `11567` vs TID `11567` mapping, all 30 threads, per-thread `pidstat`, memory, GPU sysfs, `WaylandFramePacer` |
| [baseline.md](baseline.md) | Full S1–S4 workload matrix (`pidstat`, `perf stat`, `gpu_busy_percent`), timestamps & prior-evidence reconciliation |
| [hotspots.md](hotspots.md) | Ranked CPU bottlenecks across S1–S4 (Inclusive vs Self), `perf annotate` assembly lines, Confirmed vs Hypotheses |
| [architecture.md](architecture.md) | Deep source-code & assembly analysis of DSP, Particles (`hashGrad3DWithDeriv` / `curlNoise3D`), and Bars/Rendering |
| [optimization-proposals.md](optimization-proposals.md) | Prioritized optimization roadmap (algorithmic, SIMD/SoA, multithreading, GPU compute) with impact/risk/parity notes |
| [mcp-findings.md](mcp-findings.md) | Strictly separated read-only MCP capabilities, project graph, and S1/S2/S4 runtime configuration |
| [commands.log](commands.log) | Exact timestamped log of profiling and diagnostic commands |
| [raw/](raw/) / [reports/](reports/) / [mcp/](mcp/) | Raw `.perf.data` (`s1`–`s4`), `pidstat`/`perf stat`/`mpstat`, `perf report`/`annotate` text, verbatim MCP JSONs |
