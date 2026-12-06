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

#pragma once

#include "iota/model/scene.hpp"
#include "iota/preset_io/project_manager.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace iota::studio {

struct ProjectManagerModalState {
  char newName[128] = "My Visualizer";
  int selectedTemplate = 0;
  bool selectedIsBundled = false;
  int newWidth = 1280;
  int newHeight = 720;
  int newFps = 60;
  int newEnvModeIdx = 0;      // 0 = 2D Framebuffer, 1 = 360° Cubemap
  int newCubemapSize = 512;   // 256 / 512 / 1024
  char newNotes[512]{};

  char communitySearch[128]{};
  int communityCategoryIdx = 0;
  int selectedCommunity = 0;
  bool focusTemplatesTab = false;
  bool focusCommunityTab = false;
  bool communityAutoRequested = false;

  char curName[128]{};
  char curNotes[512]{};
  int curWidth = 1280;
  int curHeight = 720;
  int curFps = 60;
};

struct CommunityTemplatesView {
  const std::vector<iota::preset_io::CommunityTemplateInfo>& templates;
  bool loading = false;
  bool downloading = false;
  bool fromCache = false;
  std::string statusText;
  std::string errorText;
  std::string activeDownloadId;
};

struct ProjectManagerActions {
  bool openRecentFile = false;
  std::filesystem::path openPath;
  bool openFileDialog = false;

  bool createTemplateProject = false;
  bool createBundledTemplate = false;
  bool createCommunityTemplate = false;
  bool createAndSaveProject = false;
  int bundledTemplateIndex = -1;
  int communityTemplateIndex = -1;
  iota::preset_io::ProjectTemplateKind templateKind = iota::preset_io::ProjectTemplateKind::MinimalCircular;
  bool refreshCommunityCatalog = false;
  bool openSubmitTemplateUrl = false;

  bool applyCurrentSettings = false;
  bool requestChangeAudio = false;
  bool requestCleanUnusedAssets = false;
  bool requestSave = false;
  bool requestSaveAsIota = false;
  bool requestExportViz = false;
  bool requestExportJson = false;
  bool registryModified = false;
};

/// Draws the Project Manager modal dialog (Recent, Templates/New, Community, Current Project).
void renderProjectManagerModal(bool& openRequested,
                               iota::model::Project& project,
                               const std::filesystem::path& currentProjectPath,
                               bool projectDirty,
                               iota::preset_io::ProjectLibrary& library,
                               const std::vector<iota::preset_io::BundledTemplateInfo>& bundledTemplates,
                               const CommunityTemplatesView& community,
                               ProjectManagerModalState& state,
                               ProjectManagerActions& actions);

}  // namespace iota::studio
