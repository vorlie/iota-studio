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

#include "hierarchy_panel.hpp"

#include "iota/audio/audio_engine.hpp"
#include "iota/engine/scene_renderer.hpp"
#include "iota/model/scene.hpp"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace iota::studio {

struct TimelinePanelState {
  int activeCompIdx = 0;
  int lastSyncedSelectedCompIdx = 0;
  bool followHierarchyComp = true;

  double viewStartSec = 0.0;
  double pixelsPerSec = 40.0;
  bool snapEnabled = true;
  bool showBeatGrid = false;
  float bpm = 128.0f;
  float beatOffsetSec = 0.0f;
  bool showSpectrumMeter = false;
  bool showCurveEditor = false;

  std::unordered_set<uint64_t> expandedOwners;
  int selTrackIdx = -1;
  int selKeyIdx = -1;

  enum class DragKind {
    None = 0,
    Playhead,
    ClipBody,
    TrimLeft,
    TrimRight,
    Pan,
    Keyframe,
    BezierHandle1,
    BezierHandle2,
  };

  DragKind dragKind = DragKind::None;
  int dragCompIdx = -1;
  int dragElemIdx = -1;
  int dragTrackIdx = -1;
  int dragKeyIdx = -1;
  float dragStartMouseX = 0.0f;
  double dragInitInSec = 0.0;
  double dragInitOutSec = -1.0;
  double dragInitViewStartSec = 0.0;
  double dragInitKeyTimeSec = 0.0;
  double dragLastSeekSec = -1.0;
  bool dragMutated = false;

  std::vector<iota::audio::WaveformBin> waveformCache;
};

struct TimelineActions {
  bool requestOpenAudio = false;
  bool requestPlayPause = false;
  bool requestStop = false;
  bool requestExport = false;

  bool requestSeek = false;
  double seekTargetSec = 0.0;
  bool seekCommitResetSim = false;

  bool undoSnapshotNeeded = false;
  std::string editLabel;
  bool selectionChanged = false;
  std::string statusMessage;
};

void renderTimelinePanel(iota::model::Project& project,
                         iota::audio::AudioEngine& audio,
                         const iota::engine::RenderFrameStats& frameStats,
                         float& visOffsetMs,
                         HierarchyPanelState& hierarchyState,
                         TimelinePanelState& state,
                         TimelineActions& actions);

}  // namespace iota::studio
