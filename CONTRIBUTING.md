# Contributing to Iota Studio

Thanks for helping build **Iota Studio**! This guide covers local setup, testing, repository conventions, and checklists so your changes land smoothly on Windows, Linux, and WebAssembly.

Before making architectural changes or adding a new layer/effect, check [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the module map and step-by-step extension recipes.

---

## Ways to Contribute

- **Bug reports & reproductions:** Open an issue with your OS, GPU/driver (or browser + WebGL2 info), build preset or release version, and a minimal `.iota` / `.json` scene if applicable.
- **Audio-reactive elements & effects:** Extend the engine cleanly with deterministic CPU evaluators, GLSL shaders that work in both OpenGL 4.5 and WebGL2, Inspector presets, and unit + GL tests.
- **Built-in shaders & templates:** Contribute original GPL-3.0-compatible GLSL 450 shaders or lightweight `.iota` starter templates.
- **Platform, Web Studio & tooling:** Improve Wayland/X11/Win32 integration, Emscripten Web Studio UX, MCP tools, or packaging (`PKGBUILD`, Inno Setup, Linux AppImage).

---

## Development Setup & Build Presets

All CMake configure, build, and test presets live in [CMakePresets.json](CMakePresets.json). Third-party C++ dependencies (`nlohmann_json`, `glfw`, `glm`, `miniz`, `kissfft`, `doctest`, `imgui`, `ImGuiColorTextEdit`, `miniaudio`, `stb`) are fetched automatically at configure time via CMake `FetchContent`.

### Key CMake Options (`CMakeLists.txt`)

| Option | Default | Notes |
| --- | --- | --- |
| `IOTA_BUILD_TESTS` | `ON` | Builds `tests/iota_tests` (`doctest`) and registers CTest targets |
| `IOTA_BUILD_MCP` | `OFF` | Builds standalone `iota_mcp` server and Live Bridge IPC inside `iota_studio` |
| `IOTA_ENABLE_DISCORD_RPC` | `ON` | Enables Discord Rich Presence if the Discord Social SDK is placed under `third_party/discord_social_sdk` |
| `IOTA_ENABLE_VIDEO_EXPORT` | `ON` | Enables offline FFmpeg MP4 export in `iota_export` |

*(Under Emscripten, CMake automatically forces `IOTA_BUILD_TESTS`, `IOTA_BUILD_MCP`, `IOTA_ENABLE_DISCORD_RPC`, and `IOTA_ENABLE_VIDEO_EXPORT` to `OFF`.)*

### Quick Build Commands

**Linux (GCC + Ninja):**
```bash
cmake --preset linux-gcc-ninja-release-mcp   # or linux-gcc-ninja-release
cmake --build --preset linux-release-mcp --parallel
ctest --preset linux-release-mcp --output-on-failure
```

**Windows x64 (PowerShell + VS 2022 + Ninja):**
```powershell
.\build.ps1 -Preset release-mcp -Test
```

**WebAssembly (Emscripten `7.0.1`) + Website (`pnpm`):**
```bash
source ~/emsdk/emsdk_env.sh
cmake --preset wasm-emscripten-release
cmake --build --preset wasm-emscripten-release --target iota_studio

# Stage Wasm runtime & templates for local Astro dev/preview
mkdir -p web/public/studio/templates
cp build/wasm-release/apps/studio/iota_studio.{js,wasm,data} web/public/studio/
cp assets/templates/* web/public/studio/templates/

pnpm --dir web install --frozen-lockfile
pnpm --dir web run check && pnpm --dir web run build
```

> **Note:** Build outputs (`build/`, `web/dist/`, `web/public/studio/iota_studio.*`, `web/public/studio/templates/`) are gitignored — never commit generated binaries.

---

## Verification Checklist Before Opening a PR

1. **Run the CTest suite (`iota_tests` + `iota_studio_smoke_test`):**
   ```bash
   ctest --test-dir build/linux-release-mcp --output-on-failure
   ```
   Or target specific tests during iteration:
   ```bash
   ./build/linux-release-mcp/tests/iota_tests -tc="*Twitch*"
   ./build/linux-release-mcp/tests/iota_tests -tce="*OpenGL*,*GL*,*VideoExportSession*,*render_preview_frame*"
   ```
2. **Verify Linux CI Mesa software rendering parity** (when touching `libs/engine`, `libs/rhi*`, shaders, or `test_engine_gl.cpp`):
   ```bash
   xvfb-run -a -s "-screen 0 1280x720x24" \
     env LIBGL_ALWAYS_SOFTWARE=1 MESA_GL_VERSION_OVERRIDE=4.5 MESA_GLSL_VERSION_OVERRIDE=450 \
     ctest --test-dir build/linux-release-mcp --output-on-failure
   ```
   Exact pixel readbacks against `finalRenderTarget()` should account for no-op fast paths or software bilinear rounding rather than assuming hardware-identical LSBs.
3. **Verify WebAssembly compilation** whenever editing `libs/` or `apps/studio/`:
   ```bash
   cmake --build --preset wasm-emscripten-release --target iota_studio
   ```
4. **Verify website types & static build** whenever editing `web/`:
   ```bash
   pnpm --dir web run check && pnpm --dir web run build
   ```

---

## Coding Standards & Repo Invariants

- **C++20 & warnings:** Keep builds warning-clean under `-Wall -Wextra -Wpedantic` (GCC/Clang) and MSVC release flags. Include the `GPL-3.0-or-later` SPDX header on new `.hpp`/`.cpp` files.
- **Layer boundaries:** Keep core libraries (`libs/core`, `libs/model`, `libs/preset_io`, `libs/dsp`, `libs/audio`, `libs/rhi*`, `libs/engine`, `libs/export`, `libs/mcp`) completely free of Dear ImGui / GLFW / OS-dialog dependencies so headless CLI, MCP, tests, and WebAssembly share one codebase. Platform specifics in `apps/studio` belong behind `apps/studio/src/platform_desktop.hpp` (`platform_desktop.cpp` vs. `platform_web.cpp`).
- **100% `PropertyDocs` coverage (enforced in CI):** `tests/test_property_docs.cpp` asserts that **every** property key and `groupTag` on every addable `ElementType` and `Composition` has a matching `PropertyDoc`, `GroupDoc`, and `ElementDoc` in `libs/model/src/property_docs.cpp`, and that all `26` MVar modes in `allMeasureWhatModes()` are documented.
- **Dual OpenGL 4.5 + WebGL2 ES 3.00 shaders:** Built-in shaders in `libs/engine/include/iota/engine/builtin_shaders.hpp` and `libs/engine/src/builtin_shader_library.cpp` are written with `#version 450 core`, and `adaptGlslToEs300()` in `libs/rhi_webgl2/src/webgl2_device.cpp` converts `#version` to `#version 300 es` at runtime on Web. Avoid GLSL 450-only constructs (like layout qualifiers incompatible with ES 3.00, unbounded dynamic loop limits, or implicit `int`/`float` casts).
- **Determinism for video export:** Procedural generators and effects (`ShakeEffect`, `TwitchEffect`, `ParticleSystem`) must evaluate deterministically from seed + timeline state, and any frame-to-frame simulation caches inside `SceneRenderer::Impl` must be cleared inside `SceneRenderer::resetSimulation()`.
- **Preserve file line endings:** Several existing source files (`apps/studio/src/editor_app.{hpp,cpp}`, `libs/model/src/scene.{hpp,cpp}`, `libs/engine/src/scene_renderer.cpp`, `CMakeLists.txt`, `installer/iota_studio.iss`) use CRLF (`\r\n`) while newer files use LF (`\n`). Preserve the existing line endings of files you edit to avoid whole-file diffs.
- **Bundled template & asset hygiene:** Any `.iota` file placed under `assets/templates/` must strip private `audioPath`/`audioAssets` entries, remove unused local assets, use assets whose licenses are compatible with `GPL-3.0-or-later`, and stay within WebGL2 texture dimension limits (`<= 2048px` recommended).
- **Licensing:** Code and bundled assets must be compatible with **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** (see [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)).

---

## Commit Conventions & Release Versioning

- Prefer Conventional Commits: `feat(engine): ...`, `fix(studio): ...`, `docs: ...`, `test: ...`, `refactor(model): ...`, `release: vX.Y.Z (...)`.
- When bumping a release version (`X.Y.Z`), update all **5** locations in sync:
  1. `CMakeLists.txt` (`project(IotaStudio VERSION X.Y.Z LANGUAGES C CXX)`)
  2. `installer/iota_studio.iss` (`#define AppVersion "X.Y.Z"`)
  3. `packaging/arch/PKGBUILD` (`pkgver=X.Y.Z` and fallback `${base_ver:-X.Y.Z}`)
  4. `packaging/arch/.SRCINFO` (`pkgver = X.Y.Z`)
  5. `web/src/data/site.ts` (`fallbackVersion: 'X.Y.Z'`)
