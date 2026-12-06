<p align="center">
  <img src="assets/icon.png" alt="Iota Studio icon" width="84" />
</p>

<h1 align="center">Iota Studio</h1>

<p align="center">
  Cross-platform C++20 desktop studio, OpenGL 4.5 / WebGL2 engine, and Dear ImGui workspace for designing, previewing, and exporting audio-reactive music visualizers on <strong>Windows</strong>, <strong>Linux</strong>, and in the <strong>browser via WebAssembly</strong>.
</p>

<p align="center">
  <a href="https://vorlie.github.io/iota-studio/">Website</a> ·
  <a href="https://vorlie.github.io/iota-studio/studio/"><strong>Launch Web Studio</strong></a> ·
  <a href="https://github.com/vorlie/iota-studio/releases/latest">Downloads</a> ·
  <a href="https://vorlie.github.io/iota-studio/docs/">Documentation</a> ·
  <a href="https://vorlie.github.io/iota-studio/palette/">Palette Manager</a>
</p>

> [!WARNING]
> **Template Compatibility Disclaimer:** Any Avee Player preset (`.viz`) saved or overwritten in Iota Studio will no longer load in mobile Avee Player. Always keep backups of original `.viz` files or save edits as `.iota` projects.

## What to Expect

Iota Studio is built as an **After Effects–style compositing and motion-design studio** for audio-reactive visuals—not a one-tap mobile visualizer or an Avee Player successor. There is an intentional learning curve: complex looks are crafted by combining layers, offscreen sub-compositions, `Sound Keys` frequency bands, built-in effects (`Twitch`, `Shake`, `Blur`, `RGB Split`), timeline keyframes, and optional GLSL `@param` shaders. If you are new to this workflow, start with the bundled **Project Templates**, press `F1` inside Studio for searchable built-in docs, or read the [Online Documentation](https://vorlie.github.io/iota-studio/docs/).

## Highlights

- **HDR16F Rendering, Physical Bloom & Tonemapping** — 16-bit half-float compositing (`RGBA16F`), 6-mip Jimenez/Karis bloom pyramid with anamorphic stretch, and `ACES` / `AgX` / `PBRNeutral` / `Reinhard` tonemapping.
- **Frame-Rate-Independent Audio DSP & SoundKeys** — `Waveform`, `kissfft` Spectrum, and direct DFT (`Spectrum2`) with AGC, IEC A-weighting, beat detection, 64-frame history rings, curve splines, and 3 interactive SoundKeys frequency bands (`R1`–`R3`).
- **3D GPU Particle Engine & Camera Shake** — Up to 50,000 particles with 8 emitter shapes (including `LayerMask`), 3D curl turbulence, force fields, Aux sub-particles, Depth-of-Field bokeh, and 4-axis `S_Shake`-grade camera shake with RGB splitting.
- **Custom GLSL 450 Shaders** — Live Shader Editor with `u_time`, `u_beat`, `u_soundKeys`, secondary inputs (`TargetImage1..3` → `u_texture1..3`), live 256×2 `R32F` FFT (`u_spectrumTex`), ping-pong temporal feedback (`u_prevFrame`), canvas-below Post-FX (`composition:0`), 21 built-in `@param` presets, and the companion [Web GLSL Palette Manager](https://vorlie.github.io/iota-studio/palette/).
- **AE-Style Multi-Composition Architecture & Timeline** — Project panel with independently addressable compositions (stable IDs, per-comp resolution & FPS, safe deletion, nested `comp:<id>` pre-comps with cycle protection, viewport composition lock, and selectable export output composition), plus top-frontmost Timeline tabs, Work Area (`B`/`N`), Markers (`M`), Solo/Lock/Shy switches, Modes/Switches (`F4`), and typed cubic-bezier keyframes (`K` + Value/Speed Graph Editor).
- **AE Rigging, Inline Effect Controls & 16 Blend Modes** — `Null` layers, cycle-safe layer Parenting (`parentId`), inline Track Mattes (`Alpha`/`Luma` + inverted), 10 programmable blend modes (`Multiply`, `Overlay`, `SoftLight`, `HardLight`, `ColorDodge`, `Difference`, `Exclusion`, `Subtract`, `Lighten`, `Darken`), and AE-style **Effect Controls** stacks directly on both **Layers** (`Element::effects`) and **Compositions** (`Composition::effects`).
- **Native FFmpeg Video Layers & Analytic 2D Vector Shapes** — Hardware-accelerated planar YUV video playback (`Video`) and analytic SDF vector primitives (`Shape` with gradients, aligned strokes, Trim Paths & dashes) alongside unified layer masking.
- **Expanded Performance Overlay (`F3`)** — Switchable Compact/Detailed HUD with 120-frame sparkline, 1% low FPS, stacked `DSP/Scene/UI/GPU` pipeline bar, RAM/CPU telemetry, and live GPU/VRAM monitoring.
- **Docking Workspace & Project Tools** — Project & Asset Browser with virtual bins, Pre-Compose (`Ctrl+Shift+C`), Project Templates, snapshot Undo/Redo, searchable `F1` Docs, and `.iota` / `.viz` / `.json` portability.
- **Hardware GPU Video Export (Desktop)** — Deterministic fixed-timestep MP4 rendering (H.264/H.265 + AAC) of any selected composition via FFmpeg with auto-detected `NVIDIA NVENC`, `Linux VA-API`, `AMD AMF`, `Intel Quick Sync`, or CPU `x264`/`x265`.
- **Browser Web Studio & Opt-In MCP Bridge** — Run Studio live at [vorlie.github.io/iota-studio/studio](https://vorlie.github.io/iota-studio/studio/) with `AudioContext` decoding and IndexedDB persistence, or enable `IOTA_BUILD_MCP=ON` for full AI co-creation via `iota_mcp` (including multi-comp nesting, inline effects, rigging, and target-comp rendering — see [docs/MCP.md](docs/MCP.md)).

## Try or Download

- **Browser (No install):** Launch [Iota Studio Web Edition](https://vorlie.github.io/iota-studio/studio/) in any WebGL2 browser (drag & drop audio, `.iota`/`.viz` projects, images, fonts, or `.glsl` files; offline MP4 export requires desktop).
- **Windows x64 & Linux x86_64:** Grab the latest Inno Setup `.exe` installer, portable `.AppImage`, or `.tar.gz` from [GitHub Releases](https://github.com/vorlie/iota-studio/releases/latest) or the [Download page](https://vorlie.github.io/iota-studio/download/).
- **Arch Linux:** Build cleanly using [packaging/arch/PKGBUILD](packaging/arch/PKGBUILD):
  ```bash
  git clone https://github.com/vorlie/iota-studio.git
  cd iota-studio/packaging/arch && makepkg -si
  ```

## System Requirements

| | **Minimum** *(1080p @ 60 FPS · SDR)* | **Recommended** *(1080p–4K HDR16F · 180+ FPS)* |
| :--- | :--- | :--- |
| **OS** | Windows 10 (64-bit) or Linux x86_64 (`glibc 2.35+`, X11 / Wayland) | Windows 10 / 11 (64-bit) or Linux x86_64 (Wayland / X11) |
| **Processor** | Intel Core i3-6100 / AMD Ryzen 3 1200 (AVX2 recommended) | **AMD Ryzen 5 3600** / Intel Core i5-10400 (6C/12T, AVX2) |
| **Memory** | 4 GB RAM | **16 GB RAM** |
| **Graphics** | OpenGL 4.5 GPU, 2 GB VRAM (GTX 750 Ti / RX 550 / Intel UHD 620) | **AMD Radeon RX 7600** / NVIDIA GeForce RTX 3060 (8 GB VRAM, OpenGL 4.5+) |
| **Storage** | 100 MB available space | 500 MB+ SSD space (plus room for assets & exported MP4s) |
| **Video Export** | Optional `ffmpeg` / `ffprobe` on `PATH` | `ffmpeg` / `ffprobe` on `PATH` with VA-API, NVENC, AMF, or QSV |

> **WebGL2 Browser Fallback:** Older integrated GPUs capped at OpenGL 4.0–4.3 (e.g., Intel HD 4000) cannot create a desktop OpenGL 4.5 Core context; run [Iota Studio Web Edition](https://vorlie.github.io/iota-studio/studio/) in Chrome, Firefox, Edge, or Safari instead.

## Quick Start (Build from Source)

See the [Building & Architecture Guide](https://vorlie.github.io/iota-studio/docs/building/) for prerequisites, system requirements, unit tests, and packaging scripts.

**Windows x64 (PowerShell + VS 2022):**
```powershell
.\build.ps1            # Release build (use -Test to run CTest & smoke check, -Run to launch)
```

**Linux (GCC/Clang + Ninja):**
```bash
cmake --preset linux-gcc-ninja-release
cmake --build --preset linux-release --parallel
ctest --preset linux-release --output-on-failure
```

**WebAssembly (Emscripten + Astro):**
```bash
source ~/emsdk/emsdk_env.sh
cmake --preset wasm-emscripten-release
cmake --build --preset wasm-emscripten-release --target iota_studio
```

## Repository Layout

```text
├── apps/        # iota_studio desktop/Wasm editor & opt-in iota_mcp stdio server
├── libs/        # core, model, preset_io, dsp, audio, rhi, rhi_gl45, rhi_webgl2, engine, export, discord, mcp
├── assets/      # Application icons, bundled fonts (Wasm), and starter templates
├── installer/   # Windows Inno Setup 6 scripts & build_installer.ps1
├── packaging/   # Linux release tarball/AppImage bundler & Arch PKGBUILD
├── tests/       # Automated doctest suite
└── web/         # Astro 5 + Tailwind CSS website, Docs, GLSL Palette Manager & Web Studio host
```

## Documentation & License

- [Online Documentation Hub](https://vorlie.github.io/iota-studio/docs/) — Elements & 26 MVar modes, Custom GLSL Shaders, Linux/Wayland notes, Building & Architecture, Contributing guide, and [MCP Reference](docs/MCP.md)
- **Contributing & Codebase Docs:** See [CONTRIBUTING.md](CONTRIBUTING.md) and [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for dev workflow, architecture, and extension recipes
- Licensed under **GPL-3.0-or-later** — see [LICENSE](LICENSE).
