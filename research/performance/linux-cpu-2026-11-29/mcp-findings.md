# MCP Live Bridge Findings (Read-Only)

> **Provenance note:** Everything in this document came strictly from **non-mutating MCP diagnostic calls** (`studio_connect`, `studio_status`, `project_get_summary`, `layer_get_properties`, `resources/list`) against `/run/user/1000/iota_studio_mcp.sock`. OS-level CPU/PMU metrics are recorded separately in [runtime-process.md](runtime-process.md).

**Saved raw MCP JSON snapshots:**
- [mcp/s1-studio-status.json](mcp/s1-studio-status.json)
- [mcp/s2-studio-status.json](mcp/s2-studio-status.json)
- [mcp/s4-studio-status.json](mcp/s4-studio-status.json)
- [mcp/s1-project-summary.json](mcp/s1-project-summary.json)
- [mcp/s4-project-summary.json](mcp/s4-project-summary.json)
- [mcp/s1-comp0-el0-soundkeys.json](mcp/s1-comp0-el0-soundkeys.json)
- [mcp/s1-comp4-el0-ring9-bars.json](mcp/s1-comp4-el0-ring9-bars.json)
- [mcp/s1-comp4-el8-ring1-bars.json](mcp/s1-comp4-el8-ring1-bars.json)
- [mcp/s1-comp5-el0-softglow-particles.json](mcp/s1-comp5-el0-softglow-particles.json)
- [mcp/s1-comp5-el1-starburst-particles.json](mcp/s1-comp5-el1-starburst-particles.json)
- [mcp/s1-comp6-el0-twitch.json](mcp/s1-comp6-el0-twitch.json)
- [mcp/s1-comp7-el9-motionblur.json](mcp/s1-comp7-el9-motionblur.json)

---

## 1. Available Read-Only MCP Capabilities

Inspected via tool schemas and [libs/mcp/src/tool_registry.cpp](../../../libs/mcp/src/tool_registry.cpp):
- **`studio_status`**: Live session mode (`live_studio`), socket path, audio state (`audio_loaded`, `audio_playing`, `audio_time_sec`, `audio_duration_sec`, `audio_title`, `audio_path`), resolution (`preview_width` × `preview_height`), `target_fps`, `composition_count`, `local_asset_count`.
- **`project_get_summary`**: Full composition list, layer indices, runtime IDs, visibility, solo flags, `desktop_keyframe_tracks`, and `local_assets` with reference counts.
- **`layer_get_properties`**: All properties (`key`, `value`, `mvar_slots`, `children`, `type_tag`) for any composition (`element_index = -1` for HDR/bloom) or layer.
- **`docs_list_elements` / `docs_get_element_schema` / `docs_search` / `resources/list`**: Schema & documentation lookup.
- **Limitation observed:** `studio_status` and live bridge do **not** currently expose per-frame CPU/GPU timing (`RenderFrameStats::totalCpuMs`, `dspCpuMs`, `lastGpuFrameTimeMs`, `activeParticles`) over MCP — only headless `render_preview_frame` returns `RenderFrameStats` (which we did **not** call, to avoid touching live GL/audio/export state or launching headless GL work).

---

## 2. Live Session State During Scenario 1

- **Project:** `/home/vorlie/Documents/Iota Studio Projects/Beyond SDR/Beyond SDR.mcp.iota` (`8` compositions, `26` embedded local assets, `0` desktop keyframe tracks)
- **Viewport / Target FPS:** **`1920 × 1080`**, **`60 FPS`**
- **Audio Track:** Loaded & **Actively Playing** (`ANTHEM II - Lukrative, Night Grind, COSMIC, NOIXES, Noax, vowl., théos, SYNC & hyperforms.mp3`, `477.054 s` duration; sampled at `35.44 s` at `02:09:57` and `298.36 s` at `02:14:20`)

---

## 3. Active Project Scene Graph (`Beyond SDR.mcp.iota`)

### Composition Structure & Visibility

| Comp # | Name | Elements | Active Rendering Configuration |
|---:|---|---|---|
| **0** | `Final Output` | 13 | `SoundKeys` (visible) + **9 `AudioProvider` elements (ALL visible)** + `ShakeEffect` (hidden) + `Image` `"Static Scene Preview (No Shake)"` (visible, **soloed**) + `CustomShader` `"Post FX - Film Grain"` (hidden). Comp 0 HDR pipeline: `hdrPipeline = true` (`RGBA16F`), `bloomEnabled = true` (`measureBloomIntensity = SoundKeys1 1.25`), `tonemapMode = PBRNeutral`. |
| **1** | `Spectrum Glow & Logo` | 3 | `BlurEffect` (DualKawase blur) + 2 `Image`s (`Center Black Circle`, `Center Logo`) — all visible |
| **2** | `Spectrum & Logo (Scaled)` | 1 | `Image` (visible) |
| **3** | `Spectrum Mirror` | 1 | `MirrorEffect` (visible) |
| **4** | `Spectrum Rings (9-Color)` | 9 | **9 `Bars` rings** (`Ring 9`..`Ring 1`, all visible) feeding from Audio Providers 9..1! |
| **5** | `Particles & Photo BG` | 2 | `Soft Glow Particles` (**visible: `false`**), `Starburst Particles` (**visible: `false`**) |
| **6** | `Twitch` | 1 | `TwitchEffect` (`visible: true`, **however `amount = 0.0`!** `measureAmount = SoundKeys1 1.0`, `enableSlide = true`) |
| **7** | `Main Scene Composite` | 10 | `Image` (visible, **soloed**), 5 `CustomShader`s (all hidden), `Particles Overlay` (hidden), `Post FX - Shockwave` (hidden), `MirrorEffect` (hidden), `MotionBlurEffect` (visible, **soloed**, `blurSamples = 64`, `motionSource = Hybrid`, `TargetImage = composition:6`) |

> **Wait — why is `TID 11567` at `82.4%` CPU in Scenario 1 when BOTH `Particles` layers (`Comp 5`) and all 6 `CustomShader` layers are `visible: false`?**  
> Look at Composition 0 + Composition 4:

### Audio Analysis Configuration (9 Active `Spectrum2` Providers!)

All 9 `AudioProvider` elements in Composition 0 (`elem 1..9`) are **unconditionally executed every frame by `SceneRenderer::renderFrame()`**, regardless of solo flags elsewhere in the project, and they share identical spectral parameters **except for `audioDurationMs`**:

| Feed # | Element Name | Analysis Mode | `highQualityAudioCapture` | `sampleOutCount` | Hz Range / Scale | `audioDurationMs` | Samples @ 44.1 kHz |
|---:|---|---|---|---:|---|---:|---:|
| 1 | `Audio Feed 1 - White (Front)` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `210 ms` | `9,261` |
| 2 | `Audio Feed 2 - Ice Cyan` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `195 ms` | `8,599` |
| 3 | `Audio Feed 3 - Sky Blue` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `180 ms` | `7,938` |
| 4 | `Audio Feed 4 - Royal Blue` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `170 ms` | `7,497` |
| 5 | `Audio Feed 5 - Periwinkle` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `155 ms` | `6,835` |
| 6 | `Audio Feed 6 - Violet` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `145 ms` | `6,394` |
| 7 | `Audio Feed 7 - Lavender` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `135 ms` | `5,953` |
| 8 | `Audio Feed 8 - Magenta Pink` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `125 ms` | `5,512` |
| 9 | `Audio Feed 9 - Soft Pink (Back)` | `Spectrum2` (Goertzel) | `true` | `256` | `0.1–460 Hz`, lin `0.45`, shift `0.9` | `110 ms` | `4,851` |
| **Total / Frame** | **9 Providers** | — | — | **2,304 bars** | — | **1,425 ms** | **`62,840` samples** |

With `sampleOutCount = 256` per provider, this triggers **`62,840 × 256 = 16,087,040` Goertzel filterbank recurrences per rendered frame** (~**965 million/sec** at 60 FPS)!

### `SoundKeys` Configuration (`Comp 0, elem 0`)
- Attached to `audioProviderIndex = 1`, `useRawSpectrum = false`, `autoScaleCeiling = false`, `displayCeiling = 2000.0`.
- **Range 1 (R1) active (`enabled: true`):** `minFreq = 0.0042`, `maxFreq = 0.376`, `Average` mode, `Linear` falloff (`0.15s`), `attack = 15 ms`, driving `Comp 0` Bloom (`SoundKeys1 1.25`), `Comp 6` Twitch (`SoundKeys1 1.0`, `MeasurePos = SoundKeysShake1`), and `Comp 7` MotionBlur (`SoundKeys1 0.5`).
- Ranges 2 and 3 are currently disabled (`range2Enabled = false`, `range3Enabled = false`).

### `Bars` Rings Configuration (`Comp 4, elem 0 & 8` inspected)
- `Ring 9` (`audioProviderIndex = 9`) and `Ring 1` (`audioProviderIndex = 1`) both use:
  - `ShapePath = Circle`, `Segment1 = Line`, `Segment2 = None`, `blendMode = PreMulAlpha`
  - `curveInterpolation = CubicBSpline`, **`curveSubdivisions = 8`** → `256 × 8 = 2,048` curve points per ring!
  - `colorFrom == colorTo` (Ring 1: `#FFFFFFFF`, Ring 9: `#FF1EFF00`) — yet `renderSegment` still runs `std::fmod` + `ColorRgba::lerp` (`std::lround` × 4) per vertex.

### Hidden `Particles` Layers (`Comp 5, elem 0 & 1` — Disabled in S1/S2, Enabled in S3/S4)
Verified in S1 (`mcp/s1-project-summary.json`) as `visible: false`, then verified enabled (`visible: true`) in S4 (`mcp/s4-project-summary.json`, `mcp/s4-studio-status.json` at `audio_time_sec = 113.54 s`, `audio_playing = true`):
1. **`Soft Glow Particles` (`elem 0`):** `CountLimit = 2500`, `particlesPerSec = 80`, `GlowSphere` shader shape, `Box3D` emitter, `preRunSec = 1.0`, **`turbulenceOctaves = 3`**, `turbulenceAffectSize = 0.112` (`turbulenceAffectPos = 0.0`, `turbulenceAffectOpacity = 0.0` — note `curlNoise3D` with **3 octaves = 9× `gradientNoise3DDeriv`** STILL runs per particle per substep whenever ANY `turbulenceAffect*` is non-zero!).
2. **`Starburst Particles` (`elem 1`):** `CountLimit = 579`, `particlesPerSec = 80`, `Sprite` (`star6_spiky_glow.png`), `Box3D` emitter, `preRunSec = 3.0`, **`turbulenceOctaves = 3`**, `turbulenceAffectSize = 0.45`.

### Scenario 2 & Scenario 4 State Transitions Recorded via MCP
- **S2 (`mcp/s2-studio-status.json`, `02:22:06`):** `audio_playing = false`, `audio_time_sec = 0.0`, `requests_handled = 20`.
- **S4 (`mcp/s4-studio-status.json` & `mcp/s4-project-summary.json`, `02:28:24`):** `audio_playing = true`, `audio_time_sec = 113.54`, Comp 5 `elem 0` (`Soft Glow Particles`) & `elem 1` (`Starburst Particles`) both `visible = true`.
