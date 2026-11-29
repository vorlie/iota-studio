# Runtime Process, Thread Mapping & Scenario 1 OS Baseline

**Target Process:** `/usr/bin/iota_studio`  
**Verified Fixed PID:** **`11567`** (running continuously since ~`01:47 CET`; never restarted)  
**MCP Live Bridge Socket:** `/run/user/1000/iota_studio_mcp.sock` (connected `client_attached: true`)

> **Important PID vs TID distinction:**  
> `PID 11567` is the Linux **process ID (TGID)** of `iota_studio` (30 threads total).  
> `TID 11567` is the **main thread's Linux thread ID** (thread group leader). Whole-process commands must use `-p 11567`, while main-thread profiling must use `-t 11567`.

---

## 1. Scenario 1 Snapshot Metadata

- **Initial observation:** `2026-11-29T02:08:38+01:00`
- **Baseline snapshot (`s1-proc-snapshot.txt`):** `2026-11-29T02:12:56+01:00` → `2026-11-29T02:13:31+01:00`
- **Memory (`PID 11567`):**
  - `VmRSS`: `440,012 kB` (~430 MiB) — `RssAnon: 333,084 kB`, `RssFile: 106,380 kB`, `RssShmem: 548 kB`
  - `VmHWM` (peak RSS): `705,992 kB` (~689 MiB)
  - `VmSize`: `1,815,400 kB` (~1.73 GiB), `VmPeak`: `2,191,080 kB`
- **Scheduler (`sched`, `/proc/11567/status`):**
  - `voluntary_ctxt_switches`: `337,299`, `nonvoluntary_ctxt_switches`: `36,883`, `se.nr_migrations`: `32,629`
  - All 12 logical CPUs allowed (`0-11`).
- **GPU (AMD RX 7600, `card1` sysfs at `02:12:56` / `02:13:31`):**
  - `gpu_busy_percent`: **`14%`** (up from `8%` at `02:08:38`)
  - `mem_info_vram_used`: `1,112,203,264` → `1,119,510,528` bytes (~1.04 GiB of `8.0 GiB` total)
  - `pp_dpm_sclk`: `1413 MHz *` (mid power state; plenty of GPU headroom)

---

## 2. Thread Enumeration (`Threads: 30`) & 10-Second `pidstat -t -p 11567 1 10`

Measured `2026-11-29T02:12:56+01:00` → `02:13:06+01:00` ([raw/s1-pidstat-p11567.txt](raw/s1-pidstat-p11567.txt)):

| Role / Group | TID(s) | Thread Name (`comm`) | Avg `%usr` | Avg `%system` | Avg `%CPU` | Notes |
|---|---|---|---:|---:|---:|---|
| **Whole Process** | **TGID `11567`** | `iota_studio` | **83.10%** | **0.70%** | **83.80%** | Sum across all 30 threads (`%wait = 0.10%`) |
| **Main UI + DSP + Render Thread** | **TID `11567`** | `iota_studio` | **82.10%** | **0.30%** | **82.40%** | **98.3% of all process CPU time!** Runs ImGui, AudioAnalyzer/SoundKeys, `SceneRenderer`, OpenGL calls |
| Mesa/AMDGPU Command Submit | `11575` | `iota_studi:cs0` | 0.10% | 0.40% | 0.50% | Kernel/drm command submission |
| Mesa Gallium Driver Thread | `11580` | `iota_stu:gdrv0` | 0.40% | 0.00% | 0.40% | `radeonsi` GL driver worker |
| Audio / Miniaudio Playback | `11847` | `iota_studio` | 0.10% | 0.20% | 0.30% | Real-time PCM callback (low CPU: lock + copy) |
| Mesa GL Thread | `11581` | `iota_studi:gl0` | 0.00% | 0.10% | 0.10% | Mesa GL thread |
| Mesa Shader Compilers / Trace / Disk | `11576–79, 11582, 11842–43, 11864, 11946` | `disk$0`, `sh0–2`, `sh_opt0–1`, `traceq0` | 0.00% | 0.00% | 0.00% | Idle after initial shader compile |
| GTK / File Dialog / Pango / GLib | `11569–71, 11573–74, 11583–84` | `[pango] fontcon`, `pool-spawner`, `gmain`, `gdbus`, `dconf worker`, `async-io`, `gly-global-exec` | 0.00% | 0.00% | 0.00% | Idle helper threads |
| Discord Social SDK / WS | `11858–63` | `WebSocketClient`, `iou-sqp-11858` | 0.00% | 0.00% | 0.00% | Idle io_uring / WS pool |
| Other `iota_studio` workers | `11585`, `20648`, `21164` | `iota_studio` | 0.00% | 0.00% | 0.00% | MCP Live Bridge / idle worker threads (`21164` spawned after MCP connect) |

### System-Wide CPU Utilization (`mpstat -P ALL 1 5`, `02:13:06–02:13:11`)

- Total CPU utilization across 12 threads: **`12.85%` active (`87.15%` idle)** (`11.62% %usr`, `0.82% %sys`).
- Main thread `TID 11567` migrates primarily across **CPU `0`, `6`, `7`, `1`, `3`** (reaching `42–64%` instantaneous per-logical-CPU load), while cores `4, 5, 8, 9, 10, 11` sit `92–99%` idle.
- **Conclusion:** Iota Studio is **severely single-core bound on `TID 11567`** while `~10.5` logical CPU cores and `~86%` of RX 7600 GPU capacity remain unused.

---

## 3. Scenario 1 Hardware PMU Counters (`perf stat -d -d`)

### Whole Process (`-p 11567`, 10.002s, `02:13:11` → `02:13:21`) — [raw/s1-perf-stat-pid11567.txt](raw/s1-perf-stat-pid11567.txt)
- `task-clock:u`: **`8,562.25 msec`** (`0.9` CPUs utilized)
- `cpu-cycles:u`: **`29,566,538,664`** (`3.5 GHz`)
- `instructions:u`: **`80,512,387,302`** (**`2.7` IPC**)
- `branches:u`: `3,717,510,811`, `branch-misses:u`: `11,354,985` (**`0.3%` miss rate**)
- `L1-dcache-load-misses:u`: `160,310,310` (**`2.9%` L1d miss rate**), `L1-icache-load-misses:u`: `7,420,982` (`1.6%`)
- `stalled-cycles-frontend:u`: `634,309,340` (`0.02` frontend idle)

### Main Thread Only (`-t 11567`, 10.001s, `02:13:21` → `02:13:31`) — [raw/s1-perf-stat-tid11567.txt](raw/s1-perf-stat-tid11567.txt)
- `task-clock:u`: **`8,379.12 msec`** (`0.84` CPUs utilized — matches `pidstat` `82.40%`!)
- `cpu-cycles:u`: **`29,380,628,801`** (`3.5 GHz`)
- `instructions:u`: **`80,429,389,503`** (**`2.7` IPC**)
- `branches:u`: `3,699,246,947`, `branch-misses:u`: `10,038,879` (**`0.3%` miss rate**)
- `L1-dcache-load-misses:u`: `152,363,810` (`2.8%`), `L1-icache-load-misses:u`: `5,515,471` (`1.5%`)
- `stalled-cycles-frontend:u`: `531,126,178` (`0.02`)

### PMU & Cross-Scenario Interpretation (S1–S4)
1. **99%+ of cycles and instructions occur on `TID 11567` across every scenario** (`82.40%` CPU in S1, `77.70%` in S2 paused, `76.02%` in S4 combined). Thread allocation across the 30 threads never changed; `TID 11847` (`miniaudio` callback) stays `0.2–0.3%`, and Mesa GL threads (`cs0`, `gdrv0`, `gl0`) stay `1.0–1.2%` combined.
2. **S1 / S2 (`2.7` IPC, `0.3%` branch misses):** Pure predictable Goertzel arithmetic (`~8.04B` instructions/s) — **even when audio is paused/stopped at `0.0s` (`S2`)**, `TID 11567` stays at `77.70%` whenever the window is visible!
3. **S4 Combined Audio + Particles (`raw/s4-perf-stat-tid11567.txt`):** Enabling Comp 5 Particles (`Soft Glow` + `Starburst`) pushed `TID 11567` to **`8,994.68 ms` (`0.90` CPUs, `31.68 B` cycles)**, caused **`branch-misses:u` to jump 14.3× (`0.3%` → `4.3%`, `169.06 M` misses / 10 s)** and **`stalled-cycles-frontend:u` to quadruple (`0.02` → `0.08`)**, dropping IPC to **`2.5`** due to random-hash branches in `hashGrad3DWithDeriv()`.
4. **`WaylandFramePacer` Behavior Observed:** When the Iota Studio window is hidden/occluded on Hyprland (seen briefly during `s2-perf-stat-tid11567.txt`, `2,296 ms` / 10 s), `WaylandFramePacer::waitForFrameOrTimeout(50)` (`editor_app.cpp:407-418`) limits ticks to ~20 Hz; whenever visible at 60 FPS, `TID 11567` returns immediately to `76–82%`.
5. **Call-Graph & Line Annotation Status:** Complete across **S1, S2, S3, and S4** (`0` lost samples across all 8 `.perf.data` files; see [baseline.md](baseline.md) and [hotspots.md](hotspots.md)).
