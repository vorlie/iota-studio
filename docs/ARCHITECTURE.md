# Iota Studio - Architecture & Codebase Guide

This document explains how Iota Studio is structured, how a frame flows from audio samples to OpenGL 4.5 / WebGL2 pixels, and how to add new elements, shaders, MVar modes, or starter templates without breaking desktop, WebAssembly, MCP, or automated tests.

---

## 1. Architecture & Library Dependency Graph

Core domain logic lives in UI-agnostic C++20 static libraries under `libs/`, shared identically across four entry points: `iota_studio` (Desktop), `iota_studio.js`/`.wasm` (WebAssembly), `iota_mcp` (headless MCP server), and `iota_tests` (`doctest`).

```text
  +--------------------+        +-----------------------+        +--------------------+
  |  apps/studio       |        |  apps/mcp             |        |  tests/iota_tests  |
  |  ImGui + GLFW      |        |  stdio JSON-RPC 2.0   |        |  doctest suite     |
  +---------+----------+        +-----------+-----------+        +---------+----------+
            |                               |                              |
            +---------------+---------------+------------------------------+
                            |
           +----------------+----------------+----------------+
           v                                 v                v
  +-----------------+               +----------------+  +-------------+
  |  libs/preset_io |               |  libs/export   |  |  libs/mcp   |
  |  .iota/.viz/json|               |  FFmpeg pipe   |  |  tools + IPC|
  +--------+--------+               +-------+--------+  +------+------+
           |                                |                  |
           |             +------------------+------------------+
           |             v
           |    +-----------------+       +-----------------------+
           |    |  libs/engine    | ----> | libs/rhi              |
           |    |  SceneRenderer  |       | (IRenderDevice)       |
           |    +---+----+----+---+       +-----+-----------+-----+
           |        |    |    |                 |           |
           |        v    v    v                 v           v
           |    +-----+ +---------+     +-----------+ +-----------+
           |    |audio| |libs/dsp |     |rhi_gl45   | |rhi_webgl2 |
           |    +--+--+ +----+----+     |(Desktop)  | |(Browser)  |
           |       |         |          +-----------+ +-----------+
           +-------+----+----+
                        v
               +-----------------+
               |   libs/model    |  Scene graph, PropertyBag, MVar, CommandStack
               +--------+--------+
                        v
               +-----------------+
               |    libs/core    |  Types, ZIP, UTF-8 paths, ProceduralAssets, UpdateChecker
               +-----------------+

  (Optional desktop sidebar utility: libs/discord -> Discord Social SDK)
```

---

## 2. Module Reference

### Core Libraries (`libs/`)

| Library | Key Headers / Files | Responsibility |
| --- | --- | --- |
| `iota_core` | `types.hpp`, `zip_archive.hpp`, `utf8_path.hpp`, `procedural_assets.hpp`, `update_checker.hpp` | Math/rect/blend/color codecs (ARGB & HSLA), `miniz` ZIP read/write, Windows/POSIX UTF-8 `std::filesystem::path` helpers, procedural `internalres:*` textures, async GitHub release checker (WinHTTP / libcurl) |
| `iota_model` | `scene.hpp`, `property.hpp`, `property_docs.hpp`, `measured_var.hpp`, `hierarchy_ops.hpp`, `command_stack.hpp` | Data model (`Project`, `Composition`, `Element`, `KeyframeTrack`), ordered `PropertyBag` with type tags & bounds, `ElementType` registry (`15` element types + `Composition`/`Root`), 100%-tested UI documentation catalog, 26 `MeasuredVar` mode definitions, hierarchy manipulation/pre-compose, snapshot `CommandStack` undo/redo |
| `iota_preset_io` | `preset_io.hpp`, `project_manager.hpp` | `.iota` / `.viz` / `.json` loaders and savers, cross-OS relative audio path resolution, starter templates, `loadBundledTemplateManifest()`, `ProjectLibrary` recent-project registry |
| `iota_dsp` | `audio_engine` bridge via `sample_providers.hpp`, `sound_keys.hpp`, `mvar_evaluator.hpp`, `filters.hpp`, `windows.hpp`, `a_weighting.hpp` | `Waveform`, `kissfft` Spectrum, and direct DFT `Spectrum2` analysis, 64-frame history rings, IEC A-weighting, AGC, peak/beat tracking, `SoundKeys` 3-band processor (`R1`–`R3`), `MVarEvaluator` |
| `iota_audio` | `audio_engine.hpp`, `audio_decoder.hpp` | `miniaudio` playback device, FFmpeg CLI / `AudioContext` PCM decoding, synthetic sine test tones, atomic clock queries |
| `iota_rhi` | `rhi.hpp`, `rhi.cpp` | Graphics API abstraction (`IRenderDevice`, `RenderTargetHandle`, `TextureHandle`, `ShaderHandle`, `VertexPosColUv`, `BlendMode`, float/RGBA readback) |
| `iota_rhi_gl45` | `gl45_device.hpp`, `gl_loader.cpp` | Desktop OpenGL 4.5 Core backend supporting `RGBA8`, `RGBA16F`, `R11G11B10F` bloom pyramid targets |
| `iota_rhi_webgl2` | `webgl2_device.hpp`, `webgl2_device.cpp` | Emscripten WebGL2 / GLES 3.0 backend with `EXT_color_buffer_float` HDR support and `adaptGlslToEs300()` shader translation |
| `iota_engine` | `scene_renderer.hpp`, `builtin_shaders.hpp`, `builtin_shader_library.hpp`, `particle_system.hpp`, `shake_eval.hpp`, `twitch_eval.hpp`, `font_atlas.hpp`, `layout.hpp` | Multi-composition scene composer, 6-mip Bloom + 4-mode Tonemap + FXAA, all visual/effect renderers, deterministic `ShakeEffect` & `TwitchEffect` evaluators, GPU particle emitter/curl solver, DirectWrite / FreeType+HarfBuzz / `stb_truetype` glyph atlas cache |
| `iota_export` | `video_exporter.hpp` | Fixed-timestep offscreen renderer streaming raw RGBA frames and mixed audio to FFmpeg (NVENC, VA-API, AMF, QSV, `libx264`/`libx265` + AAC) |
| `iota_discord` | `discord_presence.hpp` | Optional Discord Social SDK Rich Presence wrapper with graceful fallback when SDK is absent |
| `iota_mcp` | `mcp_server.hpp`, `tool_registry.hpp`, `studio_session.hpp`, `working_copy.hpp`, `live_bridge.hpp`, `png_encode.hpp` | Headless stdio MCP JSON-RPC server, safe draft working copies, Live Studio IPC (Named Pipe on Windows, Unix domain socket on Linux) |

### Applications, Assets & Website

- **`apps/studio/src/`**:
  - `main.cpp` & `editor_app.{hpp,cpp}`: Application lifecycle, docking layout, menu bar, preview viewport, transport/timeline controls, Inspector presets (`Bars`, `ShakeEffect`, `TwitchEffect`, HDR, SoundKeys).
  - Panels: `hierarchy_panel.{hpp,cpp}`, `inspector_panel.{hpp,cpp}`, `sound_keys_panel.{hpp,cpp}`, `shader_editor_panel.{hpp,cpp}`, `asset_browser_panel.{hpp,cpp}`, `docs_panel.{hpp,cpp}`, `project_manager_modal.{hpp,cpp}`, `update_modal.{hpp,cpp}`.
  - Platform layer: `platform_desktop.hpp` implemented by `platform_desktop.cpp` (Win32/Zenity/KDialog file dialogs, Win32/Fontconfig system UI fonts, Wayland `wl_surface.frame` vblank pacer, desktop bundled asset lookup) and `platform_web.cpp` (HTML `<input type="file">`, browser `AudioContext.decodeAudioData()`, drag-and-drop bridge, IndexedDB `/persist`, bundled font paths, async `fetch()` lazy template loading).
- **`apps/mcp/src/main.cpp`**: Entry point for standalone `iota_mcp`.
- **`assets/`**:
  - `assets/fonts/`: Bundled `NotoSans-Regular.ttf` and `NotoSansMono-Regular.ttf` preloaded into Emscripten's virtual FS.
  - `assets/templates/`: Data-driven `manifest.json` + cleaned `.iota` starter archives (`beyond_sdr.iota`, `blaze_halo.iota`), copied next to desktop binaries and served lazily on Web Studio under `/studio/templates/`.
- **`tests/`**: 13 `doctest` files covering DSP/SoundKeys, model/hierarchy/`PresetIO`, `PropertyDocs` completeness, particles, `ShakeEffect`, `TwitchEffect`, headless OpenGL 4.5 rendering (`test_engine_gl.cpp`), video export session, update checker, Discord presence, and MCP IPC.
- **`web/`**: Astro 5 + Tailwind CSS v4 documentation site, Release Download page, WebGL2 Palette Manager, and `/studio/` WebAssembly host (`web/src/pages/studio.astro`).

---

## 3. Frame Execution Pipeline

Every rendered frame (live viewport or deterministic offline video export) runs through `SceneRenderer::renderFrame(...)` (`libs/engine/src/scene_renderer.cpp`):

1. **Audio & DSP Stage:**
   - Pulls PCM window at `queryTime` (`AudioEngine::readPcmWindow`), executes up to 4 `AudioProvider` analyzers (`Waveform` / `Spectrum` / `Spectrum2`) + beat detection.
   - Evaluates active `SoundKeys` frequency boxes (`R1`, `R2`, `R3`) via `SoundKeysProcessor`.
   - Builds `iota::dsp::MVarEvalContext` (`dt`, `totalTimeSec`, `trackPositionSec`, `beat`, `soundKeys[0..2]`, etc.).
2. **Composition Dependency Graph (`computeCompositionOrder`):**
   - Evaluates referenced child compositions (`Composition 1+`) before `Composition 0` so `composition:N` texture references are always fresh.
3. **Per-Element Dispatch & Canvas-Below Optimization:**
   - Allocates `compTargets[i]` in `RGBA16F` when Composition 0 enables `hdrPipeline` (otherwise `RGBA8`).
   - Full-screen `Opaque` post-effects targeting `composition:0` (`ShakeEffect`, `TwitchEffect`) swap `compTargets[compIdx]` with `canvasSnapshotRt` in O(1) without extra blits, and fast-path bypass when completely inactive.
4. **HDR Post-Processing Stack:**
   - **Bloom:** Prefilter → 6-level downsample/upsample Jimenez/Karis pyramid in `R11G11B10F`/`RGBA16F`.
   - **Tonemap & Grade:** Filmic tonemapper (`ACES`, `AgX`, `PBRNeutral`, `Reinhard`, or `None`) + exposure, contrast, saturation, gamma, vignette.
   - **FXAA:** Optional final anti-aliasing pass into `finalRt`.

---

## 4. Contributor Recipes

### Recipe 1: Adding a New Built-in Effect or Visual Element

Follow the pattern established by `ShakeEffect` and `TwitchEffect`:

1. **Declare enum (`libs/model/include/iota/model/scene.hpp`):**
   - Add your enum value to `enum class ElementType`.
2. **Register defaults & serialization (`libs/model/src/scene.cpp`):**
   - Update `elementTypeFromString()`, `elementTypeToString()`, and `addableElementTypes()`.
   - Add a `createDefaultElement()` case organizing properties into sorted `groupTag` prefixes (`1_appearance`, `2_...`).
   - Handle asset drop/assignment in `assignAssetToElement()` if it accepts textures/compositions.
3. **Document 100% of properties (`libs/model/src/property_docs.cpp`):**
   - Add a `PropertyDoc` entry for every new key (or element-specific override in `kElementPropertyOverrides`), a `GroupDoc` for every new `groupTag`, and an `ElementDoc` in `buildElementDocs()`.
   - Verify with `iota_tests -tc="*PropertyDocs*"`.
4. **Add pure CPU evaluation + unit tests (if stateful/procedural):**
   - Create `libs/engine/include/iota/engine/<name>_eval.hpp` & `libs/engine/src/<name>_eval.cpp`, and add the `.cpp` to `libs/engine/CMakeLists.txt`.
   - Avoid wall-clock `std::chrono` inside frame math so exports remain reproducible.
5. **Add shader & renderer pass (`libs/engine`):**
   - Add your GLSL shader in `libs/engine/include/iota/engine/builtin_shaders.hpp` (using `#version 450 core`, no unsupported ES 3.00 qualifiers, and fixed-cap loops so WebGL2 works cleanly).
   - Compile, initialize, destroy, and invoke the shader inside `libs/engine/src/scene_renderer.cpp`. If it uses `Opaque` canvas-below FBO swapping on `composition:0`, refresh `rt = impl_->compTargets[compIdx];` immediately after rendering it. If it keeps frame-to-frame history, clear that state in `SceneRenderer::resetSimulation()`.
6. **Wire UI, MCP & Docs:**
   - `apps/studio/src/hierarchy_panel.cpp`: add to `drawCategorizedAddElementMenu()`.
   - `apps/studio/src/asset_browser_panel.cpp`: add to `canAssignVisual` / `canAssignMask` if applicable.
   - `apps/studio/src/editor_app.cpp`: optionally add Inspector quick-presets alongside `ShakeEffect` / `TwitchEffect`.
   - `libs/mcp/src/tool_registry.cpp`: add the type name to `layer_add`'s description.
   - `web/src/data/site.ts`: document it in `ELEMENTS`.
7. **Add tests (`tests/`):**
   - Add CPU logic + JSON round-trip unit tests in `tests/` (and register in `tests/CMakeLists.txt`).
   - Add a headless OpenGL rendering `SUBCASE` in `tests/test_engine_gl.cpp` and test under Mesa `llvmpipe`.

---

### Recipe 2: Adding a Built-in GLSL Shader Preset

Custom Shader presets live in `libs/engine/src/builtin_shader_library.cpp` and appear automatically inside the **Asset Browser → Shaders** tab.

When authoring a built-in fragment preset:
- Inputs: `in vec2 v_uv;`, `in vec4 v_color;`, `out vec4 iota_FragColor;` (or `fragColor`).
- Standard uniforms supplied by `renderCustomShaderElement()`:
  - `sampler2D u_texture` (bound to `TargetImage` or `composition:0`)
  - `float u_time` (playback/export time in seconds)
  - `vec2 u_resolution` (viewport width & height in px)
  - `float u_beat` (normalized `[0..1]` beat envelope)
  - `vec4 u_soundKeys` (`(R1, R2, R3, u_beat)`)
  - `float u_hdrGain`
- `adaptCustomGlslTo450()` upgrades snippets without `#version`, and `webgl2_device.cpp` translates to GLSL ES 3.00 on Web — keep loop bounds constant and avoid desktop-only extensions.

---

### Recipe 3: Adding a Bundled Starter Template

Bundled templates are data-driven via [assets/templates/manifest.json](assets/templates/manifest.json):

1. Build or export your `.iota` project in Studio.
2. Clean the archive before committing:
   - Remove personal local paths by clearing `_desktopExt.projectMeta.audioPath` and `audioAssets` inside `scene.json`.
   - Run **Remove Unused Assets** (in Project Manager → Current Project) so zero unreferenced files stay in the ZIP.
   - Ensure texture dimensions are reasonable for WebGL2 GPUs (`<= 2048px`) and assets are `GPL-3.0-or-later`-compatible.
3. Place `<template_id>.iota` in `assets/templates/` and add an entry to `assets/templates/manifest.json` (`id`, `title`, `description`, `file`, `width`, `height`, `fps`).
4. Desktop builds (`POST_BUILD` + `install()` + Inno Setup) and GitHub Pages (`pages.yml` → `/studio/templates/`) pick up `assets/templates/*` automatically, and `tests/test_model_preset_io.cpp` automatically validates every manifest entry on CI.

---

### Recipe 4: Adding a New MVar Signal Mode

1. Add the mode string to `allMeasureWhatModes()` in `libs/model/src/measured_var.cpp`.
2. Implement its signal evaluation in `libs/dsp/src/mvar_evaluator.cpp`.
3. Document it (Name, Summary, Param A, Param B) in `buildMVarModeDocs()` in `libs/model/src/property_docs.cpp` (`tests/test_property_docs.cpp` enforces count parity!).
4. Add it to `MVAR_MODES` in `web/src/data/site.ts`.

---

## 5. Testing Architecture (`tests/`)

| Test File | What It Verifies |
| --- | --- |
| `test_dsp.cpp` | FFT/DFT spectrum analysis, smoothing, AGC, A-weighting, beat detection, `SoundKeysProcessor`, `MVarEvaluator` |
| `test_particles.cpp` | Emitter shapes, forces, curl turbulence, sub-particles, deterministic seeding |
| `test_shake.cpp` / `test_twitch.cpp` | `ShakeEffect` & `TwitchEffect` evaluator math, determinism, modes, operator toggles, JSON serialization |
| `test_hierarchy.cpp` | Element reorder, nudge, duplicate ID rebinding, keyframe tracking, Pre-Compose |
| `test_model_preset_io.cpp` | Color codecs, procedural textures, ZIP round-trip, portable audio paths, `assets/templates/manifest.json` templates |
| `test_property_docs.cpp` | 100% coverage of every default element/composition property key, group tag, and all 26 MVar modes |
| `test_engine_gl.cpp` | Headless OpenGL 4.5 rendering: starter scene, Bloom/Tonemap/FXAA, SoundKeys, Particles, `ShakeEffect`, `TwitchEffect`, CustomShader |
| `test_video_export.cpp` | Encoder probing and fixed-timestep offline export session logic |
| `test_mcp.cpp` | Headless MCP tool calls, working-copy edits, validation errors (`IOTA_ENABLE_MCP=1`) |
| `test_update_checker.cpp` / `test_discord_presence.cpp` | SemVer comparison + release tag filtering; Discord presence throttling |

Plus CTest registers `iota_studio_smoke_test` (`iota_studio --smoke-test`), which initializes GLFW + GL 4.5 + Dear ImGui + `EditorApp`, loads bundled fonts/templates, and exits cleanly with zero errors.
