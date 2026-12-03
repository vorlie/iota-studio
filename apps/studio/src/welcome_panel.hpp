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

#include "docs_panel.hpp"
#include "iota/model/scene.hpp"
#include "iota/preset_io/project_manager.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace iota::studio {

enum class WelcomeTab {
  Welcome = 0,
  Tutorials = 1,
  Resources = 2,
  Shortcuts = 3,
};

struct WelcomePanelState {
  int selectedTutorial = 0;
  bool focusRequested = false;
  int requestedTab = -1;
};

struct WelcomeEditorState {
  bool hasUserAudio = false;
  bool audioPlaying = false;
  bool hasBarsLayer = false;
  bool bloomEnabled = false;
  bool hasSoundKeys = false;
  bool isWebBuild = false;
  bool exportSupported = false;
  bool ffmpegProbed = false;
  bool ffmpegProbing = false;
  bool ffmpegAvailable = false;
  bool hasHardwareEncoders = false;
  std::string encoderSummary;
};

struct WelcomePanelActions {
  bool openProjectFile = false;
  bool openTemplatesModal = false;
  bool openProjectManager = false;
  bool openRecentProject = false;
  std::filesystem::path recentProjectPath;
  bool openAudioFile = false;
  bool togglePlayPause = false;
  bool addBarsLayer = false;
  bool enableBloom = false;
  bool openSoundKeysPanel = false;
  bool openExportModal = false;
  bool requestFfmpegProbe = false;
  bool openDocsTopic = false;
  DocsTopic docsTopic = DocsTopic::QuickStart;
  bool openDocsElement = false;
  iota::model::ElementType docsElement = iota::model::ElementType::SoundKeys;
  std::string openExternalUrl;
  bool showOnStartupChanged = false;
  bool newShowOnStartup = false;
};

/// Draws the floating-first, dockable Welcome Center ("Welcome to Iota Studio").
void renderWelcomePanel(bool& showPanel,
                        WelcomePanelState& state,
                        const WelcomeEditorState& editorState,
                        const std::vector<iota::preset_io::RecentProjectEntry>& recentProjects,
                        bool showOnStartup,
                        WelcomePanelActions& actions);

}  // namespace iota::studio
