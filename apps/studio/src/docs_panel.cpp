// Copyright (C) 2026 Vorlie
// This file is part of Iota Studio.
//
// Iota Studio is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// Iota Studio is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
//
// See the LICENSE file for the full license text.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "docs_panel.hpp"

#include "iota/model/measured_var.hpp"
#include "iota/model/property_docs.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace iota::studio {

namespace {

bool icontains(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) return true;
  if (haystack.size() < needle.size()) return false;
  for (size_t i = 0; i <= haystack.size() - needle.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
          std::tolower(static_cast<unsigned char>(needle[j]))) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

struct DocPropRow {
  std::string rawKey;
  std::string displayName;
  std::string summary;
  std::string usage;
  std::string unit;
  std::string rangeText;
  std::string groupTag;
  int order = 0;
  bool isChild = false;
  std::string parentDisplayName;
};

std::string formatSpecRange(const iota::model::ParsedTypeSpec& spec) {
  if (!spec.hasBounds) return {};
  char buf[64]{};
  std::snprintf(buf, sizeof(buf), "%.4g .. %.4g", spec.minVal, spec.maxVal);
  return buf;
}

void collectEntryDocsRecursive(iota::model::ElementType ownerType,
                               const std::string& rawKey,
                               const iota::model::PropertyEntry& entry,
                               const std::string& groupTag,
                               int baseOrder,
                               bool isChild,
                               const std::string& parentDisplay,
                               std::vector<DocPropRow>& out) {
  const auto spec = iota::model::parseTypeTag(entry.typeTag);
  if (spec.tag == iota::model::PropertyTypeTag::HiddenInt) {
    return;
  }
  const auto* doc = iota::model::findPropertyDoc(ownerType, rawKey);
  DocPropRow row;
  row.rawKey = rawKey;
  row.displayName = iota::model::formatPropertyDisplayName(ownerType, rawKey);
  if (isChild && !parentDisplay.empty()) {
    row.displayName = parentDisplay + " -> " + row.displayName;
  }
  row.summary = doc ? std::string(doc->summary) : std::string("Element property.");
  row.usage = doc ? std::string(doc->usage) : std::string{};
  row.unit = doc ? std::string(doc->unit) : std::string{};
  row.rangeText = formatSpecRange(spec);
  row.groupTag = groupTag;
  row.order = baseOrder;
  row.isChild = isChild;
  row.parentDisplayName = parentDisplay;
  out.push_back(std::move(row));

  const std::string thisParent = iota::model::formatPropertyDisplayName(ownerType, rawKey);
  for (const auto& ch : entry.children) {
    collectEntryDocsRecursive(ownerType, ch.key, ch.entry, groupTag, baseOrder, true, thisParent, out);
  }
}

std::vector<DocPropRow> buildElementPropertyCatalog(iota::model::ElementType type) {
  std::vector<DocPropRow> rows;
  iota::model::PropertyBag bag;
  if (type == iota::model::ElementType::Composition) {
    bag = iota::model::createDefaultComposition(0).props;
  } else {
    bag = iota::model::createDefaultElement(type).props;
  }
  for (const auto& item : bag.items()) {
    const std::string g = item.entry.groupTag.empty() ? "misc" : item.entry.groupTag;
    collectEntryDocsRecursive(type, item.key, item.entry, g, item.entry.order, false, {}, rows);
  }
  return rows;
}

void drawQuickStartPage() {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Iota Studio Quick Start & Workflow");
  ImGui::Separator();
  ImGui::TextWrapped(
      "Iota Studio is a hardware-accelerated OpenGL 4.5 motion graphics and audio-reactive visual synthesizer "
      "for building multi-layer compositions, keyframed animations, custom GLSL shaders, and deterministic MP4 exports.");
  ImGui::Spacing();

  if (ImGui::CollapsingHeader("1. Compositions, Layer Order & Opacity", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Composition 0 (Final Composition) produces the main frame, supporting 16-bit HDR (RGBA16F), 6-mip Physical Bloom, and Filmic/ACES Tonemapping.");
    ImGui::Bullet();
    ImGui::TextWrapped("Secondary compositions (Composition 1, 2, ...) render offscreen first and are sampled by Image, Blur, Motion Blur, Mirror, Camera Shake, Custom Shader, or Particle LayerMask layers via 'composition:1', 'composition:2', etc. Use Start Offset & Duration to shift sub-comp local time.");
    ImGui::Bullet();
    ImGui::TextWrapped("Layers execute top-to-bottom: layers lower in the Hierarchy draw later (in front). Effects using 'composition:0' read everything rendered earlier in the same composition.");
    ImGui::Bullet();
    ImGui::TextWrapped("Universal Layer Opacity (0.0..1.0) is available on all visual and effect layers, stacks with Timeline Fade In / Fade Out, supports keyframes, and skips drawing automatically at 0.0.");
  }

  if (ImGui::CollapsingHeader("2. Timeline, Keyframes & Graph Editor", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Click any Stopwatch icon in the Inspector to arm keyframing on a property (turns cyan). Editing an armed field auto-keys at the playhead and preserves easing; click 'Sep' on Position or Scale for independent X/Y curves.");
    ImGui::Bullet();
    ImGui::TextWrapped("In Audio & Timeline, expand '>' on any layer to reveal Transform controls and custom animated properties ('+ Property...'), drag clip trims/fades, Alt+Drag to slip or time-stretch keys, right-click for unified layer/key menus, or switch to Graph mode for Value & Speed curves.");
  }

  if (ImGui::CollapsingHeader("3. Audio Reactivity & Sound Keys", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Audio Provider computes frequency spectrum bars (Spectrum2 DFT or Spectrum FFT), waveforms, and normalized Beat envelopes. Frame-rate-independent smoothing makes previews match 60 FPS and 144 FPS identically.");
    ImGui::Bullet();
    ImGui::TextWrapped("Response Speed / Smooth & Envelope Speed polarity: HIGHER values always respond faster and snappier; LOWER values smooth motion more slowly.");
    ImGui::Bullet();
    ImGui::TextWrapped("Sound Keys lets you paint up to 3 frequency/amplitude boxes (R1, R2, R3) and bind them into any MVar property (Scale, Position, Shake Amplitude, Bloom Strength, etc.) or GLSL uniform u_soundKeys.");
  }

  if (ImGui::CollapsingHeader("4. Media, Vector Shapes, Shaders & Masks", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Add Video layers (hardware/libav decode with seekable timeline scrub, playback speed, and looping), procedural Shape layers, and non-destructive Track/Alpha Layer Masks.");
    ImGui::Bullet();
    ImGui::TextWrapped("Browse the 21 Built-in Shaders in the Asset Browser (including Audio-Reactive generators, Aurora Borealis, Water Droplets, and two-pass S_Blur & S_Glow), edit live GLSL in the Shader Editor, and tweak every @param slider directly in the Inspector.");
  }

  if (ImGui::CollapsingHeader("5. Inspector Tips, Performance, MCP & Export", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Hover any option name in the Inspector to view its full explanation, practical tips, numeric range, and internal JSON key. Ctrl+Click any slider to type an exact value, or toggle Precise Inputs.");
    ImGui::Bullet();
    ImGui::TextWrapped("Press F3 anytime to toggle the real-time Performance Overlay (FPS, frame time breakdown, draw calls, memory).");
    ImGui::Bullet();
    ImGui::TextWrapped("Enable the Live MCP Bridge from the MCP menu to inspect or edit compositions, layers, keyframes, and shaders programmatically from compatible AI assistants.");
    ImGui::Bullet();
    ImGui::TextWrapped("Video Export supports H.264 / H.265 / ProRes MP4/MOV with hardware encoders (NVENC, VAAPI, AMF, Quick Sync, VideoToolbox) and automatic CPU libx264/libx265 fallback. Uncompressed PCM WAV audio works without external codecs.");
    ImGui::Bullet();
    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f),
                       "Backup Warning: Saving over an external legacy mobile .viz preset in Iota Studio updates its schema and makes that overwritten file incompatible with the legacy mobile player.");
  }
}

void drawTimelineAndKeyframesPage() {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Timeline, Keyframes & Graph Editor");
  ImGui::Separator();
  ImGui::TextWrapped(
      "Iota Studio uses an After Effects / Premiere Pro style keyframe workflow across both the Inspector "
      "and the Audio & Timeline panel, supporting Dope Sheet multi-key editing and a dual Value/Speed Graph Editor.");
  ImGui::Spacing();

  if (ImGui::CollapsingHeader("1. Stopwatch, Live Values & Separate Dimensions", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Arming Keyframes: Click the circular Stopwatch button next to any animatable property (Transform, Opacity, Blur, Glow, Shader @param, etc.) to enable animation and set the first keyframe at the playhead.");
    ImGui::Bullet();
    ImGui::TextWrapped("Live Evaluated Cyan Fields: Armed property controls display live evaluated values in cyan and automatically update or insert a keyframe when edited—preserving existing keyframe easing when adjusting an existing key.");
    ImGui::Bullet();
    ImGui::TextWrapped("Navigator (<  ◆  >): Jump to previous/next keyframe or toggle a keyframe cleanly at the exact playhead time.");
    ImGui::Bullet();
    ImGui::TextWrapped("Separate Dimensions: Click 'Sep' on Position or Scale to split into independent X and Y keyframe tracks (e.g. 'position.x', 'position.y'). Click 'Join' to merge back.");
  }

  if (ImGui::CollapsingHeader("2. Timeline Layers, Clips & Right-Click Menu", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Layer Twirl-Down ('>'): Every layer has an expandable Transform block with inline scrubbers, active animated tracks, and a '+ Property...' picker to expose any property or @param directly in the Timeline.");
    ImGui::Bullet();
    ImGui::TextWrapped("Unified Context Menu: Right-click either the layer header or its timeline clip bar for Rename (F2), Solo/Mute/Lock, Duplicate, Split Layer at Playhead (Ctrl+Shift+D), Trim/Align In/Out, Pre-Compose, and Keyframe actions.");
    ImGui::Bullet();
    ImGui::TextWrapped("Clip Trimming, Slipping & Ordering: Drag left/right clip edges to set In/Out points, drag top-corner fade handles for Fade In/Out, Alt+Drag the clip body to slip timing + keyframes together, and drag layer headers vertically to reorder.");
    ImGui::Bullet();
    ImGui::TextWrapped("Timecode & Snapping: Switch time ruler units between SMPTE (HH:MM:SS:FF), Seconds, and Frames, and toggle Snap to snap edits cleanly onto frame ticks, playhead, or neighboring keyframes.");
    ImGui::Bullet();
    ImGui::TextWrapped("Sub-Composition Local Time: Selecting a secondary composition's layer shows its local time offset via 'startOffsetSec' and 'durationSec', keeping sub-comp animations synced inside Composition 0.");
  }

  if (ImGui::CollapsingHeader("3. Multi-Key Selection & Dope Sheet Editing", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Marquee & Multi-Select: Drag an empty area in the keyframe area to box-select keys across tracks, or Ctrl+Click individual keys to toggle selection. Collapsed layer header summary diamonds let you drag/edit grouped times at once.");
    ImGui::Bullet();
    ImGui::TextWrapped("Time-Stretch Selection: Hold Alt while dragging the first or last keyframe of a multi-key selection to proportionally scale the timing of all selected keyframes.");
    ImGui::Bullet();
    ImGui::TextWrapped("Easing Icons: Linear (diamond), Easy Ease (hourglass), Ease In (half-right diamond), Ease Out (half-left diamond), Hold / Step (square), and Custom Bezier/Continuous (circle).");
  }

  if (ImGui::CollapsingHeader("4. Value & Speed Graph Editor", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("Graph Mode Toggle: Click 'Graph' in the Timeline toolbar to switch between Dope Sheet and the timeline-aligned Curve Graph Editor.");
    ImGui::Bullet();
    ImGui::TextWrapped("Value Graph vs. Speed Graph: Value mode plots exact numeric values (Y) over time (X) with draggable cubic Bezier handles; Speed mode plots rate-of-change (units/sec) with horizontal influence handles and vertical speed drag.");
    ImGui::Bullet();
    ImGui::TextWrapped("Tangent Modes & Modifiers: Supports Auto (C1 smooth), Continuous (locked slope, independent handle lengths), and Broken (corner/independent handles). Alt+Drag any tangent handle to break it; Shift+Drag to lock horizontal or vertical axis movement; Alt+Wheel to zoom the Y-axis.");
    ImGui::Bullet();
    ImGui::TextWrapped("%s", "Numeric Velocity & Easy Ease: Press Ctrl+Shift+K (or right-click keys -> Keyframe Velocity...) to type exact Incoming/Outgoing Speed and Influence % (0.01..100%). Use F9 (Easy Ease), Shift+F9 (Ease In), and Ctrl+Shift+F9 (Ease Out).");
  }
}

void drawElementReferencePage(iota::model::ElementType type) {
  const auto& edoc = iota::model::getElementDoc(type);
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f),
                     "%.*s",
                     static_cast<int>(edoc.displayName.size()),
                     edoc.displayName.data());
  ImGui::SameLine();
  ImGui::TextDisabled("[%.*s]",
                      static_cast<int>(edoc.category.size()),
                      edoc.category.data());
  ImGui::Separator();

  ImGui::TextWrapped("%.*s", static_cast<int>(edoc.overview.size()), edoc.overview.data());
  if (!edoc.tips.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.55f, 0.92f, 0.65f, 1.0f),
                       "Tip: %.*s",
                       static_cast<int>(edoc.tips.size()),
                       edoc.tips.data());
  }
  ImGui::Spacing();

  auto rows = buildElementPropertyCatalog(type);
  std::map<std::string, std::vector<DocPropRow>> byGroup;
  for (auto& r : rows) {
    byGroup[r.groupTag].push_back(std::move(r));
  }

  for (auto& [tag, vec] : byGroup) {
    std::stable_sort(vec.begin(), vec.end(), [](const DocPropRow& a, const DocPropRow& b) {
      if (a.order != b.order) return a.order < b.order;
      return !a.isChild && b.isChild;
    });
    const std::string gname = iota::model::formatGroupDisplayName(tag);
    if (ImGui::CollapsingHeader((gname + "##docgrp_" + tag).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
      if (const auto* gdoc = iota::model::findGroupDoc(tag); gdoc && !gdoc->summary.empty()) {
        ImGui::TextDisabled("%.*s", static_cast<int>(gdoc->summary.size()), gdoc->summary.data());
      }
      const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                     ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
      if (ImGui::BeginTable(("##doc_tbl_" + tag).c_str(), 3, tflags)) {
        ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthStretch, 0.28f);
        ImGui::TableSetupColumn("Key / Unit", ImGuiTableColumnFlags_WidthStretch, 0.22f);
        ImGui::TableSetupColumn("Description & Use", ImGuiTableColumnFlags_WidthStretch, 0.50f);
        ImGui::TableHeadersRow();

        for (const auto& r : vec) {
          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          ImGui::TextWrapped("%s", r.displayName.c_str());

          ImGui::TableSetColumnIndex(1);
          ImGui::TextDisabled("%s", r.rawKey.c_str());
          if (!r.unit.empty() || !r.rangeText.empty()) {
            std::string meta;
            if (!r.unit.empty()) meta += "[" + r.unit + "] ";
            if (!r.rangeText.empty()) meta += r.rangeText;
            ImGui::TextDisabled("%s", meta.c_str());
          }

          ImGui::TableSetColumnIndex(2);
          ImGui::TextWrapped("%s", r.summary.c_str());
          if (!r.usage.empty()) {
            ImGui::TextColored(ImVec4(0.70f, 0.85f, 1.0f, 1.0f), "%s", r.usage.c_str());
          }
        }
        ImGui::EndTable();
      }
    }
  }
}

void drawAudioReactivityPage() {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Audio Reactivity: MVar Drivers & Sound Keys");
  ImGui::Separator();
  ImGui::TextWrapped(
      "MVar (Measured Variable) properties let you stack one or more audio, time, or shake signals onto "
      "positions, scales, rotations, blur radius, bloom intensity, shake amplitude, or particle emission.");
  ImGui::Spacing();

  const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                 ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
  if (ImGui::BeginTable("##mvar_docs_tbl", 4, tflags)) {
    ImGui::TableSetupColumn("Mode", ImGuiTableColumnFlags_WidthStretch, 0.24f);
    ImGui::TableSetupColumn("Signal Behavior", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("Scale A / X", ImGuiTableColumnFlags_WidthStretch, 0.17f);
    ImGui::TableSetupColumn("Param B / Y", ImGuiTableColumnFlags_WidthStretch, 0.17f);
    ImGui::TableHeadersRow();

    for (const auto& m : iota::model::allMVarModeDocs()) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextWrapped("%.*s", static_cast<int>(m.displayName.size()), m.displayName.data());
      ImGui::TextDisabled("%.*s", static_cast<int>(m.mode.size()), m.mode.data());

      ImGui::TableSetColumnIndex(1);
      ImGui::TextWrapped("%.*s", static_cast<int>(m.summary.size()), m.summary.data());

      ImGui::TableSetColumnIndex(2);
      ImGui::TextWrapped("%.*s", static_cast<int>(m.paramA.size()), m.paramA.data());

      ImGui::TableSetColumnIndex(3);
      ImGui::TextWrapped("%.*s", static_cast<int>(m.paramB.size()), m.paramB.data());
    }
    ImGui::EndTable();
  }
}

void drawTokensAndUrisPage(DocsPanelActions& actions) {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Dynamic Text Tokens & Resource URIs");
  ImGui::Separator();

  ImGui::TextUnformatted("Text Tokens (click Copy to paste into Text / StatText layers):");
  const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                 ImGuiTableFlags_SizingStretchProp;
  if (ImGui::BeginTable("##tokens_tbl", 3, tflags)) {
    ImGui::TableSetupColumn("Token", ImGuiTableColumnFlags_WidthStretch, 0.28f);
    ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 64.0f);
    ImGui::TableHeadersRow();

    int rowId = 0;
    for (const auto& tk : iota::model::allTextTokenDocs()) {
      ImGui::PushID(rowId++);
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(tk.token.data(), tk.token.data() + tk.token.size());
      ImGui::TableSetColumnIndex(1);
      ImGui::TextWrapped("%.*s", static_cast<int>(tk.summary.size()), tk.summary.data());
      ImGui::TableSetColumnIndex(2);
      if (ImGui::SmallButton("Copy")) {
        std::string clip(tk.token);
        ImGui::SetClipboardText(clip.c_str());
        actions.copiedSnippet = clip;
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }

  ImGui::Spacing();
  ImGui::TextUnformatted("Resource URIs (for Target Image / Custom Image / Emitter Layer / Font):");
  if (ImGui::BeginTable("##uris_tbl", 2, tflags)) {
    ImGui::TableSetupColumn("URI Pattern", ImGuiTableColumnFlags_WidthStretch, 0.30f);
    ImGui::TableSetupColumn("Meaning", ImGuiTableColumnFlags_WidthStretch, 0.70f);
    ImGui::TableHeadersRow();

    struct UriRow { const char* uri; const char* desc; };
    static constexpr UriRow kUris[] = {
        {"composition:0", "Samples everything rendered beneath the current layer inside the same composition (adjustment layer capture)."},
        {"composition:1", "Samples the offscreen render target produced by Composition 1 (use composition:2, composition:3, etc. for other comps)."},
        {"local:<filename>", "References an image, GLSL shader (.glsl/.frag/.vert), video clip, audio track, or font embedded inside the .iota archive."},
        {"internalres:white / black / transparent", "Built-in solid 1x1 procedural textures."},
        {"internalres:vignette80 / rainbow128", "Built-in radial vignette mask and smooth 128-step horizontal rainbow ramp."},
        {"internalres:particle_blur01 / particle_circle_blur4 / lens_flare", "Built-in soft particle glow discs and procedural lens flare textures."},
        {"internalres:placeholderart5", "Default procedurally generated album cover placeholder texture."},
    };
    for (const auto& u : kUris) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextWrapped("%s", u.uri);
      ImGui::TableSetColumnIndex(1);
      ImGui::TextWrapped("%s", u.desc);
    }
    ImGui::EndTable();
  }
}

void drawCustomShadersPage(DocsPanelActions& actions) {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Custom Shaders (GLSL 450 Core)");
  ImGui::Separator();
  ImGui::TextWrapped(
      "CustomShader layers render a quad sampling Target Image as u_texture. If you omit '#version', Iota Studio "
      "automatically prepends '#version 450 core', out vec4 iota_FragColor, in vec2 v_uv, and translates legacy GLSL "
      "tokens (texture2D -> texture, gl_FragColor -> iota_FragColor). Built-in shaders in the Asset Browser all use "
      "@param annotations so every control can be tweaked in the Inspector and keyframed on the Timeline.");
  ImGui::Spacing();

  ImGui::TextUnformatted("Built-in Shader Uniforms & Varyings:");
  const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                 ImGuiTableFlags_SizingStretchProp;
  if (ImGui::BeginTable("##shader_uni_tbl", 2, tflags)) {
    ImGui::TableSetupColumn("Shader Variable", ImGuiTableColumnFlags_WidthStretch, 0.34f);
    ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 0.66f);
    ImGui::TableHeadersRow();
    struct UniformRow { const char* name; const char* desc; };
    static constexpr UniformRow kUniforms[] = {
        {"uniform sampler2D u_texture;", "Input texture sampled from Target Image (e.g. composition:1 or composition:0)."},
        {"uniform float u_time;", "Elapsed timeline time in seconds."},
        {"uniform vec2 u_resolution;", "Output canvas resolution in pixels (width, height)."},
        {"uniform float u_beat;", "Normalized global beat value (0.0 .. 1.0) from Audio Provider 1."},
        {"uniform vec4 u_soundKeys;", "(SoundKeys R1, R2, R3, global beat) ready for multi-band shader reactivity."},
        {"uniform float u_hdrGain;", "Evaluated HDR intensity multiplier (greater than 1.0 drives Bloom highlights)."},
        {"uniform float u_opacity;", "Combined Layer Opacity and Timeline Fade In/Out factor (0.0 .. 1.0)."},
        {"uniform mat4 u_projView;", "Orthographic transform matrix used by the vertex stage."},
        {"in vec2 v_uv; in vec4 v_color;", "Interpolated UV coordinates (0..1) and premultiplied vertex color tint."},
    };
    for (const auto& u : kUniforms) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(u.name);
      ImGui::TableSetColumnIndex(1);
      ImGui::TextWrapped("%s", u.desc);
    }
    ImGui::EndTable();
  }

  ImGui::Spacing();
  ImGui::TextColored(ImVec4(0.65f, 0.92f, 0.78f, 1.0f), "@param UI Parameter Annotations (Inspector & Keyframes)");
  ImGui::TextWrapped(
      "Add '// @param' comment lines immediately above matching uniform declarations to expose live controls in "
      "the Inspector (Shader Parameters) and keyframeable tracks in Audio & Timeline:");
  if (ImGui::BeginTable("##shader_param_syntax_tbl", 3, tflags)) {
    ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 0.14f);
    ImGui::TableSetupColumn("Annotation Syntax", ImGuiTableColumnFlags_WidthStretch, 0.46f);
    ImGui::TableSetupColumn("GLSL Uniform & UI Widget", ImGuiTableColumnFlags_WidthStretch, 0.40f);
    ImGui::TableHeadersRow();
    struct ParamDocRow { const char* kind; const char* syntax; const char* note; };
    static constexpr ParamDocRow kParamRows[] = {
        {"float", "// @param u_amt float 0.5 0.0 2.0 \"Amount\"", "uniform float u_amt; -> keyframeable slider"},
        {"vec2", "// @param u_off vec2 0.0 0.0 -1.0 1.0 \"Offset\"", "uniform vec2 u_off; -> dual-axis X/Y drag"},
        {"color", "// @param u_tint color 1.0 0.4 0.2 1.0 \"Tint\"\n// or #RRGGBB / #RRGGBBAA", "uniform vec4 u_tint; -> RGBA picker (use u_tint.rgb)"},
        {"int", "// @param u_taps int 4 1 8 \"Layers\"", "uniform int u_taps; -> keyframeable integer slider"},
        {"bool", "// @param u_gate bool true \"Color Gate\"", "uniform bool u_gate; -> Inspector checkbox"},
    };
    for (const auto& pr : kParamRows) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextUnformatted(pr.kind);
      ImGui::TableSetColumnIndex(1);
      ImGui::TextWrapped("%s", pr.syntax);
      ImGui::TableSetColumnIndex(2);
      ImGui::TextWrapped("%s", pr.note);
    }
    ImGui::EndTable();
  }

  ImGui::Spacing();
  if (ImGui::CollapsingHeader("Built-in Shader Library & Two-Pass S_Blur / S_Glow Setup", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::Bullet();
    ImGui::TextWrapped("All 21 built-in shaders in the Asset Browser (Audio-Reactive, Procedural & Fluid, Cinematic & Lens, Geometric & Sci-Fi, Retro & Artistic) expose full @param controls in the Inspector.");
    ImGui::Bullet();
    ImGui::TextWrapped("Two-Pass S_Blur (S_BlurH + S_BlurV): Put S_Blur Pass 1 (Horizontal) inside a helper precomp (TargetImage = composition:0 or source comp, Blend = Alpha). In your main comp, add S_Blur Pass 2 (Vertical) targeting that precomp; keyframe 'u_blurRadius' or 'u_blurOpacity' smoothly to fade blur in or out.");
    ImGui::Bullet();
    ImGui::TextWrapped("Two-Pass S_Glow (S_GlowH + S_GlowV): Put S_Glow Pass 1 (Horizontal) in a glow precomp (TargetImage = source comp, Blend = Alpha). Put S_Glow Pass 2 (Vertical) in your main comp targeting that glow precomp with Blend Mode = Add (or Screen).");
    ImGui::Bullet();
    ImGui::TextWrapped("Single-Pass Post-FX & Generators: Water Droplets, Aurora Borealis, Halation & Streaks, Optical Lens, CRT & VHS, Fluid Gradient (OKLab), etc. work as single layers and react automatically to Audio/Beat and @param keyframes.");
  }

  ImGui::Spacing();
  static constexpr const char* kStarterFragment =
      "// @param u_tint color #FF66AA \"Beat Tint\"\n"
      "// @param u_beatBoost float 0.35 0.0 2.0 \"Beat Boost\"\n"
      "uniform sampler2D u_texture;\n"
      "uniform float u_time;\n"
      "uniform float u_beat;\n"
      "uniform vec4 u_soundKeys;\n"
      "uniform vec4 u_tint;\n"
      "uniform float u_beatBoost;\n\n"
      "void main() {\n"
      "  float pulse = 0.015 * u_soundKeys.x;\n"
      "  vec2 uv = clamp((v_uv - 0.5) * (1.0 - pulse) + 0.5, 0.001, 0.999);\n"
      "  vec4 col = texture(u_texture, uv);\n"
      "  col.rgb *= mix(vec3(1.0), u_tint.rgb, 0.35 * u_beat);\n"
      "  col.rgb *= 1.0 + u_beatBoost * u_beat;\n"
      "  iota_FragColor = col * v_color;\n"
      "}\n";

  if (ImGui::Button("Copy Starter @param Fragment Shader")) {
    ImGui::SetClipboardText(kStarterFragment);
    actions.copiedSnippet = "Starter @param GLSL Fragment Shader";
  }
  ImGui::Spacing();
  if (ImGui::BeginChild("##shader_sample", ImVec2(0.0f, 210.0f), ImGuiChildFlags_Borders)) {
    ImGui::TextUnformatted(kStarterFragment);
  }
  ImGui::EndChild();
}

void drawShortcutsPage() {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Studio Keyboard & Mouse Shortcuts");
  ImGui::Separator();

  const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                 ImGuiTableFlags_SizingStretchProp;
  struct ShortcutRow { const char* keys; const char* action; };
  auto drawGroup = [&](const char* title, const char* id, const ShortcutRow* rows, size_t count) {
    if (ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen)) {
      if (ImGui::BeginTable(id, 2, tflags)) {
        ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthStretch, 0.36f);
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 0.64f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < count; ++i) {
          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          ImGui::TextUnformatted(rows[i].keys);
          ImGui::TableSetColumnIndex(1);
          ImGui::TextWrapped("%s", rows[i].action);
        }
        ImGui::EndTable();
      }
      ImGui::Spacing();
    }
  };

  static constexpr ShortcutRow kFileView[] = {
      {"F1", "Toggle Built-in Documentation panel"},
      {"F3", "Toggle real-time Performance Overlay (FPS, timings, draw calls, memory)"},
      {"Ctrl + N", "Open Project Manager modal"},
      {"Ctrl + O", "Open Project / Preset (.iota / .viz / .json)"},
      {"Ctrl + S", "Save current project (or apply active Shader Editor edits)"},
      {"Ctrl + Shift + S", "Save Project As (.iota)"},
      {"Ctrl + Z", "Undo last edit"},
      {"Ctrl + Y / Ctrl + Shift + Z", "Redo undone edit"},
      {"Ctrl + Click (Slider)", "Type an exact numeric value directly into any slider"},
  };
  drawGroup("File, Edit & View", "##sc_file", kFileView, sizeof(kFileView) / sizeof(kFileView[0]));

  static constexpr ShortcutRow kTransport[] = {
      {"Space", "Play / Pause audio playback"},
      {"Left / Right  or  PageUp / PageDown", "Step backward / forward by 1 frame (+Shift: 10 frames)"},
      {"J / K", "Jump playhead to Previous / Next keyframe across layers"},
      {"Ctrl + Wheel (Timeline)", "Zoom Timeline horizontally around cursor"},
      {"Alt + Wheel (Graph Editor)", "Zoom Graph Editor Y-axis"},
  };
  drawGroup("Playback, Navigation & Zoom", "##sc_nav", kTransport, sizeof(kTransport) / sizeof(kTransport[0]));

  static constexpr ShortcutRow kLayers[] = {
      {"Ctrl + C / Ctrl + X / Ctrl + V", "Copy / Cut / Paste selected keyframes (or selected layers/comp)"},
      {"Ctrl + D", "Duplicate selected layers or composition"},
      {"Ctrl + Shift + D", "Split selected layer(s) at the current playhead time"},
      {"Delete / Backspace", "Delete selected keyframes (or selected layers/secondary comp)"},
      {"Ctrl + A (Hierarchy)", "Select all layers in active composition"},
      {"Ctrl + Up / Down", "Move selected layers up or down one slot"},
      {"Ctrl + Shift + Up / Down", "Send selected layers to top or bottom of composition"},
      {"F2 / Double-Click", "Rename selected layer or composition inline"},
      {"P / S / R / T", "Reveal Position / Scale / Rotation / Opacity track in Timeline"},
      {"U", "Toggle reveal of all animated properties on selected layers"},
      {"[ / ]", "Move layer In-Point or Out-Point to current playhead"},
      {"Alt + [ / Alt + ]", "Trim layer In-Point or Out-Point to current playhead"},
      {"Alt + Drag (Clip Bar)", "Slip layer In/Out window & keyframes together without changing duration"},
  };
  drawGroup("Layers & Timeline Editing", "##sc_layers", kLayers, sizeof(kLayers) / sizeof(kLayers[0]));

  static constexpr ShortcutRow kKeys[] = {
      {"F9", "Apply Easy Ease (smooth In/Out) to selected keyframes"},
      {"Shift + F9", "Apply Easy Ease In to selected keyframes"},
      {"Ctrl + Shift + F9", "Apply Easy Ease Out to selected keyframes"},
      {"Ctrl + Shift + K", "Open numeric Keyframe Velocity dialog (Speed & Influence %)"},
      {"Alt + Drag (End Key)", "Proportionally time-stretch a multi-key selection"},
      {"Alt + Drag (Graph Handle)", "Break Bezier tangent handles independently"},
      {"Shift + Drag (Graph Key/Handle)", "Lock movement to Time (X) or Value/Speed (Y) axis"},
  };
  drawGroup("Keyframes & Graph Editor", "##sc_keys", kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

void drawSearchResultsPage(std::string_view query, DocsPanelState& state, DocsPanelActions& actions) {
  ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f),
                     "Search Results for \"%.*s\"",
                     static_cast<int>(query.size()),
                     query.data());
  ImGui::Separator();

  int hitCount = 0;

  // Matching Guide Topics
  struct GuideHitEntry {
    DocsTopic topic;
    const char* title;
    const char* keywords;
  };
  static constexpr GuideHitEntry kGuides[] = {
      {DocsTopic::QuickStart, "Quick Start & Workflow",
       "workflow composition opacity hdr bloom mcp performance overlay f3 export nvenc vaapi video shapes masks"},
      {DocsTopic::TimelineAndKeyframes, "Timeline, Keyframes & Graph Editor",
       "timeline keyframe stopwatch auto-key separate dimensions split ctrl+shift+d slip time-stretch marquee "
       "graph editor value speed bezier tangent broken continuous easy ease f9 velocity ctrl+shift+k smpte snap"},
      {DocsTopic::AudioReactivity, "Audio Reactivity (MVar & Sound Keys)",
       "mvar soundkeys spectrum fft dft beat response speed smooth"},
      {DocsTopic::TextTokensAndUris, "Text Tokens & URIs",
       "tokens composition:0 composition:1 local: internalres: placeholder"},
      {DocsTopic::CustomShaders, "Custom Shaders (GLSL) & @param Library",
       "glsl shader @param uniform u_time u_resolution u_beat u_soundkeys u_hdrgain u_opacity "
       "s_blur s_glow water droplets aurora borealis two-pass precomp built-in shaders"},
      {DocsTopic::Shortcuts, "Keyboard & Mouse Shortcuts",
       "shortcut hotkey f1 f2 f3 f9 ctrl+shift+d ctrl+shift+k j k p s r t u alt+drag shift+drag"},
  };
  std::vector<const GuideHitEntry*> guideHits;
  for (const auto& g : kGuides) {
    if (icontains(g.title, query) || icontains(g.keywords, query)) {
      guideHits.push_back(&g);
    }
  }
  if (!guideHits.empty()) {
    ImGui::TextDisabled("Guide Topics (%zu)", guideHits.size());
    int gid = 0;
    for (const auto* g : guideHits) {
      ImGui::PushID(gid++ + 50);
      if (ImGui::SmallButton("Open")) {
        state.openTopic(g->topic);
      }
      ImGui::SameLine();
      ImGui::TextUnformatted(g->title);
      ImGui::PopID();
      ++hitCount;
    }
    ImGui::Spacing();
  }

  // Matching Elements & Compositions
  std::vector<iota::model::ElementDoc> elemHits;
  for (const auto& ed : iota::model::allElementDocs()) {
    if (icontains(ed.displayName, query) || icontains(ed.category, query) ||
        icontains(ed.overview, query) || icontains(ed.tips, query)) {
      elemHits.push_back(ed);
    }
  }
  if (!elemHits.empty()) {
    ImGui::TextDisabled("Elements & Compositions (%zu)", elemHits.size());
    for (const auto& ed : elemHits) {
      ImGui::PushID(static_cast<int>(ed.type) + 100);
      if (ImGui::SmallButton("Open")) {
        state.openElement(ed.type);
      }
      ImGui::SameLine();
      ImGui::Text("%.*s [%.*s]",
                  static_cast<int>(ed.displayName.size()),
                  ed.displayName.data(),
                  static_cast<int>(ed.category.size()),
                  ed.category.data());
      ImGui::PopID();
      ++hitCount;
    }
    ImGui::Spacing();
  }

  // Matching Options across all Elements & Composition
  struct SearchPropHit {
    iota::model::ElementType elemType;
    std::string elemName;
    DocPropRow row;
  };
  std::vector<SearchPropHit> propHits;
  for (const auto& ed : iota::model::allElementDocs()) {
    for (auto& r : buildElementPropertyCatalog(ed.type)) {
      if (icontains(r.displayName, query) || icontains(r.rawKey, query) ||
          icontains(r.summary, query) || icontains(r.usage, query)) {
        propHits.push_back({ed.type, std::string(ed.displayName), std::move(r)});
      }
    }
  }
  if (!propHits.empty()) {
    ImGui::TextDisabled("Matching Options (%zu)", propHits.size());
    const ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                   ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##docs_search_props", 4, tflags)) {
      ImGui::TableSetupColumn("Element", ImGuiTableColumnFlags_WidthStretch, 0.18f);
      ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthStretch, 0.24f);
      ImGui::TableSetupColumn("Internal Key", ImGuiTableColumnFlags_WidthStretch, 0.18f);
      ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 0.40f);
      ImGui::TableHeadersRow();

      int pid = 0;
      for (const auto& h : propHits) {
        if (pid >= 120) break;
        ImGui::PushID(pid++);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (ImGui::SmallButton(h.elemName.c_str())) {
          state.openElement(h.elemType);
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextWrapped("%s", h.row.displayName.c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextDisabled("%s", h.row.rawKey.c_str());
        ImGui::TableSetColumnIndex(3);
        ImGui::TextWrapped("%s", h.row.summary.c_str());
        ImGui::PopID();
        ++hitCount;
      }
      ImGui::EndTable();
    }
    ImGui::Spacing();
  }

  // Matching MVar modes
  std::vector<iota::model::MVarModeDoc> mvarHits;
  for (const auto& m : iota::model::allMVarModeDocs()) {
    if (icontains(m.mode, query) || icontains(m.displayName, query) ||
        icontains(m.summary, query) || icontains(m.paramA, query) || icontains(m.paramB, query)) {
      mvarHits.push_back(m);
    }
  }
  if (!mvarHits.empty()) {
    ImGui::TextDisabled("MVar Signal Modes (%zu)", mvarHits.size());
    for (const auto& m : mvarHits) {
      ImGui::BulletText("%.*s (%.*s): %.*s",
                        static_cast<int>(m.displayName.size()),
                        m.displayName.data(),
                        static_cast<int>(m.mode.size()),
                        m.mode.data(),
                        static_cast<int>(m.summary.size()),
                        m.summary.data());
      ++hitCount;
    }
    ImGui::Spacing();
  }

  // Matching Text Tokens
  std::vector<iota::model::TextTokenDoc> tokenHits;
  for (const auto& tk : iota::model::allTextTokenDocs()) {
    if (icontains(tk.token, query) || icontains(tk.summary, query)) {
      tokenHits.push_back(tk);
    }
  }
  if (!tokenHits.empty()) {
    ImGui::TextDisabled("Text Tokens (%zu)", tokenHits.size());
    int tid = 0;
    for (const auto& tk : tokenHits) {
      ImGui::PushID(tid++);
      if (ImGui::SmallButton("Copy")) {
        std::string s(tk.token);
        ImGui::SetClipboardText(s.c_str());
        actions.copiedSnippet = s;
      }
      ImGui::SameLine();
      ImGui::Text("%.*s - %.*s",
                  static_cast<int>(tk.token.size()),
                  tk.token.data(),
                  static_cast<int>(tk.summary.size()),
                  tk.summary.data());
      ImGui::PopID();
      ++hitCount;
    }
  }

  if (hitCount == 0) {
    ImGui::TextDisabled("No matching documentation topics or options found.");
  }
}

}  // namespace

void renderDocsPanel(bool& showPanel, DocsPanelState& state, DocsPanelActions& actions) {
  if (!showPanel) {
    return;
  }

  if (state.focusRequested) {
    ImGui::SetNextWindowFocus();
    state.focusRequested = false;
  }
  ImGui::SetNextWindowSize(ImVec2(760.0f, 520.0f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Documentation", &showPanel)) {
    ImGui::End();
    return;
  }

  // Top Search Bar
  ImGui::SetNextItemWidth(std::max(140.0f, ImGui::GetContentRegionAvail().x - 68.0f));
  ImGui::InputTextWithHint("##docs_search",
                           "Search options, JSON keys, MVar modes, or text tokens...",
                           state.searchBuf,
                           sizeof(state.searchBuf));
  ImGui::SameLine();
  if (ImGui::Button("Clear", ImVec2(60.0f, 0.0f))) {
    state.searchBuf[0] = '\0';
  }
  ImGui::Separator();

  const std::string_view searchQuery(state.searchBuf);

  // Left navigation sidebar
  if (ImGui::BeginChild("##docs_nav", ImVec2(210.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
    auto selectTopic = [&](const char* label, DocsTopic topic) {
      const bool sel = searchQuery.empty() && state.activeTopic == topic;
      if (ImGui::Selectable(label, sel)) {
        state.searchBuf[0] = '\0';
        state.activeTopic = topic;
      }
    };

    selectTopic("Quick Start & Workflow", DocsTopic::QuickStart);
    selectTopic("Timeline, Keyframes & Graph", DocsTopic::TimelineAndKeyframes);
    selectTopic("Audio Reactivity (MVar)", DocsTopic::AudioReactivity);
    selectTopic("Text Tokens & URIs", DocsTopic::TextTokensAndUris);
    selectTopic("Custom Shaders (GLSL)", DocsTopic::CustomShaders);
    selectTopic("Keyboard Shortcuts", DocsTopic::Shortcuts);
    ImGui::Separator();

    if (ImGui::CollapsingHeader("Elements & Effects", ImGuiTreeNodeFlags_DefaultOpen)) {
      for (const auto& ed : iota::model::allElementDocs()) {
        const bool sel = searchQuery.empty() &&
                         state.activeTopic == DocsTopic::ElementReference &&
                         state.activeElementType == ed.type;
        std::string itemLabel(ed.displayName);
        if (ImGui::Selectable(itemLabel.c_str(), sel)) {
          state.searchBuf[0] = '\0';
          state.activeTopic = DocsTopic::ElementReference;
          state.activeElementType = ed.type;
        }
      }
    }
  }
  ImGui::EndChild();

  ImGui::SameLine();

  // Right scrollable content pane
  if (ImGui::BeginChild("##docs_content", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
    if (!searchQuery.empty()) {
      drawSearchResultsPage(searchQuery, state, actions);
    } else {
      switch (state.activeTopic) {
        case DocsTopic::QuickStart:
          drawQuickStartPage();
          break;
        case DocsTopic::TimelineAndKeyframes:
          drawTimelineAndKeyframesPage();
          break;
        case DocsTopic::ElementReference:
          drawElementReferencePage(state.activeElementType);
          break;
        case DocsTopic::AudioReactivity:
          drawAudioReactivityPage();
          break;
        case DocsTopic::TextTokensAndUris:
          drawTokensAndUrisPage(actions);
          break;
        case DocsTopic::CustomShaders:
          drawCustomShadersPage(actions);
          break;
        case DocsTopic::Shortcuts:
          drawShortcutsPage();
          break;
      }
    }
  }
  ImGui::EndChild();

  ImGui::End();
}

}  // namespace iota::studio
