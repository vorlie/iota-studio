# Environment, Hardware, Kernel & Build Details

**Captured:** `2026-11-29T02:12:27+01:00`  
**Raw artifacts:**
- [raw/env-lscpu.txt](raw/env-lscpu.txt)
- [raw/env-lstopo.txt](raw/env-lstopo.txt)
- [raw/env-system.txt](raw/env-system.txt)
- [raw/binary-metadata.txt](raw/binary-metadata.txt)
- [raw/binary-isa-check.txt](raw/binary-isa-check.txt)
- [raw/binary-hotfn-disasm.txt](raw/binary-hotfn-disasm.txt)
- [raw/binary-goertzel-loop.txt](raw/binary-goertzel-loop.txt)

---

## 1. Host Hardware & Topology

| Subsystem | Observed Specification | Source |
|---|---|---|
| **CPU** | AMD Ryzen 5 3600 6-Core Processor (`AuthenticAMD`, family `23`, model `113`, stepping `0`, microcode `0x8701035`) | `lscpu` |
| **Logical CPUs / Topology** | 6 physical cores / 12 SMT threads (`CPU 0–11`), 1 NUMA node (`16 GiB` RAM) | `lscpu`, `lstopo` |
| **Caches** | L1d: `6 × 32 KiB` (`192 KiB`), L1i: `6 × 32 KiB` (`192 KiB`), L2: `6 × 512 KiB` (`3 MiB`), L3: `2 × 16 MiB` (`32 MiB`, dual CCX!) | `lscpu`, `lstopo` |
| **ISA Capabilities** | `sse`, `sse2`, `ssse3`, `sse4_1`, `sse4_2`, `avx`, `avx2`, `fma`, `f16c`, `bmi1`, `bmi2` | `lscpu` |
| **CPU Boost & Governor** | **`Frequency boost: disabled`**; `CPU max MHz: 4208.45`, `CPU min MHz: 557.75`; all 12 logical CPUs on `powersave` (`~3.5 GHz` observed under load in `perf stat`) | `lscpu`, `cpufreq`, `perf stat` |
| **CPU Thermal** | `Tctl: +38.5°C`, `Tccd1: +37.8°C` | `sensors` |
| **GPU** | AMD Radeon RX 7600 (`0x7480`, `radeonsi, navi33, ACO, DRM 3.64`), `8,192 MiB` VRAM (`8,573,157,376` bytes), `sclk` levels `255 / 1413* / 2283 MHz`, `35 W / 135 W` PPT | `glxinfo -B`, `sensors`, `sysfs` |
| **OpenGL Driver** | Mesa `26.3.1-arch1.3` (`1:26.3.1-3`), OpenGL 4.6 Core / Compat, GLES 3.2 | `glxinfo -B`, `pacman -Qi` |

> **Architectural note on Zen 2 topology:** `lstopo` confirms two separate `16 MiB` L3 CCX domains on Ryzen 5 3600 (3 cores / 6 threads per CCX). Any future multi-threading work should keep cross-thread shared writes minimal so threads do not bounce dirty cache lines across CCXs.

---

## 2. Operating System & Kernel Observability Constraints

| Item | Value | Source |
|---|---|---|
| **Distribution** | Arch Linux (rolling) | `/etc/os-release` |
| **Kernel** | `Linux 7.3.6-zen1-1-zen #1 ZEN SMP PREEMPT_DYNAMIC` | `uname -a` |
| **`kernel.perf_event_paranoid`** | **`2`** (disallows unprivileged `perf record` on both hardware PMUs and `task-clock`/`cpu-clock`) | `/proc/sys/kernel/perf_event_paranoid` |
| **`kernel.kptr_restrict`** | `0` | `/proc/sys/kernel/kptr_restrict` |
| **User `perf stat`** | **Works unprivileged** for `:u` user-space hardware counters (`cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`, `L1-dcache-load-misses:u`, `task-clock:u`) | Verified empirically |
| **User `perf record`** | **Blocked without `sudo` / `CAP_PERFMON`** under `perf_event_paranoid = 2` (`SUDO_NOPASSWD=no`) | Verified empirically |

---

## 3. Running Executable, Build Configuration & Installed ISA

| Item | Observed Value | Source |
|---|---|---|
| **Executable** | `/usr/bin/iota_studio` (`4.8 MiB`, `4,935,688` bytes, ELF 64-bit LSB PIE, stripped, BuildID `7ee5be8207d044f3029c8b6c92cdf239d80a71ef`) | `file`, `ls`, `readelf` |
| **Debug Symbols** | **Installed cleanly!** `/usr/lib/debug/usr/bin/iota_studio.debug` (`63 MiB`, `65,584,880` bytes) via `.gnu_debuglink` (`iota-studio-git-debug 1.15.1.r65.g58082c7-1`) | `readelf`, `pacman -Qi` |
| **Package** | `local/iota-studio-git 1.15.1.r65.g58082c7-1` built `2026-11-27 23:07:34 CET` | `pacman -Qi`, `packaging/arch/PKGBUILD` |
| **Compiler** | `GCC: (GNU) 16.2.1 20260810` | `readelf -p .comment /usr/bin/iota_studio`, `gcc --version` |
| **Arch `makepkg` Flags** | `CFLAGS="-march=x86-64 -mtune=generic -O2 -pipe -fno-plt -fexceptions ..."`, `CXXFLAGS="$CFLAGS -Wp,-D_GLIBCXX_ASSERTIONS"`, `OPTIONS=(... debug lto)` (`CMAKE_BUILD_TYPE=Release`, C++20, LTO enabled) | `/etc/makepkg.conf`, `PKGBUILD` |

### Key Compiler / ISA Finding (Directly Verified via `objdump`)

Although the Ryzen 5 3600 supports **AVX2** and **FMA**, Arch's generic package flags (`-march=x86-64`) restrict the shipped `/usr/bin/iota_studio` binary strictly to **baseline x86-64 / SSE2**:

- Entire `.text` section (`0x3d7353` bytes):
  - `%ymm` AVX/AVX2 instructions: **`0`**
  - `vfmadd` / `vfmsub` FMA instructions: **`0`**
  - `%zmm` AVX-512 instructions: **`0`**
- Inside `iota::dsp::AudioAnalyzer::process`'s 4-wide Goertzel inner loop (`0x3d59aa–0x3d5a0d`):
  - `mulpd` / `addpd` / `subpd` (even 128-bit SSE2 packed doubles): **`0`**
  - Instead, GCC emitted **scalar** `mulsd` / `addsd` / `subsd` plus `cvtss2sd` inside the inner loop and 6 `movapd` shift moves per sample across the 4 scalar accumulator chains.
- Also note `CXXFLAGS` includes `-Wp,-D_GLIBCXX_ASSERTIONS`, which injects runtime bounds-check branches into `std::vector` / `std::span` indexing (visible as `[clone .cold]` assertion stubs in `AudioAnalyzer::process` and `stepSubstep`).
