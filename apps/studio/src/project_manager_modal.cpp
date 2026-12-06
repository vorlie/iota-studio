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

#include "project_manager_modal.hpp"

#include "iota/core/update_checker.hpp"
#include "iota/core/utf8_path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <system_error>

namespace iota::studio {

namespace {

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty()) return true;
  if (needle.size() > haystack.size()) return false;
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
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

}  // namespace

void renderProjectManagerModal(bool& openRequested,
                               iota::model::Project& project,
                               const std::filesystem::path& currentProjectPath,
                               bool projectDirty,
                               iota::preset_io::ProjectLibrary& library,
                               const std::vector<iota::preset_io::BundledTemplateInfo>& bundledTemplates,
                               const CommunityTemplatesView& community,
                               ProjectManagerModalState& state,
                               ProjectManagerActions& actions) {
  if (openRequested) {
    ImGui::OpenPopup("Project Manager");
    openRequested = false;
    std::snprintf(state.curName, sizeof(state.curName), "%s", project.metadata.name.c_str());
    std::snprintf(state.curNotes, sizeof(state.curNotes), "%s", project.metadata.notes.c_str());
    state.curWidth = project.metadata.previewWidth;
    state.curHeight = project.metadata.previewHeight;
    state.curFps = project.metadata.targetFps;
  }

  ImGui::SetNextWindowSize(ImVec2(720.0f, 520.0f), ImGuiCond_FirstUseEver);
  bool modalOpen = true;
  if (!ImGui::BeginPopupModal("Project Manager", &modalOpen)) {
    return;
  }

  if (ImGui::BeginTabBar("##pm_tabs")) {
    if (ImGui::BeginTabItem("Recent & Open")) {
      if (ImGui::Button("Open Project / Preset File...")) {
        actions.openFileDialog = true;
      }
      ImGui::SameLine();
      if (ImGui::Button("Prune Missing")) {
        if (library.pruneMissing() > 0) {
          actions.registryModified = true;
        }
      }
      ImGui::Separator();

      const ImGuiTableFlags tflags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                     ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
      if (ImGui::BeginTable("##recent_tbl", 4, tflags, ImVec2(0.0f, -38.0f))) {
        ImGui::TableSetupColumn("Project", ImGuiTableColumnFlags_WidthStretch, 0.25f);
        ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("Contents", ImGuiTableColumnFlags_WidthFixed, 105.0f);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableHeadersRow();

        std::string removePath;
        const auto& entries = library.entries();
        for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
          const auto& e = entries[static_cast<size_t>(i)];
          const std::filesystem::path entryDiskPath = iota::core::pathFromUtf8(e.path);
          const bool exists = iota::core::pathExistsNoThrow(entryDiskPath);
          ImGui::PushID(i);
          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          if (!exists) {
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s [Missing]", e.name.c_str());
          } else {
            ImGui::TextUnformatted(e.name.c_str());
          }
          ImGui::TableSetColumnIndex(1);
          ImGui::TextDisabled("%s", e.path.c_str());
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s\nLast opened: %s", e.path.c_str(), e.lastOpened.c_str());
          }
          ImGui::TableSetColumnIndex(2);
          ImGui::Text("%dc / %da", e.compositionCount, e.assetCount);
          ImGui::TableSetColumnIndex(3);
          ImGui::BeginDisabled(!exists);
          if (ImGui::SmallButton("Open")) {
            actions.openRecentFile = true;
            actions.openPath = entryDiskPath;
            ImGui::CloseCurrentPopup();
          }
          ImGui::EndDisabled();
          ImGui::SameLine();
          if (ImGui::SmallButton("Remove")) {
            removePath = e.path;
          }
          ImGui::PopID();
        }
        if (!removePath.empty()) {
          library.removeEntry(removePath);
          actions.registryModified = true;
        }
        ImGui::EndTable();
      }
      ImGui::EndTabItem();
    }

    const ImGuiTabItemFlags tplFlags =
        state.focusTemplatesTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    state.focusTemplatesTab = false;
    if (ImGui::BeginTabItem("New Project", nullptr, tplFlags)) {
      ImGui::InputText("Project Name", state.newName, sizeof(state.newName));
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Preset Size:");
      ImGui::SameLine();
      if (ImGui::SmallButton("720p")) { state.newWidth = 1280; state.newHeight = 720; }
      ImGui::SameLine();
      if (ImGui::SmallButton("1080p")) { state.newWidth = 1920; state.newHeight = 1080; }
      ImGui::SameLine();
      if (ImGui::SmallButton("9:16")) { state.newWidth = 1080; state.newHeight = 1920; }
      ImGui::SameLine();
      if (ImGui::SmallButton("1:1")) { state.newWidth = 1080; state.newHeight = 1080; }

      ImGui::SetNextItemWidth(110.0f);
      ImGui::InputInt("Width##nw", &state.newWidth);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(110.0f);
      ImGui::InputInt("Height##nh", &state.newHeight);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(90.0f);
      ImGui::InputInt("FPS##nfps", &state.newFps);
      state.newWidth = std::clamp(state.newWidth, 64, 7680);
      state.newHeight = std::clamp(state.newHeight, 64, 4320);
      state.newFps = std::clamp(state.newFps, 15, 240);

      static constexpr const char* kEnvModes[] = {"2D Framebuffer", "360° Cubemap Environment"};
      ImGui::SetNextItemWidth(210.0f);
      ImGui::Combo("Environment##nenv", &state.newEnvModeIdx, kEnvModes, 2);
      if (state.newEnvModeIdx == 1) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        ImGui::InputInt("Face px##ncmsz", &state.newCubemapSize, 128, 256);
        state.newCubemapSize = std::clamp(state.newCubemapSize, 128, 2048);
      }

      ImGui::InputTextMultiline("Notes##nnotes", state.newNotes, sizeof(state.newNotes), ImVec2(-FLT_MIN, 54.0f));
      ImGui::Separator();
      ImGui::TextUnformatted("Choose Starter Template:");

      const auto& templates = iota::preset_io::projectTemplates();
      if (state.selectedIsBundled && bundledTemplates.empty()) {
        state.selectedIsBundled = false;
        state.selectedTemplate = 0;
      }

      ImGui::BeginChild("##tpl_cards", ImVec2(0.0f, -42.0f), true);
      if (!bundledTemplates.empty()) {
        ImGui::TextDisabled("Featured Templates");
        for (int i = 0; i < static_cast<int>(bundledTemplates.size()); ++i) {
          const auto& tpl = bundledTemplates[static_cast<size_t>(i)];
          const bool sel = state.selectedIsBundled && (state.selectedTemplate == i);
          ImGui::PushID(1000 + i);
          std::string label = tpl.title + " (" + std::to_string(tpl.defaultWidth) + "x" +
                              std::to_string(tpl.defaultHeight) + " · " +
                              std::to_string(tpl.defaultFps) + " FPS)";
          if (ImGui::Selectable(label.c_str(), sel)) {
            state.selectedIsBundled = true;
            state.selectedTemplate = i;
            state.newWidth = tpl.defaultWidth;
            state.newHeight = tpl.defaultHeight;
            state.newFps = tpl.defaultFps;
          }
          if (!tpl.description.empty()) {
            ImGui::Indent(14.0f);
            ImGui::TextWrapped("%s", tpl.description.c_str());
            ImGui::Unindent(14.0f);
          }
          ImGui::Spacing();
          ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextDisabled("Built-in Starters");
      }

      for (int i = 0; i < static_cast<int>(templates.size()); ++i) {
        const auto& tpl = templates[static_cast<size_t>(i)];
        const bool sel = !state.selectedIsBundled && (state.selectedTemplate == i);
        ImGui::PushID(i);
        if (ImGui::Selectable(tpl.title, sel)) {
          state.selectedIsBundled = false;
          state.selectedTemplate = i;
        }
        ImGui::Indent(14.0f);
        ImGui::TextWrapped("%s", tpl.description);
        ImGui::Unindent(14.0f);
        ImGui::Spacing();
        ImGui::PopID();
      }
      ImGui::EndChild();

      auto dispatchSelection = [&](bool andSave) {
        if (state.selectedIsBundled && !bundledTemplates.empty()) {
          actions.createBundledTemplate = true;
          actions.bundledTemplateIndex =
              std::clamp(state.selectedTemplate, 0, static_cast<int>(bundledTemplates.size()) - 1);
          actions.createAndSaveProject = andSave;
        } else {
          const auto chosenKind =
              templates[static_cast<size_t>(std::clamp(state.selectedTemplate, 0,
                                                       static_cast<int>(templates.size()) - 1))].kind;
          if (andSave) {
            actions.createAndSaveProject = true;
          } else {
            actions.createTemplateProject = true;
          }
          actions.templateKind = chosenKind;
        }
        ImGui::CloseCurrentPopup();
      };

      if (ImGui::Button("Create Project")) {
        dispatchSelection(false);
      }
      ImGui::SameLine();
      if (ImGui::Button("Create & Save (.iota)...")) {
        dispatchSelection(true);
      }
      ImGui::EndTabItem();
    }

    const ImGuiTabItemFlags commFlags =
        state.focusCommunityTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    if (ImGui::BeginTabItem("Community", nullptr, commFlags)) {
      state.focusCommunityTab = false;
      if (!state.communityAutoRequested && community.templates.empty() && !community.loading) {
        state.communityAutoRequested = true;
        actions.refreshCommunityCatalog = true;
      }

      static constexpr const char* kCommunityCats[] = {
          "All", "Shader Showcase", "Spectrum", "Particles", "Minimal", "HUD & Telemetry", "Starter",
      };
      ImGui::SetNextItemWidth(220.0f);
      ImGui::InputTextWithHint("##comm_search", "Search title, author, tag...",
                               state.communitySearch, sizeof(state.communitySearch));
      ImGui::SameLine();
      ImGui::SetNextItemWidth(155.0f);
      ImGui::Combo("##comm_cat", &state.communityCategoryIdx, kCommunityCats,
                   static_cast<int>(sizeof(kCommunityCats) / sizeof(kCommunityCats[0])));
      ImGui::SameLine();
      ImGui::BeginDisabled(community.loading || community.downloading);
      if (ImGui::Button(community.loading ? "Refreshing..." : "Refresh")) {
        actions.refreshCommunityCatalog = true;
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Submit Template...")) {
        actions.openSubmitTemplateUrl = true;
      }

      if (!community.errorText.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", community.errorText.c_str());
      } else if (!community.statusText.empty()) {
        ImGui::TextDisabled("%s%s",
                            community.statusText.c_str(),
                            community.fromCache ? " (cached)" : "");
      }

      const char* activeCat =
          (state.communityCategoryIdx > 0 &&
           state.communityCategoryIdx < static_cast<int>(sizeof(kCommunityCats) / sizeof(kCommunityCats[0])))
              ? kCommunityCats[state.communityCategoryIdx]
              : "";
      const std::string_view q(state.communitySearch);

      std::vector<int> filteredIndices;
      filteredIndices.reserve(community.templates.size());
      for (int i = 0; i < static_cast<int>(community.templates.size()); ++i) {
        const auto& tpl = community.templates[static_cast<size_t>(i)];
        if (activeCat[0] != '\0' && tpl.category != activeCat) {
          continue;
        }
        bool matches = q.empty() || containsCaseInsensitive(tpl.title, q) ||
                       containsCaseInsensitive(tpl.summary, q) ||
                       containsCaseInsensitive(tpl.authorName, q);
        if (!matches) {
          for (const auto& t : tpl.tags) {
            if (containsCaseInsensitive(t, q)) {
              matches = true;
              break;
            }
          }
        }
        if (matches) {
          filteredIndices.push_back(i);
        }
      }

      if (filteredIndices.empty()) {
        state.selectedCommunity = -1;
      } else if (std::find(filteredIndices.begin(), filteredIndices.end(), state.selectedCommunity) ==
                 filteredIndices.end()) {
        state.selectedCommunity = filteredIndices.front();
      }

      const float availW = ImGui::GetContentRegionAvail().x;
      const float leftW = std::max(240.0f, availW * 0.54f);
      ImGui::BeginChild("##comm_split_left", ImVec2(leftW, -42.0f), true);
      if (filteredIndices.empty()) {
        if (community.loading) {
          ImGui::TextDisabled("Fetching community template catalog...");
        } else {
          ImGui::TextDisabled("No community templates match your filter.");
        }
      } else {
        for (int idx : filteredIndices) {
          const auto& tpl = community.templates[static_cast<size_t>(idx)];
          const bool sel = (state.selectedCommunity == idx);
          ImGui::PushID(2000 + idx);
          std::string rowLabel = tpl.featured ? ("[Featured] " + tpl.title) : tpl.title;
          if (ImGui::Selectable(rowLabel.c_str(), sel)) {
            state.selectedCommunity = idx;
          }
          ImGui::Indent(12.0f);
          ImGui::TextDisabled("%s · by %s · %dx%d",
                              tpl.category.c_str(),
                              tpl.authorName.empty() ? "Community" : tpl.authorName.c_str(),
                              tpl.defaultWidth,
                              tpl.defaultHeight);
          ImGui::Unindent(12.0f);
          ImGui::Spacing();
          ImGui::PopID();
        }
      }
      ImGui::EndChild();

      ImGui::SameLine();
      ImGui::BeginChild("##comm_split_right", ImVec2(0.0f, -42.0f), true);
      if (state.selectedCommunity >= 0 &&
          state.selectedCommunity < static_cast<int>(community.templates.size())) {
        const auto& selTpl = community.templates[static_cast<size_t>(state.selectedCommunity)];
        ImGui::TextWrapped("%s", selTpl.title.c_str());
        ImGui::TextDisabled("by %s  |  %s  |  %s",
                            selTpl.authorName.empty() ? "Community" : selTpl.authorName.c_str(),
                            selTpl.license.empty() ? "Unspecified License" : selTpl.license.c_str(),
                            selTpl.category.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("%s", selTpl.summary.c_str());
        ImGui::Spacing();
        ImGui::Text("Preset: %dx%d @ %d FPS", selTpl.defaultWidth, selTpl.defaultHeight, selTpl.defaultFps);
        ImGui::Text("Scene: %d compositions · %d layers%s",
                    selTpl.compositionCount,
                    selTpl.elementCount,
                    selTpl.hasCustomShaders ? " · Custom GLSL Shaders" : "");
        if (selTpl.archiveSize > 0) {
          const double kib = static_cast<double>(selTpl.archiveSize) / 1024.0;
          ImGui::Text("Archive: %.1f KiB", kib);
        }
        if (!selTpl.tags.empty()) {
          std::string tagLine = "Tags: ";
          for (size_t ti = 0; ti < selTpl.tags.size(); ++ti) {
            if (ti > 0) tagLine += ", ";
            tagLine += selTpl.tags[ti];
          }
          ImGui::TextDisabled("%s", tagLine.c_str());
        }
        if (!selTpl.minVersion.empty() &&
            iota::core::isNewerVersion(IOTA_STUDIO_VERSION, selTpl.minVersion)) {
          ImGui::Spacing();
          ImGui::TextColored(ImVec4(0.98f, 0.72f, 0.25f, 1.0f),
                             "Requires Iota Studio v%s+ (running v%s).",
                             selTpl.minVersion.c_str(),
                             IOTA_STUDIO_VERSION);
        }
      } else {
        ImGui::TextDisabled("Select a template to inspect details.");
      }
      ImGui::EndChild();

      const bool canCreate = !community.downloading && state.selectedCommunity >= 0 &&
                             state.selectedCommunity < static_cast<int>(community.templates.size());
      ImGui::BeginDisabled(!canCreate);
      if (ImGui::Button("Create Project##comm")) {
        actions.createCommunityTemplate = true;
        actions.communityTemplateIndex = state.selectedCommunity;
        actions.createAndSaveProject = false;
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Create & Save (.iota)...##comm")) {
        actions.createCommunityTemplate = true;
        actions.communityTemplateIndex = state.selectedCommunity;
        actions.createAndSaveProject = true;
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndDisabled();
      if (community.downloading) {
        ImGui::SameLine();
        ImGui::TextDisabled("Downloading %s...", community.activeDownloadId.c_str());
      }
      ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Current Project")) {
      const std::string curPathStr =
          currentProjectPath.empty() ? "(Unsaved)" : iota::core::pathToUtf8(currentProjectPath);
      ImGui::Text("File: %s%s", curPathStr.c_str(), projectDirty ? " *" : "");
      ImGui::Separator();

      ImGui::InputText("Name", state.curName, sizeof(state.curName));
      ImGui::InputTextMultiline("Notes", state.curNotes, sizeof(state.curNotes), ImVec2(-FLT_MIN, 64.0f));
      ImGui::SetNextItemWidth(110.0f);
      ImGui::InputInt("Preview Width", &state.curWidth);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(110.0f);
      ImGui::InputInt("Preview Height", &state.curHeight);
      ImGui::SameLine();
      ImGui::SetNextItemWidth(90.0f);
      ImGui::InputInt("Target FPS", &state.curFps);
      state.curWidth = std::clamp(state.curWidth, 64, 7680);
      state.curHeight = std::clamp(state.curHeight, 64, 4320);
      state.curFps = std::clamp(state.curFps, 15, 240);

      if (ImGui::Button("Apply Settings")) {
        actions.applyCurrentSettings = true;
      }

      ImGui::Separator();
      ImGui::Text("Linked Audio: %s",
                  project.metadata.audioPath.empty() ? "(None)" : project.metadata.audioPath.c_str());
      ImGui::SameLine();
      if (ImGui::SmallButton("Change Audio...")) {
        actions.requestChangeAudio = true;
      }

      ImGui::Text("Compositions: %zu   |   Bundled Assets: %zu   |   Audio Entries: %zu   |   Keyframes: %zu",
                  project.compositions.size(),
                  project.localAssets.size(),
                  project.metadata.audioAssets.size(),
                  project.desktopTracks.size());

      if (ImGui::Button("Remove Unused Assets")) {
        actions.requestCleanUnusedAssets = true;
      }
      ImGui::Separator();
      if (ImGui::Button("Save")) actions.requestSave = true;
      ImGui::SameLine();
      if (ImGui::Button("Save As (.iota)...")) actions.requestSaveAsIota = true;
      ImGui::SameLine();
      if (ImGui::Button("Export (.viz)...")) actions.requestExportViz = true;
      ImGui::SameLine();
      if (ImGui::Button("Export (.json)...")) actions.requestExportJson = true;

      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }

  ImGui::Separator();
  if (ImGui::Button("Close")) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

}  // namespace iota::studio
