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

#include "welcome_panel.hpp"

#include "iota/core/utf8_path.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cstdio>

namespace iota::studio {

namespace {

struct WorkspaceAreaItem {
  const char* name;
  const char* role;
};

constexpr std::array<WorkspaceAreaItem, 6> kWorkspaceAreas = {{
    {"Hierarchy", "Manage layers, effects, blend modes, and offscreen compositions."},
    {"Viewport", "Live OpenGL HDR preview of the active composition and frame stats."},
    {"Inspector", "Edit properties, MVar audio links, stopwatch keyframes, and shader params."},
    {"Sound Keys", "Isolate up to 3 frequency bands (R1/R2/R3) to drive reactive motion."},
    {"Audio & Timeline", "Scrub waveforms, trim layers, place keyframes, and open Graph Editor."},
    {"Asset Browser", "Browse built-in @param shaders, textures, and local imported project assets."},
}};

struct TutorialStepDef {
  const char* title;
  const char* description;
};

enum class TutorialActionKind {
  None = 0,
  FirstVisualChecklist,
  OpenSoundKeysAndDocs,
  OpenTimelineDocs,
  OpenElementRefDocs,
  OpenExportModal,
};

struct TutorialDef {
  const char* title;
  const char* badge;
  const char* subtitle;
  const char* summary;
  TutorialActionKind actionKind;
  std::array<TutorialStepDef, 5> steps;
  size_t stepCount;
};

constexpr std::array<TutorialDef, 5> kTutorials = {{
    {
        "First Visual in 60 Seconds",
        "Start Here",
        "YOUR FIRST AUDIO-REACTIVE VISUALIZER",
        "Build a glowing audio-reactive scene in under a minute. Complete the four steps below in any order:",
        TutorialActionKind::FirstVisualChecklist,
        {{
            {"Load an audio file", "Import any MP3, WAV, FLAC, M4A, or OGG track into the studio."},
            {"Add a Bars visualizer", "Create your first audio-reactive spectrum layer."},
            {"Add Bloom", "Enable 16-bit HDR Bloom glow on Composition 0."},
            {"Play your audio", "Hit Play (or Space) and watch your visualizer react live."},
        }},
        4,
    },
    {
        "Making Audio-Reactive Motion",
        "Audio DSP",
        "SOUND KEYS (R1/R2/R3) & MVARS",
        "Drive scale, rotation, glow, or effects directly from bass, snares, or hi-hats instead of guessing fixed speeds.",
        TutorialActionKind::OpenSoundKeysAndDocs,
        {{
            {"1. Open Sound Keys", "Ensure a Sound Keys layer exists (or click '+ Add Sound Keys Layer' in the Sound Keys panel)."},
            {"2. Frame Bass on R1", "Drag the R1 box in Sound Keys over low frequencies (0.00 - 0.20) with Peak mode & Exponential falloff."},
            {"3. Link an MVar Slot", "Select your Bars, Image, Shape, or Effect layer and set Scale/Position/HDR MVar to SoundKeys1."},
            {"4. Layer Multiple Bands", "Use R2 (Mids) for snares/vocals and R3 (Highs) for particle sparks or RGB split highlights."},
        }},
        4,
    },
    {
        "Keyframes and Animation",
        "Timeline",
        "STOPWATCHES, GRAPH EDITOR & INTERPOLATION",
        "Create controlled intros, camera pushes, fades, and effects like flickering neon text directly on the timeline.",
        TutorialActionKind::OpenTimelineDocs,
        {{
            {"1. Arm Stopwatch (K)", "In the Inspector, click the stopwatch next to opacity, position, scale, blur, or shader @params."},
            {"2. Reveal Animated (U)", "Select any layer and press U in the Timeline to focus only properties that have keyframes."},
            {"3. Shape Motion (F9)", "Right-click keyframes or press F9 for Easy Ease, Hold (instant jumps for flicker!), or Graph Editor."},
            {"4. Trim & Fade Bars", "Drag layer edges in Audio & Timeline to set In/Out points and pull fade handles cleanly."},
        }},
        4,
    },
    {
        "Compositions and Post-FX",
        "Compositing",
        "SUB-COMPS, TARGETIMAGE & EFFECTS",
        "Keep complex visuals clean using After Effects-style nested compositions for blur, glitch, glow, and masks.",
        TutorialActionKind::OpenElementRefDocs,
        {{
            {"1. Pre-Compose (Ctrl+Shift+C)", "Select one or more layers in Hierarchy and press Ctrl+Shift+C to group them into Composition 1+."},
            {"2. Apply Post-FX", "Add BlurEffect, RgbSplitEffect, TwitchEffect, or CustomShader above your scene or targeting composition:1."},
            {"3. Blend & Stack", "Use Add / Screen for glowing passes and PreMulAlpha for crisp overlays and typography."},
            {"4. Canvas-Below Shortcut", "Leave TargetImage set to composition:0 on an effect layer to process everything drawn below it."},
        }},
        4,
    },
    {
        "Exporting Your First Video",
        "Delivery",
        "RESOLUTION, FRAME RATE & FFMPEG",
        "Render frame-accurate 60 FPS MP4 videos deterministically from Desktop builds (without real-time dropped frames).",
        TutorialActionKind::OpenExportModal,
        {{
            {"1. Match Canvas Size", "Confirm your preview resolution & FPS in File -> Project Manager (720p60, 1080p60, or Shorts 9:16)."},
            {"2. Check FFmpeg", "FFmpeg must be installed on Desktop PATH; Studio automatically detects NVENC, VA-API, AMF, QSV, or x264."},
            {"3. Set Pre-Roll & Range", "Use ~60 pre-roll frames so particles and bloom warm up cleanly before frame 0 exports."},
            {"4. Export MP4", "Open File -> Export Video (MP4)... (Ctrl+E) and pick Balanced or Quality bitrate."},
        }},
        4,
    },
}};

struct ExternalResourceItem {
  const char* name;
  const char* description;
  const char* url;
};

struct ExternalResourceCategory {
  const char* category;
  bool isVideoExportCategory;
  std::array<ExternalResourceItem, 3> items;
  size_t itemCount;
};

constexpr std::array<ExternalResourceCategory, 5> kResourceCategories = {{
    {
        "Video Export",
        true,
        {{
            {"FFmpeg", "Required on Desktop for offline MP4 video & AAC audio encoding across CPU/GPU codecs.", "https://ffmpeg.org/download.html"},
            {},
            {},
        }},
        1,
    },
    {
        "Iota Studio Tools",
        false,
        {{
            {"Iota GLSL Palette Manager", "Design color gradients and export ready-to-paste @param shader snippets for Iota Studio.", "https://vorlie.github.io/iota-studio/palette/"},
            {"Online Documentation", "Full manual covering elements, 26 MVar modes, Custom Shaders, and building from source.", "https://vorlie.github.io/iota-studio/docs/"},
            {},
        }},
        2,
    },
    {
        "Shaders & GLSL",
        false,
        {{
            {"The Book of Shaders", "Step-by-step interactive guide to fragment shader math, patterns, noise, and color.", "https://thebookofshaders.com/"},
            {"Shadertoy", "Explore thousands of community GLSL effects to study techniques and port ideas into @param shaders.", "https://www.shadertoy.com/"},
            {},
        }},
        2,
    },
    {
        "Graphics & Assets",
        false,
        {{
            {"Krita", "Free desktop digital painting & raster editor great for glow textures, particles, and alpha masks.", "https://krita.org/"},
            {"Inkscape", "Free SVG vector editor for crisp logos, emblems, and clean transparent PNG exports.", "https://inkscape.org/"},
            {"Photopea", "Browser-based PSD/PNG image editor for quick thumbnails, masks, and layer prep without installing.", "https://www.photopea.com/"},
        }},
        3,
    },
    {
        "Audio & 3D Content",
        false,
        {{
            {"Audacity", "Free audio editor to trim tracks, normalize volume, add fade-outs, or export WAV/MP3 cleanly.", "https://www.audacityteam.org/"},
            {"Blender", "Free 3D suite to render looping background videos or alpha overlays you can layer inside Video layers.", "https://www.blender.org/"},
            {},
        }},
        2,
    },
}};

struct ShortcutEntry {
  const char* keys;
  const char* action;
};

struct ShortcutGroup {
  const char* heading;
  std::array<ShortcutEntry, 7> items;
  size_t count;
};

constexpr std::array<ShortcutGroup, 4> kShortcutGroups = {{
    {
        "Playback & Navigation",
        {{
            {"Space", "Play / pause audio & animation preview"},
            {"Left / Right", "Step playback 1 frame backward / forward"},
            {"Shift + Left / Right", "Step playback 10 frames backward / forward"},
            {"J / K (adjacent)", "Jump playhead to previous / next keyframe on selected layer"},
        }},
        4,
    },
    {
        "Timeline & Keyframes",
        {{
            {"K", "Keyframe toggle on focused/hovered property"},
            {"U", "Toggle reveal animated tracks only in Audio & Timeline"},
            {"F9", "Apply Easy Ease interpolation to selected keyframes"},
            {"[ / ]", "Align layer In-Point / Out-Point to playhead"},
            {"Alt + [ / ]", "Trim layer In-Point / Out-Point to playhead"},
            {"Ctrl+C / Ctrl+V", "Copy / paste selected timeline keyframes or Hierarchy layers"},
            {"Ctrl+Shift+D", "Split selected layers cleanly at playhead"},
        }},
        7,
    },
    {
        "Layers & Editing",
        {{
            {"Ctrl+D", "Duplicate selected layers"},
            {"Delete", "Delete selected layers or timeline keyframes"},
            {"Ctrl+Shift+C", "Pre-Compose selected layers into an offscreen composition"},
            {"Ctrl+Z / Ctrl+Y", "Undo / Redo project edit"},
            {"Ctrl+Shift+Z", "Redo (alternate)"},
        }},
        5,
    },
    {
        "Workspace & Project",
        {{
            {"Ctrl+N / Ctrl+O", "New / Open Project Manager or file"},
            {"Ctrl+S / Ctrl+Shift+S", "Save / Save As (.iota)"},
            {"Ctrl+E", "Export Video (MP4) on Desktop builds"},
            {"F1", "Open / focus Built-in Documentation"},
            {"F3", "Toggle Performance Telemetry HUD (Compact / Detailed)"},
        }},
        5,
    },
}};

void drawActionCard(const char* id,
                    const char* title,
                    const char* subtitle,
                    bool primary,
                    const ImVec2& size,
                    bool& outClicked) {
  outClicked = false;
  ImGui::PushID(id);
  const ImVec4 bg = primary ? ImVec4(0.14f, 0.27f, 0.44f, 0.90f) : ImVec4(0.14f, 0.16f, 0.21f, 0.90f);
  const ImVec4 hovered = primary ? ImVec4(0.18f, 0.34f, 0.54f, 0.95f) : ImVec4(0.19f, 0.22f, 0.29f, 0.95f);
  const ImVec4 active = primary ? ImVec4(0.12f, 0.23f, 0.38f, 1.0f) : ImVec4(0.16f, 0.19f, 0.25f, 1.0f);
  const ImVec4 border = primary ? ImVec4(0.38f, 0.68f, 1.0f, 0.80f) : ImVec4(0.32f, 0.36f, 0.44f, 0.55f);

  ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
  ImGui::PushStyleColor(ImGuiCol_Border, border);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
  if (ImGui::BeginChild("##card", size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
    const ImVec2 cardMin = ImGui::GetWindowPos();
    const ImVec2 cardSize = ImGui::GetWindowSize();
    const ImVec2 cardMax(cardMin.x + cardSize.x, cardMin.y + cardSize.y);
    const bool isHovered = ImGui::IsMouseHoveringRect(cardMin, cardMax, false);
    const bool isHeld = isHovered && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (isHovered) {
      ImGui::GetWindowDrawList()->AddRectFilled(
          cardMin, cardMax, ImGui::ColorConvertFloat4ToU32(isHeld ? active : hovered), 6.0f);
      ImGui::GetWindowDrawList()->AddRect(
          cardMin, cardMax, ImGui::ColorConvertFloat4ToU32(border), 6.0f);
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        outClicked = true;
      }
    }

    ImGui::PushStyleColor(ImGuiCol_Text,
                          primary ? ImVec4(0.95f, 0.98f, 1.0f, 1.0f) : ImVec4(0.90f, 0.92f, 0.96f, 1.0f));
    ImGui::TextWrapped("%s", title);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text,
                          primary ? ImVec4(0.76f, 0.86f, 0.98f, 1.0f) : ImVec4(0.66f, 0.70f, 0.78f, 1.0f));
    ImGui::TextWrapped("%s", subtitle);
    ImGui::PopStyleColor();
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
  ImGui::PopID();
}

void drawWelcomeTab(WelcomePanelState& state,
                    const std::vector<iota::preset_io::RecentProjectEntry>& recentProjects,
                    WelcomePanelActions& actions) {
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.96f, 0.97f, 1.0f, 1.0f));
  ImGui::SetWindowFontScale(1.22f);
  ImGui::TextUnformatted("Welcome to Iota Studio");
  ImGui::SetWindowFontScale(1.0f);
  ImGui::PopStyleColor();
  ImGui::TextDisabled("Create something visual. Learn as you go.");
  ImGui::Spacing();

  const float availW = ImGui::GetContentRegionAvail().x;
  const float spacingX = ImGui::GetStyle().ItemSpacing.x;
  const float cardW = std::max(180.0f, (availW - spacingX) * 0.5f);
  const float cardH = 66.0f;

  bool openClicked = false;
  bool templateClicked = false;
  bool tutClicked = false;
  bool toolsClicked = false;

  drawActionCard("open_proj",
                 "Open a project",
                 "Continue where you left off (.iota / .viz / .json)",
                 true,
                 ImVec2(cardW, cardH),
                 openClicked);
  ImGui::SameLine();
  drawActionCard("new_tpl",
                 "Create something",
                 "Start with a bundled or blank project template",
                 true,
                 ImVec2(cardW, cardH),
                 templateClicked);

  drawActionCard("learn_basics",
                 "Learn the basics",
                 "Follow 'First Visual in 60 Seconds' with live checkmarks",
                 false,
                 ImVec2(cardW, cardH),
                 tutClicked);
  ImGui::SameLine();
  drawActionCard("setup_tools",
                 "Set up your tools",
                 "Check FFmpeg status and browse creative resources",
                 false,
                 ImVec2(cardW, cardH),
                 toolsClicked);

  if (openClicked) actions.openProjectFile = true;
  if (templateClicked) actions.openTemplatesModal = true;
  if (tutClicked) {
    state.requestedTab = static_cast<int>(WelcomeTab::Tutorials);
    state.selectedTutorial = 0;
  }
  if (toolsClicked) {
    state.requestedTab = static_cast<int>(WelcomeTab::Resources);
  }

  ImGui::Spacing();
  ImGui::SeparatorText("Recent Projects");
  if (recentProjects.empty()) {
    ImGui::TextDisabled("No recent projects yet. Start from a template or open an existing .iota / .viz file.");
  } else {
    const size_t maxShow = std::min<size_t>(5, recentProjects.size());
    if (ImGui::BeginTable("##welcome_recent", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Project", ImGuiTableColumnFlags_WidthStretch, 0.55f);
      ImGui::TableSetupColumn("Last Opened", ImGuiTableColumnFlags_WidthStretch, 0.30f);
      ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 68.0f);
      for (size_t i = 0; i < maxShow; ++i) {
        const auto& entry = recentProjects[i];
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(i));

        ImGui::TableSetColumnIndex(0);
        const std::string displayName = entry.name.empty() ? entry.path : entry.name;
        ImGui::TextUnformatted(displayName.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip("%s", entry.path.c_str());
        }

        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", entry.lastOpened.empty() ? "-" : entry.lastOpened.c_str());

        ImGui::TableSetColumnIndex(2);
        if (ImGui::SmallButton("Open")) {
          actions.openRecentProject = true;
          actions.recentProjectPath = iota::core::pathFromUtf8(entry.path);
        }
        ImGui::PopID();
      }
      ImGui::EndTable();
    }
  }
  if (ImGui::SmallButton("Open Project Manager...")) {
    actions.openProjectManager = true;
  }

  ImGui::Spacing();
  ImGui::SeparatorText("Workspace at a Glance");
  ImGui::TextWrapped(
      "Iota Studio uses an After Effects-style workflow: stack layers, combine effects across compositions, "
      "and animate audio or keyframes instead of picking locked templates.");
  ImGui::Spacing();
  if (ImGui::BeginTable("##ws_map", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("Panel", ImGuiTableColumnFlags_WidthFixed, 130.0f);
    ImGui::TableSetupColumn("What It Does", ImGuiTableColumnFlags_WidthStretch);
    for (const auto& area : kWorkspaceAreas) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::TextColored(ImVec4(0.55f, 0.82f, 1.0f, 1.0f), "%s", area.name);
      ImGui::TableSetColumnIndex(1);
      ImGui::TextWrapped("%s", area.role);
    }
    ImGui::EndTable();
  }
  ImGui::Spacing();
  if (ImGui::Button("Open Full Built-in Docs (F1)")) {
    actions.openDocsTopic = true;
    actions.docsTopic = DocsTopic::QuickStart;
  }
}

void drawChecklistRow(const char* id,
                      bool done,
                      const char* title,
                      const char* subtitle,
                      const char* buttonLabel,
                      bool& outButtonClicked) {
  outButtonClicked = false;
  ImGui::PushID(id);
  const ImVec4 badgeColor = done ? ImVec4(0.28f, 0.85f, 0.48f, 1.0f) : ImVec4(0.48f, 0.54f, 0.64f, 1.0f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(badgeColor, "%s", done ? "[DONE]" : "[    ]");
  ImGui::SameLine();

  const float btnW = (buttonLabel != nullptr) ? 120.0f : 0.0f;
  const float textW = std::max(120.0f, ImGui::GetContentRegionAvail().x - btnW - 12.0f);
  ImGui::BeginGroup();
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
  if (done) {
    ImGui::TextColored(ImVec4(0.68f, 0.94f, 0.76f, 1.0f), "%s", title);
  } else {
    ImGui::TextUnformatted(title);
  }
  ImGui::TextDisabled("%s", subtitle);
  ImGui::PopTextWrapPos();
  ImGui::EndGroup();

  if (buttonLabel != nullptr) {
    ImGui::SameLine(std::max(10.0f, ImGui::GetWindowContentRegionMax().x - btnW));
    if (ImGui::Button(buttonLabel, ImVec2(btnW, 0.0f))) {
      outButtonClicked = true;
    }
  }
  ImGui::PopID();
  ImGui::Spacing();
}

void drawTutorialsTab(WelcomePanelState& state,
                      const WelcomeEditorState& editorState,
                      WelcomePanelActions& actions) {
  const float availW = ImGui::GetContentRegionAvail().x;
  const float listW = std::clamp(availW * 0.30f, 180.0f, 240.0f);

  if (ImGui::BeginChild("##tut_list", ImVec2(listW, 0.0f), ImGuiChildFlags_Borders)) {
    for (int i = 0; i < static_cast<int>(kTutorials.size()); ++i) {
      const auto& tut = kTutorials[static_cast<size_t>(i)];
      const bool selected = (state.selectedTutorial == i);
      ImGui::PushID(i);
      if (ImGui::Selectable(tut.title, selected)) {
        state.selectedTutorial = i;
      }
      if (tut.badge != nullptr && tut.badge[0] != '\0') {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", tut.badge);
      }
      ImGui::PopID();
    }
  }
  ImGui::EndChild();

  ImGui::SameLine();

  if (ImGui::BeginChild("##tut_detail", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
    const int idx = std::clamp(state.selectedTutorial, 0, static_cast<int>(kTutorials.size()) - 1);
    const auto& tut = kTutorials[static_cast<size_t>(idx)];

    ImGui::TextColored(ImVec4(0.55f, 0.82f, 1.0f, 1.0f), "%s", tut.subtitle);
    ImGui::SetWindowFontScale(1.15f);
    ImGui::TextWrapped("%s", tut.title);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::TextWrapped("%s", tut.summary);
    ImGui::Separator();
    ImGui::Spacing();

    if (tut.actionKind == TutorialActionKind::FirstVisualChecklist) {
      const std::array<bool, 4> stepDone = {
          editorState.hasUserAudio,
          editorState.hasBarsLayer,
          editorState.bloomEnabled,
          editorState.audioPlaying,
      };
      int completedCount = 0;
      for (bool d : stepDone) {
        if (d) ++completedCount;
      }

      char progBuf[48]{};
      std::snprintf(progBuf, sizeof(progBuf), "%d / 4 completed", completedCount);
      ImGui::ProgressBar(static_cast<float>(completedCount) / 4.0f, ImVec2(-FLT_MIN, 0.0f), progBuf);
      ImGui::Spacing();

      bool clickAudio = false;
      bool clickBars = false;
      bool clickBloom = false;
      bool clickPlay = false;

      drawChecklistRow("step_audio",
                       stepDone[0],
                       tut.steps[0].title,
                       tut.steps[0].description,
                       stepDone[0] ? "Change Audio..." : "Load Audio...",
                       clickAudio);
      drawChecklistRow("step_bars",
                       stepDone[1],
                       tut.steps[1].title,
                       tut.steps[1].description,
                       stepDone[1] ? "Add Another" : "+ Add Bars",
                       clickBars);
      drawChecklistRow("step_bloom",
                       stepDone[2],
                       tut.steps[2].title,
                       tut.steps[2].description,
                       stepDone[2] ? "Bloom Active" : "Enable Bloom",
                       clickBloom);
      drawChecklistRow("step_play",
                       stepDone[3],
                       tut.steps[3].title,
                       tut.steps[3].description,
                       stepDone[3] ? "Pause Audio" : "Play Audio",
                       clickPlay);

      if (clickAudio) actions.openAudioFile = true;
      if (clickBars) actions.addBarsLayer = true;
      if (clickBloom && !stepDone[2]) actions.enableBloom = true;
      if (clickPlay) actions.togglePlayPause = true;

      if (completedCount == 4) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.55f, 1.0f),
                           "Nice work! Your first audio-reactive visual is live.");
        ImGui::TextWrapped(
            "Next step: try 'Making Audio-Reactive Motion' to isolate bass/snare bands with Sound Keys, "
            "or tweak Bars colors and HDR Gain in the Inspector.");
        if (ImGui::Button("Next Tutorial: Audio-Reactive Motion ->")) {
          state.selectedTutorial = 1;
        }
      }
    } else {
      for (size_t s = 0; s < tut.stepCount; ++s) {
        ImGui::TextColored(ImVec4(0.62f, 0.85f, 1.0f, 1.0f), "%s", tut.steps[s].title);
        ImGui::Indent(12.0f);
        ImGui::TextWrapped("%s", tut.steps[s].description);
        ImGui::Unindent(12.0f);
        ImGui::Spacing();
      }
      ImGui::Separator();
      ImGui::Spacing();

      switch (tut.actionKind) {
        case TutorialActionKind::OpenSoundKeysAndDocs:
          if (ImGui::Button("Open Sound Keys Panel")) {
            actions.openSoundKeysPanel = true;
          }
          ImGui::SameLine();
          if (ImGui::Button("Open Sound Keys Docs")) {
            actions.openDocsElement = true;
            actions.docsElement = iota::model::ElementType::SoundKeys;
          }
          break;
        case TutorialActionKind::OpenTimelineDocs:
          if (ImGui::Button("Open Timeline & Keyframes Docs")) {
            actions.openDocsTopic = true;
            actions.docsTopic = DocsTopic::TimelineAndKeyframes;
          }
          break;
        case TutorialActionKind::OpenElementRefDocs:
          if (ImGui::Button("Open Elements & Effects Docs")) {
            actions.openDocsTopic = true;
            actions.docsTopic = DocsTopic::ElementReference;
          }
          break;
        case TutorialActionKind::OpenExportModal:
          if (editorState.exportSupported) {
            if (ImGui::Button("Open Export Video (MP4)...")) {
              actions.openExportModal = true;
            }
          } else {
            ImGui::TextDisabled("Offline MP4 export is available in Desktop (Windows / Linux) builds.");
          }
          break;
        case TutorialActionKind::FirstVisualChecklist:
        case TutorialActionKind::None:
          break;
      }
    }
  }
  ImGui::EndChild();
}

void drawResourcesTab(const WelcomeEditorState& editorState, WelcomePanelActions& actions) {
  ImGui::TextWrapped(
      "External tools and learning guides organized by what you want to do. Clicking Open launches the page in your browser.");
  ImGui::Spacing();

  for (size_t c = 0; c < kResourceCategories.size(); ++c) {
    const auto& cat = kResourceCategories[c];
    ImGui::SeparatorText(cat.category);

    if (cat.isVideoExportCategory) {
      if (editorState.isWebBuild || !editorState.exportSupported) {
        ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.35f, 1.0f),
                           "Web Edition Note: Browser builds run WebGL2 preview only; offline MP4 export requires Desktop + FFmpeg.");
      } else {
        if (!editorState.ffmpegProbed && !editorState.ffmpegProbing) {
          actions.requestFfmpegProbe = true;
        }
        if (editorState.ffmpegProbing) {
          ImGui::TextColored(ImVec4(0.65f, 0.82f, 1.0f, 1.0f), "Environment Check: Probing FFmpeg & GPU encoders...");
        } else if (editorState.ffmpegAvailable) {
          const ImVec4 okCol(0.32f, 0.88f, 0.50f, 1.0f);
          ImGui::TextColored(okCol, "Environment Check: FFmpeg Detected");
          if (!editorState.encoderSummary.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", editorState.encoderSummary.c_str());
          }
        } else {
          ImGui::TextColored(ImVec4(0.96f, 0.58f, 0.30f, 1.0f),
                             "Environment Check: FFmpeg not detected on PATH (needed only when exporting MP4 videos).");
          ImGui::TextDisabled("Windows: winget install Gyan.FFmpeg  |  Linux: install ffmpeg via apt / pacman / dnf");
          ImGui::SameLine();
          if (ImGui::SmallButton("Re-check FFmpeg")) {
            actions.requestFfmpegProbe = true;
          }
        }
      }
      ImGui::Spacing();
    }

    if (ImGui::BeginTable(cat.category, 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Tool", ImGuiTableColumnFlags_WidthFixed, 190.0f);
      ImGui::TableSetupColumn("Why Use It", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("Link", ImGuiTableColumnFlags_WidthFixed, 72.0f);

      for (size_t i = 0; i < cat.itemCount; ++i) {
        const auto& item = cat.items[i];
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(c * 16 + i));

        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(item.name);

        ImGui::TableSetColumnIndex(1);
        ImGui::TextWrapped("%s", item.description);

        ImGui::TableSetColumnIndex(2);
        if (ImGui::SmallButton("Open")) {
          actions.openExternalUrl = item.url;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip("%s", item.url);
        }

        ImGui::PopID();
      }
      ImGui::EndTable();
    }
    ImGui::Spacing();
  }
}

void drawShortcutsTab(WelcomePanelActions& actions) {
  ImGui::TextWrapped("Essential shortcuts for navigating the viewport, timeline, keyframes, and workspace.");
  ImGui::Spacing();

  for (const auto& grp : kShortcutGroups) {
    ImGui::SeparatorText(grp.heading);
    if (ImGui::BeginTable(grp.heading, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthFixed, 175.0f);
      ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch);
      for (size_t i = 0; i < grp.count; ++i) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextColored(ImVec4(0.62f, 0.85f, 1.0f, 1.0f), "%s", grp.items[i].keys);
        ImGui::TableSetColumnIndex(1);
        ImGui::TextWrapped("%s", grp.items[i].action);
      }
      ImGui::EndTable();
    }
    ImGui::Spacing();
  }

  ImGui::SeparatorText("Quick Reference Pages");
  if (ImGui::Button("All Shortcuts in Docs")) {
    actions.openDocsTopic = true;
    actions.docsTopic = DocsTopic::Shortcuts;
  }
  ImGui::SameLine();
  if (ImGui::Button("Timeline & Graph Editor Docs")) {
    actions.openDocsTopic = true;
    actions.docsTopic = DocsTopic::TimelineAndKeyframes;
  }
  ImGui::SameLine();
  if (ImGui::Button("Custom Shaders & @param Docs")) {
    actions.openDocsTopic = true;
    actions.docsTopic = DocsTopic::CustomShaders;
  }
}

}  // namespace

void renderWelcomePanel(bool& showPanel,
                        WelcomePanelState& state,
                        const WelcomeEditorState& editorState,
                        const std::vector<iota::preset_io::RecentProjectEntry>& recentProjects,
                        bool showOnStartup,
                        WelcomePanelActions& actions) {
  if (!showPanel) {
    return;
  }

  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowSize(ImVec2(780.0f, 560.0f), ImGuiCond_FirstUseEver);
  if (vp != nullptr) {
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  }
  if (state.focusRequested) {
    ImGui::SetNextWindowFocus();
    state.focusRequested = false;
  }

  if (!ImGui::Begin("Welcome to Iota Studio", &showPanel)) {
    ImGui::End();
    return;
  }

  const float footerH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y + 4.0f;
  if (ImGui::BeginChild("##welcome_body", ImVec2(0.0f, -footerH), ImGuiChildFlags_None)) {
    if (ImGui::BeginTabBar("##welcome_tabs")) {
      const ImGuiTabItemFlags welcomeFlags =
          (state.requestedTab == static_cast<int>(WelcomeTab::Welcome)) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      const ImGuiTabItemFlags tutFlags =
          (state.requestedTab == static_cast<int>(WelcomeTab::Tutorials)) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      const ImGuiTabItemFlags resFlags =
          (state.requestedTab == static_cast<int>(WelcomeTab::Resources)) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      const ImGuiTabItemFlags keyFlags =
          (state.requestedTab == static_cast<int>(WelcomeTab::Shortcuts)) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      state.requestedTab = -1;

      if (ImGui::BeginTabItem("Welcome", nullptr, welcomeFlags)) {
        drawWelcomeTab(state, recentProjects, actions);
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Tutorials", nullptr, tutFlags)) {
        drawTutorialsTab(state, editorState, actions);
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Resources", nullptr, resFlags)) {
        drawResourcesTab(editorState, actions);
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Shortcuts", nullptr, keyFlags)) {
        drawShortcutsTab(actions);
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
  }
  ImGui::EndChild();

  ImGui::Separator();
  bool startupPref = showOnStartup;
  if (ImGui::Checkbox("Show on startup", &startupPref)) {
    actions.showOnStartupChanged = true;
    actions.newShowOnStartup = startupPref;
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Reopen this Welcome Center automatically whenever Iota Studio starts (also always available under Help).");
  }
  const float closeBtnW = 84.0f;
  ImGui::SameLine(std::max(10.0f, ImGui::GetWindowContentRegionMax().x - closeBtnW));
  if (ImGui::Button("Close", ImVec2(closeBtnW, 0.0f))) {
    showPanel = false;
  }

  ImGui::End();
}

}  // namespace iota::studio
