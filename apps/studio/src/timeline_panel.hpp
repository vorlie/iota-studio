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

#include "graph_editor.hpp"
#include "hierarchy_panel.hpp"

#include "iota/audio/audio_engine.hpp"
#include "iota/engine/scene_renderer.hpp"
#include "iota/model/keyframes.hpp"
#include "iota/model/scene.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace iota::studio {

[[nodiscard]] constexpr uint64_t makeTimelineOwnerKey(int compIdx, int elemIdx) noexcept {
  return (static_cast<uint64_t>(static_cast<uint32_t>(compIdx)) << 32) |
         static_cast<uint64_t>(static_cast<uint32_t>(elemIdx));
}

struct TimelinePanelState {
  enum class TimecodeFormat : uint8_t {
    Smpte = 0,
    Seconds = 1,
    Frames = 2,
  };

  struct SelectedKeyRef {
    int trackIdx = -1;
    int keyIdx = -1;
    bool operator==(const SelectedKeyRef&) const noexcept = default;
  };

  struct CopiedKeyframeItem {
    std::string propertyPath;
    iota::model::KeyframeValueType valueType = iota::model::KeyframeValueType::Float;
    double relTimeSec = 0.0;
    iota::model::Keyframe keyframe;
  };

  struct KeyframeClipboard {
    std::vector<CopiedKeyframeItem> items;
  };

  struct LayerRevealState {
    bool expanded = false;
    bool showTransform = false;
    bool onlyAnimated = false;
    std::unordered_set<std::string> pinnedProps;
  };

  struct DragKeySnapshot {
    int trackIdx = -1;
    int keyIdx = -1;
    double initTimeSec = 0.0;
  };

  int activeCompIdx = 0;
  int lastSyncedSelectedCompIdx = 0;
  bool followHierarchyComp = true;

  float headerWidth = 430.0f;
  double viewStartSec = 0.0;
  double pixelsPerSec = 40.0;
  TimecodeFormat timecodeFormat = TimecodeFormat::Smpte;
  bool snapEnabled = true;
  bool snapToFrames = true;
  bool showBeatGrid = false;
  float bpm = 128.0f;
  float beatOffsetSec = 0.0f;
  bool showSpectrumMeter = false;
  bool graphEditorActive = false;
  bool showModesColumn = true;   // F4 toggle: true = Blend Modes, false = Switches (Lock/Shy)
  bool hideShyLayers = false;    // Master Shy switch (hides layers with shy=true)
  char layerSearchFilter[128]{}; // Filter layers in active composition
  bool windowFocused = false;
  bool windowHovered = false;

  GraphEditorState graphEditor;

  std::unordered_map<uint64_t, LayerRevealState> layerReveal;
  std::vector<SelectedKeyRef> selectedKeys;
  int selTrackIdx = -1;
  int selKeyIdx = -1;
  KeyframeClipboard keyframeClipboard;

  enum class DragKind {
    None = 0,
    Playhead,
    ClipBody,
    TrimLeft,
    TrimRight,
    Pan,
    Keyframe,
    KeyframeStretch,
    MarqueeSelect,
    HeaderResize,
    LayerReorder,
    BezierHandle1,
    BezierHandle2,
    WorkAreaLeft,
    WorkAreaRight,
    Marker,
  };

  DragKind dragKind = DragKind::None;
  int dragCompIdx = -1;
  int dragElemIdx = -1;
  int dragTrackIdx = -1;
  int dragKeyIdx = -1;
  float dragStartMouseX = 0.0f;
  float dragStartMouseY = 0.0f;
  float dragInitHeaderWidth = 310.0f;
  double dragInitInSec = 0.0;
  double dragInitOutSec = -1.0;
  double dragInitViewStartSec = 0.0;
  double dragInitKeyTimeSec = 0.0;
  double dragLastSeekSec = -1.0;
  bool dragAltSlip = false;
  bool dragMutated = false;
  std::vector<DragKeySnapshot> dragKeySnapshots;
  double dragStretchAnchorSec = 0.0;
  double dragStretchInitSpanSec = 0.0;
  double dragMinSelectedInitTimeSec = 0.0;

  // Marquee box selection
  float marqueeStartX = 0.0f;
  float marqueeStartY = 0.0f;
  float marqueeCurX = 0.0f;
  float marqueeCurY = 0.0f;
  bool marqueeAdditive = false;

  // Layer drag-to-reorder
  int dragReorderElemIdx = -1;
  int dragReorderDropIdx = -1;
  int dragReorderInsertIdx = -1;
  bool layerClickPendingSelect = false;
  int layerClickElemIdx = -1;

  // Work area & marker editing
  int dragMarkerIdx = -1;
  double dragInitMarkerSec = 0.0;
  bool openMarkerEditPopup = false;
  int editMarkerIdx = -1;
  char markerLabelBuf[128]{};
  int markerColorIdx = 0;

  // Comp tab rename, navigation history & safe delete confirm
  bool openRenameCompPopup = false;
  int renameCompIdx = -1;
  char renameCompBuf[256]{};
  std::vector<std::string> compNavHistory;  // Parent comp IDs pushed when stepping into nested comps
  bool openDeleteCompConfirm = false;
  std::string deleteCompId;
  std::string deleteCompName;
  int deleteCompRefCount = 0;

  // Inline layer rename in timeline header
  bool renamingLayer = false;
  int renameElemIdx = -1;
  bool renameFocusPending = false;
  char renameBuf[256]{};

  // Numeric keyframe edit popover & popups
  bool openKeyEditPopup = false;
  int editKeyTrackIdx = -1;
  int editKeyIdx = -1;
  bool openClearTrackConfirm = false;
  int confirmClearCompIdx = -1;
  int confirmClearElemIdx = -1;
  int confirmClearKeyCount = 0;
  std::string confirmClearPropPath;
  iota::model::KeyframeValue confirmClearBakedVal = 0.0f;
  bool openAddPropPopup = false;
  int addPropElemIdx = -1;
  char addPropFilter[64]{};

  std::vector<iota::audio::WaveformBin> waveformCache;

  [[nodiscard]] bool isKeySelected(int trackIdx, int keyIdx) const noexcept {
    for (const auto& s : selectedKeys) {
      if (s.trackIdx == trackIdx && s.keyIdx == keyIdx) return true;
    }
    return false;
  }

  void syncPrimaryKeyFromSelection() noexcept {
    if (selectedKeys.empty()) {
      selTrackIdx = -1;
      selKeyIdx = -1;
    } else {
      selTrackIdx = selectedKeys.back().trackIdx;
      selKeyIdx = selectedKeys.back().keyIdx;
    }
  }

  void selectSingleKey(int trackIdx, int keyIdx) {
    selectedKeys.clear();
    if (trackIdx >= 0 && keyIdx >= 0) {
      selectedKeys.push_back({trackIdx, keyIdx});
    }
    syncPrimaryKeyFromSelection();
  }

  void clearKeySelection() noexcept {
    selectedKeys.clear();
    selTrackIdx = -1;
    selKeyIdx = -1;
  }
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

  // Unified Layer & Keyframe actions routed through EditorApp
  bool requestCopy = false;
  bool requestCut = false;
  bool requestPaste = false;
  bool requestDuplicate = false;
  bool requestDelete = false;
  bool requestPrecompose = false;
  bool requestSplitLayer = false;

  bool requestCopyKeyframes = false;
  bool requestPasteKeyframes = false;
  bool requestDeleteKeyframes = false;
};

void renderTimelinePanel(iota::model::Project& project,
                         iota::audio::AudioEngine& audio,
                         const iota::engine::RenderFrameStats& frameStats,
                         float& visOffsetMs,
                         HierarchyPanelState& hierarchyState,
                         TimelinePanelState& state,
                         TimelineActions& actions,
                         bool hasLayerClipboard,
                         int targetFps,
                         std::unordered_set<std::string>& separatedVec2Props);

}  // namespace iota::studio
