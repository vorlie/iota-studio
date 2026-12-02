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

#include "iota/model/keyframes.hpp"
#include "iota/model/scene.hpp"

#include <cstdint>
#include <vector>

namespace iota::studio {

struct TimelinePanelState;
struct TimelineActions;

struct GraphEditorState {
  enum class GraphMode : uint8_t {
    Value = 0,
    Speed = 1,
  };

  enum class GraphDragKind : uint8_t {
    None = 0,
    KeyNode,
    HandleIn,
    HandleOut,
    Marquee,
    PanY,
  };

  struct GraphNodeSnap {
    int trackIdx = -1;
    int keyIdx = -1;
    double initTimeSec = 0.0;
    float initVal = 0.0f;
    float initInSpeed = 0.0f;
    float initOutSpeed = 0.0f;
  };

  GraphMode mode = GraphMode::Value;
  bool autoFitY = true;
  bool fitYRequested = true;
  float yMin = 0.0f;
  float yMax = 1.0f;

  bool openVelocityModal = false;
  bool velocityModalInit = false;
  int velMode = 1;  // 0=Auto, 1=Continuous, 2=Broken
  float velInSpeed = 0.0f;
  float velInInfluencePct = 33.33f;
  float velOutSpeed = 0.0f;
  float velOutInfluencePct = 33.33f;

  GraphDragKind dragKind = GraphDragKind::None;
  int dragTrackIdx = -1;
  int dragKeyIdx = -1;
  float dragStartMouseX = 0.0f;
  float dragStartMouseY = 0.0f;
  float dragInitYMin = 0.0f;
  float dragInitYMax = 1.0f;
  float dragCurMouseX = 0.0f;
  float dragCurMouseY = 0.0f;
  int dragAxisLock = 0;  // 0=none, 1=time-only, 2=value-only
  bool dragMarqueeAdditive = false;
  bool dragMutated = false;
  std::vector<GraphNodeSnap> nodeSnaps;
};

void renderTimelineGraphEditorCanvas(
    iota::model::Project& project,
    const iota::model::Composition& activeComp,
    const std::vector<int>& visibleTrackIndices,
    double compStartSec,
    double compLocalPosSec,
    double compDurSec,
    int targetFps,
    float canvasX0,
    float canvasY0,
    float canvasX1,
    float canvasY1,
    TimelinePanelState& state,
    TimelineActions& actions);

void renderGraphEditorToolbarAndModals(
    iota::model::Project& project,
    const std::vector<int>& visibleTrackIndices,
    TimelinePanelState& state,
    TimelineActions& actions);

}  // namespace iota::studio
