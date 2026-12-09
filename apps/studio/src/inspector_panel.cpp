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

#include "inspector_panel.hpp"

#include "asset_browser_panel.hpp"
#include "iota/core/types.hpp"
#include "iota/model/measured_var.hpp"
#include "iota/model/property_docs.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace iota::studio {

namespace {

bool containsIgnoreCase(std::string_view haystack, std::string_view needle) noexcept {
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

int inputTextStringCallback(ImGuiInputTextCallbackData* data) {
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    auto* str = static_cast<std::string*>(data->UserData);
    str->resize(static_cast<size_t>(data->BufTextLen));
    data->Buf = str->data();
  }
  return 0;
}

bool drawInputTextString(const char* label, std::string& str, bool multiline = false) {
  const ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackResize;
  if (multiline) {
    return ImGui::InputTextMultiline(label,
                                     str.data(),
                                     str.capacity() + 1,
                                     ImVec2(-FLT_MIN, 110.0f),
                                     flags,
                                     inputTextStringCallback,
                                     &str);
  }
  return ImGui::InputText(label,
                          str.data(),
                          str.capacity() + 1,
                          flags,
                          inputTextStringCallback,
                          &str);
}

bool hasSuffixCI(std::string_view text, std::string_view suffix) noexcept {
  if (text.size() < suffix.size()) return false;
  const size_t offset = text.size() - suffix.size();
  for (size_t i = 0; i < suffix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(text[offset + i])) !=
        std::tolower(static_cast<unsigned char>(suffix[i]))) {
      return false;
    }
  }
  return true;
}

bool isShaderFileName(std::string_view name) noexcept {
  return hasSuffixCI(name, ".glsl") ||
         hasSuffixCI(name, ".frag") ||
         hasSuffixCI(name, ".vert") ||
         hasSuffixCI(name, ".fsh") ||
         hasSuffixCI(name, ".vsh") ||
         hasSuffixCI(name, ".fs") ||
         hasSuffixCI(name, ".vs");
}

void drawPropertyTooltip(iota::model::ElementType ownerType,
                         const std::string& rawKey,
                         const std::optional<std::string>& presetHint,
                         const iota::model::ParsedTypeSpec* spec) {
  const auto* doc = iota::model::findPropertyDoc(ownerType, rawKey);
  const std::string displayName = iota::model::formatPropertyDisplayName(ownerType, rawKey);

  ImGui::BeginTooltip();
  ImGui::PushTextWrapPos(360.0f);

  if (doc != nullptr && !doc->unit.empty()) {
    ImGui::Text("%s  (%.*s)",
                displayName.c_str(),
                static_cast<int>(doc->unit.size()),
                doc->unit.data());
  } else {
    ImGui::TextUnformatted(displayName.c_str());
  }

  if (doc != nullptr && !doc->summary.empty()) {
    ImGui::Separator();
    ImGui::TextWrapped("%.*s", static_cast<int>(doc->summary.size()), doc->summary.data());
  }
  if (doc != nullptr && !doc->usage.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f),
                       "%.*s",
                       static_cast<int>(doc->usage.size()),
                       doc->usage.data());
  }
  if (presetHint.has_value() && !presetHint->empty()) {
    ImGui::Spacing();
    ImGui::TextDisabled("Preset hint: %s", presetHint->c_str());
  }

  ImGui::Separator();
  if (spec != nullptr && spec->hasBounds) {
    ImGui::TextDisabled("Key: %s   |   Range: %.4g .. %.4g", rawKey.c_str(), spec->minVal, spec->maxVal);
  } else {
    ImGui::TextDisabled("Key: %s", rawKey.c_str());
  }

  ImGui::PopTextWrapPos();
  ImGui::EndTooltip();
}

void drawSimpleDocTooltip(std::string_view title,
                          std::string_view summary,
                          std::string_view extraLabel = {},
                          std::string_view extraText = {}) {
  ImGui::BeginTooltip();
  ImGui::PushTextWrapPos(340.0f);
  ImGui::Text("%.*s", static_cast<int>(title.size()), title.data());
  if (!summary.empty()) {
    ImGui::Separator();
    ImGui::TextWrapped("%.*s", static_cast<int>(summary.size()), summary.data());
  }
  if (!extraText.empty()) {
    ImGui::Spacing();
    if (!extraLabel.empty()) {
      ImGui::TextDisabled("%.*s: %.*s",
                          static_cast<int>(extraLabel.size()),
                          extraLabel.data(),
                          static_cast<int>(extraText.size()),
                          extraText.data());
    } else {
      ImGui::TextDisabled("%.*s", static_cast<int>(extraText.size()), extraText.data());
    }
  }
  ImGui::PopTextWrapPos();
  ImGui::EndTooltip();
}

std::string makeSepDimKey(int compIdx, int elemIdx, std::string_view propPath) {
  std::string out = std::to_string(compIdx) + ":" + std::to_string(elemIdx) + ":";
  out.reserve(out.size() + propPath.size());
  for (char c : propPath) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

bool isPropSeparated(const InspectorActions& actions, const std::string& propPath) {
  if (actions.desktopTracks != nullptr) {
    if (const auto* tx = iota::model::findKeyframeTrack(
            *actions.desktopTracks, actions.ownerCompIdx, actions.ownerElemIdx, propPath + ".x");
        tx != nullptr && !tx->keyframes.empty()) {
      return true;
    }
    if (const auto* ty = iota::model::findKeyframeTrack(
            *actions.desktopTracks, actions.ownerCompIdx, actions.ownerElemIdx, propPath + ".y");
        ty != nullptr && !ty->keyframes.empty()) {
      return true;
    }
  }
  if (actions.separatedVec2Props != nullptr) {
    return actions.separatedVec2Props->count(
               makeSepDimKey(actions.ownerCompIdx, actions.ownerElemIdx, propPath)) > 0;
  }
  return false;
}

struct InspectorClearConfirmState {
  bool requestOpen = false;
  std::string propPath;
  std::string label;
  int keyCount = 0;
  iota::model::KeyframeValue bakedValue = 0.0f;
  iota::model::KeyframeValueType valueType = iota::model::KeyframeValueType::Float;
};

InspectorClearConfirmState& getClearConfirmState() noexcept {
  static InspectorClearConfirmState s;
  return s;
}

void drawTableLabelCell(iota::model::ElementType ownerType,
                        const std::string& rawKey,
                        const std::optional<std::string>& presetHint,
                        const iota::model::ParsedTypeSpec* spec,
                        InspectorActions& actions,
                        int depth,
                        bool highlightAnimated = false,
                        bool canSeparateDims = false,
                        bool isSeparated = false,
                        std::string_view sepPropPath = {}) {
  ImGui::TableSetColumnIndex(0);
  if (depth > 0) {
    ImGui::Indent(static_cast<float>(depth) * 10.0f);
  }
  ImGui::AlignTextToFramePadding();
  const std::string label = actions.showRawPropertyKeys
                                ? rawKey
                                : iota::model::formatPropertyDisplayName(ownerType, rawKey);
  if (highlightAnimated) {
    ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "%s", label.c_str());
  } else {
    ImGui::TextUnformatted(label.c_str());
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    drawPropertyTooltip(ownerType, rawKey, presetHint, spec);
  }
  if (canSeparateDims && ImGui::BeginPopupContextItem("##dim_ctx")) {
    if (ImGui::MenuItem(isSeparated ? "Combine Dimensions" : "Separate Dimensions")) {
      actions.separateDimProp = std::string(sepPropPath);
      actions.separateDimEnable = !isSeparated;
    }
    ImGui::EndPopup();
  }
  if (depth > 0) {
    ImGui::Unindent(static_cast<float>(depth) * 10.0f);
  }
}

void drawSubLabelCell(const char* label,
                      std::string_view tooltipTitle,
                      std::string_view tooltipBody,
                      int depth,
                      bool highlightAnimated = false) {
  ImGui::TableSetColumnIndex(0);
  if (depth > 0) {
    ImGui::Indent(static_cast<float>(depth) * 10.0f);
  }
  ImGui::AlignTextToFramePadding();
  if (highlightAnimated) {
    ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "%s", label);
  } else {
    ImGui::TextUnformatted(label);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    drawSimpleDocTooltip(tooltipTitle, tooltipBody);
  }
  if (depth > 0) {
    ImGui::Unindent(static_cast<float>(depth) * 10.0f);
  }
}

bool drawTableTreeLabelCell(iota::model::ElementType ownerType,
                            const std::string& rawKey,
                            const std::optional<std::string>& presetHint,
                            const iota::model::ParsedTypeSpec* spec,
                            InspectorActions& actions,
                            int depth,
                            bool defaultOpen,
                            bool highlightAnimated = false,
                            bool canSeparateDims = false,
                            bool isSeparated = false,
                            std::string_view sepPropPath = {}) {
  ImGui::TableSetColumnIndex(0);
  if (depth > 0) {
    ImGui::Indent(static_cast<float>(depth) * 10.0f);
  }
  ImGui::AlignTextToFramePadding();
  const ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                   ImGuiTreeNodeFlags_SpanAvailWidth |
                                   (defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
  const std::string label = actions.showRawPropertyKeys
                                ? rawKey
                                : iota::model::formatPropertyDisplayName(ownerType, rawKey);
  if (highlightAnimated) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
  }
  const bool open = ImGui::TreeNodeEx("##tree", flags, "%s", label.c_str());
  if (highlightAnimated) {
    ImGui::PopStyleColor();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    drawPropertyTooltip(ownerType, rawKey, presetHint, spec);
  }
  if (canSeparateDims && ImGui::BeginPopupContextItem("##dim_ctx")) {
    if (ImGui::MenuItem(isSeparated ? "Combine Dimensions" : "Separate Dimensions")) {
      actions.separateDimProp = std::string(sepPropPath);
      actions.separateDimEnable = !isSeparated;
    }
    ImGui::EndPopup();
  }
  if (depth > 0) {
    ImGui::Unindent(static_cast<float>(depth) * 10.0f);
  }
  return open;
}

bool entryMatchesFilter(iota::model::ElementType ownerType,
                        const std::string& key,
                        const iota::model::PropertyEntry& entry,
                        std::string_view filter) {
  if (filter.empty()) return true;
  if (containsIgnoreCase(key, filter)) return true;
  const std::string disp = iota::model::formatPropertyDisplayName(ownerType, key);
  if (containsIgnoreCase(disp, filter)) return true;
  if (const auto* doc = iota::model::findPropertyDoc(ownerType, key)) {
    if (containsIgnoreCase(doc->summary, filter) || containsIgnoreCase(doc->usage, filter)) {
      return true;
    }
  }
  for (const auto& ch : entry.children) {
    if (entryMatchesFilter(ownerType, ch.key, ch.entry, filter)) {
      return true;
    }
  }
  return false;
}

void drawMVarModeTooltip(std::string_view mode) {
  if (const auto* doc = iota::model::findMVarModeDoc(mode)) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(340.0f);
    ImGui::Text("%.*s", static_cast<int>(doc->displayName.size()), doc->displayName.data());
    ImGui::Separator();
    ImGui::TextWrapped("%.*s", static_cast<int>(doc->summary.size()), doc->summary.data());
    ImGui::Spacing();
    ImGui::TextDisabled("Scale A: %.*s", static_cast<int>(doc->paramA.size()), doc->paramA.data());
    ImGui::TextDisabled("Param B: %.*s", static_cast<int>(doc->paramB.size()), doc->paramB.data());
    ImGui::TextDisabled("Mode ID: %.*s", static_cast<int>(doc->mode.size()), doc->mode.data());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

void renderMVarSlotsEditor(iota::model::MVariableFloat& mvar,
                           bool isVec2,
                           float minB,
                           float maxB,
                           int depth,
                           InspectorActions& actions) {
  const auto& modes = iota::model::allMeasureWhatModes();
  const auto& style = ImGui::GetStyle();
  const float removeBtnW = ImGui::CalcTextSize("X").x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
  int removeIdx = -1;

  for (int i = 0; i < static_cast<int>(mvar.slots.size()); ++i) {
    auto& slot = mvar.slots[static_cast<size_t>(i)];
    ImGui::PushID(i);

    ImGui::TableNextRow();
    const std::string slotLabel = "Signal Slot " + std::to_string(i + 1);
    drawSubLabelCell(slotLabel.c_str(),
                     slotLabel,
                     "Selects the audio/time driver added into this property's modulation sum.",
                     depth);
    ImGui::TableSetColumnIndex(1);
    const bool canRemove = (mvar.slots.size() > 1);
    const float comboW = canRemove
                             ? std::max(40.0f, ImGui::GetContentRegionAvail().x - removeBtnW)
                             : -FLT_MIN;
    ImGui::SetNextItemWidth(comboW);
    if (ImGui::BeginCombo("##mode", slot.measureWhat.c_str())) {
      for (std::string_view m : modes) {
        const bool selected = (slot.measureWhat == m);
        std::string itemStr(m);
        if (ImGui::Selectable(itemStr.c_str(), selected)) {
          slot.measureWhat = itemStr;
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Change Measure Mode";
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          drawMVarModeTooltip(m);
        }
        if (selected) ImGui::SetItemDefaultFocus();
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      drawMVarModeTooltip(slot.measureWhat);
    }
    if (canRemove) {
      ImGui::SameLine();
      if (ImGui::SmallButton("X")) {
        removeIdx = i;
      }
    }

    if (slot.measureWhat != "Nothing") {
      const auto* modeDoc = iota::model::findMVarModeDoc(slot.measureWhat);
      if (isVec2) {
        ImGui::TableNextRow();
        drawSubLabelCell("Amount (X, Y)",
                         "Amount (X, Y)",
                         modeDoc ? modeDoc->summary
                                 : "Horizontal (X) and vertical (Y) modulation weights for this signal.",
                         depth + 1);
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        float ab[2] = {slot.a, slot.b};
        const bool edited = actions.preciseNumericInputs
                                ? ImGui::InputFloat2("##xy", ab, "%.6g")
                                : ImGui::DragFloat2("##xy", ab, 0.01f, minB, maxB);
        if (edited) {
          slot.a = ab[0];
          slot.b = ab[1];
          actions.modified = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Adjust MVar";
        }
      } else {
        ImGui::TableNextRow();
        drawSubLabelCell("Scale A",
                         "Scale A",
                         modeDoc ? modeDoc->paramA
                                 : "Primary amplitude scale factor for the selected signal.",
                         depth + 1);
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool editedA = actions.preciseNumericInputs
                                 ? ImGui::InputFloat("##a", &slot.a, 0.0f, 0.0f, "%.6g")
                                 : ImGui::DragFloat("##a", &slot.a, 0.01f, minB, maxB);
        if (editedA) {
          actions.modified = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Adjust MVar";
        }

        ImGui::TableNextRow();
        drawSubLabelCell("Param B",
                         "Param B",
                         modeDoc ? modeDoc->paramB
                                 : "Secondary frequency/speed parameter depending on Signal Source.",
                         depth + 1);
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool editedB = actions.preciseNumericInputs
                                 ? ImGui::InputFloat("##b", &slot.b, 0.0f, 0.0f, "%.6g")
                                 : ImGui::DragFloat("##b", &slot.b, 0.01f, -10.0f, 10.0f);
        if (editedB) {
          actions.modified = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Adjust MVar";
        }
      }
    }
    ImGui::PopID();
  }

  if (removeIdx >= 0) {
    mvar.slots.erase(mvar.slots.begin() + removeIdx);
    actions.modified = true;
    actions.undoSnapshotNeeded = true;
    actions.editLabel = "Remove MVar Slot";
  }

  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::TableSetColumnIndex(1);
  if (ImGui::SmallButton("+ Add Slot")) {
    mvar.slots.push_back({"Constant", 0.5f, 0.5f});
    actions.modified = true;
    actions.undoSnapshotNeeded = true;
    actions.editLabel = "Add MVar Slot";
  }
}

const iota::model::KeyframeTrack* findArmedTrack(const std::string& propPath,
                                                 const InspectorActions& actions) noexcept {
  if (actions.desktopTracks == nullptr) return nullptr;
  const auto* tr = iota::model::findKeyframeTrack(
      *actions.desktopTracks, actions.ownerCompIdx, actions.ownerElemIdx, propPath);
  if (tr != nullptr && !tr->keyframes.empty()) {
    return tr;
  }
  return nullptr;
}

void drawStopwatchAndKeyNav(const std::string& propPath,
                            const std::string& displayLabel,
                            const iota::model::KeyframeValue& curVal,
                            iota::model::KeyframeValueType valType,
                            InspectorActions& actions) {
  const auto* tr = findArmedTrack(propPath, actions);
  const bool hasTrack = (tr != nullptr);
  const double tol = iota::model::keyframeTimeToleranceForFps(actions.targetFps);
  const bool onKey = hasTrack && (iota::model::findKeyframeIndexAtTime(*tr, actions.currentLocalTimeSec, tol) >= 0);

  ImGui::PushID(propPath.c_str());
  const float btnH = ImGui::GetFrameHeight();
  const float swSize = std::max(18.0f, btnH);

  // Stopwatch toggle button (custom vector icon)
  const ImVec2 swPos = ImGui::GetCursorScreenPos();
  const bool swClicked = ImGui::InvisibleButton("##sw", ImVec2(swSize, swSize));
  const bool swHovered = ImGui::IsItemHovered();
  {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(swPos.x + swSize * 0.5f, swPos.y + swSize * 0.54f);
    const float r = swSize * 0.31f;
    if (swHovered) {
      dl->AddRectFilled(swPos, ImVec2(swPos.x + swSize, swPos.y + swSize), IM_COL32(60, 74, 96, 130), 3.0f);
    }
    const ImU32 col = hasTrack
                          ? (swHovered ? IM_COL32(120, 230, 255, 255) : IM_COL32(65, 195, 245, 255))
                          : (swHovered ? IM_COL32(210, 220, 235, 235) : IM_COL32(138, 148, 165, 210));
    dl->AddCircle(c, r, col, 16, hasTrack ? 1.8f : 1.3f);
    dl->AddLine(ImVec2(c.x - r * 0.45f, c.y - r - 2.0f), ImVec2(c.x + r * 0.45f, c.y - r - 2.0f), col, 1.5f);
    dl->AddLine(c, ImVec2(c.x + r * 0.48f, c.y - r * 0.48f), col, 1.5f);
    dl->AddLine(c, ImVec2(c.x, c.y - r * 0.65f), col, 1.2f);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("%s", hasTrack ? "Toggle Stopwatch Off (clear all keyframes)"
                                     : "Time-Vary Stopwatch (arm keyframe animation)");
  }
  if (swClicked) {
    if (!hasTrack) {
      actions.armStopwatchProp = propPath;
      actions.disarmStopwatch = false;
      actions.keyframeActionValue = curVal;
      actions.keyframeActionType = valType;
    } else if (tr->keyframes.size() <= 1) {
      actions.armStopwatchProp = propPath;
      actions.disarmStopwatch = true;
      actions.keyframeActionValue = curVal;
      actions.keyframeActionType = valType;
    } else {
      auto& st = getClearConfirmState();
      st.requestOpen = true;
      st.propPath = propPath;
      st.label = displayLabel;
      st.keyCount = static_cast<int>(tr->keyframes.size());
      st.bakedValue = curVal;
      st.valueType = valType;
    }
  }

  if (hasTrack) {
    const auto prevT = iota::model::findPrevKeyframeTime(
        *actions.desktopTracks, actions.ownerCompIdx, actions.ownerElemIdx, propPath, actions.currentLocalTimeSec, tol * 0.5);
    const auto nextT = iota::model::findNextKeyframeTime(
        *actions.desktopTracks, actions.ownerCompIdx, actions.ownerElemIdx, propPath, actions.currentLocalTimeSec, tol * 0.5);

    ImGui::SameLine(0.0f, 1.0f);
    ImGui::BeginDisabled(!prevT.has_value());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 2.0f));
    if (ImGui::Button("<##pk")) {
      actions.requestSeek = true;
      actions.seekTargetLocalSec = *prevT;
    }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Previous keyframe");
    }

    ImGui::SameLine(0.0f, 1.0f);
    const ImVec2 kPos = ImGui::GetCursorScreenPos();
    const bool kClicked = ImGui::InvisibleButton("##kf_dia", ImVec2(swSize * 0.85f, swSize));
    const bool kHovered = ImGui::IsItemHovered();
    {
      ImDrawList* dl = ImGui::GetWindowDrawList();
      const ImVec2 c(kPos.x + swSize * 0.425f, kPos.y + swSize * 0.5f);
      const float r = swSize * 0.24f;
      if (kHovered) {
        dl->AddRectFilled(kPos, ImVec2(kPos.x + swSize * 0.85f, kPos.y + swSize), IM_COL32(60, 74, 96, 130), 3.0f);
      }
      if (onKey) {
        dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                          ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                          IM_COL32(75, 210, 255, 255));
        dl->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                    ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                    IM_COL32(230, 250, 255, 255), 1.0f);
      } else {
        dl->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y),
                    ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                    kHovered ? IM_COL32(250, 220, 120, 255) : IM_COL32(220, 185, 75, 225), 1.4f);
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("%s", onKey ? "Remove keyframe at playhead" : "Add keyframe at playhead");
    }
    if (kClicked) {
      actions.toggleKeyProp = propPath;
      actions.removeKeyAtPlayhead = onKey;
      actions.keyframeActionValue = curVal;
      actions.keyframeActionType = valType;
    }

    ImGui::SameLine(0.0f, 1.0f);
    ImGui::BeginDisabled(!nextT.has_value());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3.0f, 2.0f));
    if (ImGui::Button(">##nk")) {
      actions.requestSeek = true;
      actions.seekTargetLocalSec = *nextT;
    }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Next keyframe");
    }
  }
  ImGui::PopID();
}

float calcStopwatchControlsWidth(bool hasTrack) noexcept {
  const auto& style = ImGui::GetStyle();
  const float swSize = std::max(18.0f, ImGui::GetFrameHeight());
  if (!hasTrack) {
    return swSize + style.ItemSpacing.x;
  }
  const float arrowW = ImGui::CalcTextSize("<").x + 6.0f;
  const float diaW = swSize * 0.85f;
  return swSize + 2.0f * arrowW + diaW + 4.0f + style.ItemSpacing.x;
}

float extractFloatVal(const iota::model::KeyframeValue& val, float fallback = 0.0f) noexcept {
  if (const auto* f = std::get_if<float>(&val)) return *f;
  if (const auto* i = std::get_if<int64_t>(&val)) return static_cast<float>(*i);
  if (const auto* b = std::get_if<bool>(&val)) return *b ? 1.0f : 0.0f;
  return fallback;
}

int extractIntVal(const iota::model::KeyframeValue& val, int fallback = 0) noexcept {
  if (const auto* i = std::get_if<int64_t>(&val)) return static_cast<int>(*i);
  if (const auto* f = std::get_if<float>(&val)) return static_cast<int>(std::llround(*f));
  if (const auto* b = std::get_if<bool>(&val)) return *b ? 1 : 0;
  return fallback;
}

bool extractBoolVal(const iota::model::KeyframeValue& val, bool fallback = false) noexcept {
  if (const auto* b = std::get_if<bool>(&val)) return *b;
  if (const auto* i = std::get_if<int64_t>(&val)) return *i != 0;
  if (const auto* f = std::get_if<float>(&val)) return *f >= 0.5f;
  return fallback;
}

iota::core::Vec2 extractVec2Val(const iota::model::KeyframeValue& val, iota::core::Vec2 fallback = {}) noexcept {
  if (const auto* v2 = std::get_if<iota::core::Vec2>(&val)) return *v2;
  if (const auto* f = std::get_if<float>(&val)) return {*f, *f};
  return fallback;
}

void renderPropertyEntry(iota::model::ElementType ownerType,
                         const std::string& key,
                         iota::model::PropertyEntry& entry,
                         InspectorActions& actions,
                         int depth = 0,
                         std::string_view fullPath = {}) {
  const auto spec = iota::model::parseTypeTag(entry.typeTag);
  using iota::model::PropertyTypeTag;

  if (spec.tag == PropertyTypeTag::HiddenInt && !actions.showHiddenProperties) {
    return;
  }

  const std::string propPath = fullPath.empty() ? key : std::string(fullPath);
  const std::string displayLabel = actions.showRawPropertyKeys
                                       ? key
                                       : iota::model::formatPropertyDisplayName(ownerType, key);
  ImGui::PushID(key.c_str());

  auto markDeactivated = [&](const char* opName) {
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      actions.undoSnapshotNeeded = true;
      actions.editLabel = std::string(opName) + " " +
                          iota::model::formatPropertyDisplayName(ownerType, key);
    }
  };

  auto renderSepAxisRow = [&](const char* axisSuffix, const char* axisLabel, float& staticAxisVal,
                              float lo, float hi, bool isMVarAxis, iota::model::MVariableFloat* parentMVar = nullptr) {
    const std::string axisPath = propPath + axisSuffix;
    const auto* axisTr = findArmedTrack(axisPath, actions);
    const bool axisArmed = (axisTr != nullptr);
    float fv = staticAxisVal;
    if (axisArmed) {
      fv = extractFloatVal(iota::model::evaluateKeyframeTrack(*axisTr, actions.currentLocalTimeSec), staticAxisVal);
    }

    ImGui::PushID(axisSuffix);
    ImGui::TableNextRow();
    const std::string rowLbl = displayLabel + " " + axisLabel;
    drawSubLabelCell(rowLbl.c_str(), rowLbl, "Separated axis dimension (right-click parent label to combine).", depth + 1, axisArmed);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - calcStopwatchControlsWidth(axisArmed)));
    if (axisArmed) {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
    }
    const bool edited = actions.preciseNumericInputs
                            ? ImGui::InputFloat("##v", &fv, 0.0f, 0.0f, "%.6g")
                            : ImGui::DragFloat("##v", &fv, 0.005f, lo, hi, "%.3f");
    if (axisArmed) {
      ImGui::PopStyleColor();
    }
    if (edited) {
      if (axisArmed) {
        actions.autoKeyProp = axisPath;
        actions.keyframeActionValue = fv;
        actions.keyframeActionType = iota::model::KeyframeValueType::Float;
      } else {
        staticAxisVal = fv;
        if (isMVarAxis && parentMVar != nullptr) {
          bool updated = false;
          for (auto& sl : parentMVar->slots) {
            if (sl.measureWhat == "Constant") {
              if (axisSuffix[1] == 'x') sl.a = fv;
              else sl.b = fv;
              updated = true;
              break;
            }
          }
          if (!updated) {
            iota::model::MeasuredVar mvSlot{"Constant", 0.0f, 0.0f};
            if (axisSuffix[1] == 'x') mvSlot.a = fv;
            else mvSlot.b = fv;
            parentMVar->slots.insert(parentMVar->slots.begin(), mvSlot);
          }
          entry.value = iota::model::formatMVarString(*parentMVar);
        }
      }
      actions.modified = true;
    }
    markDeactivated(axisArmed ? "Keyframe" : "Edit");
    ImGui::SameLine();
    drawStopwatchAndKeyNav(axisPath, rowLbl, fv, iota::model::KeyframeValueType::Float, actions);
    ImGui::PopID();
  };

  switch (spec.tag) {
    case PropertyTypeTag::Bool:
    case PropertyTypeTag::ProBool: {
      const auto* tr = findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      bool v = false;
      if (armed) {
        v = extractBoolVal(iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec), false);
      } else {
        if (const auto* b = std::get_if<bool>(&entry.value)) v = *b;
        else if (const auto* iv = std::get_if<int64_t>(&entry.value)) v = (*iv != 0);
      }
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, armed);
      ImGui::TableSetColumnIndex(1);
      if (armed) ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
      if (ImGui::Checkbox("##v", &v)) {
        if (armed) {
          actions.autoKeyProp = propPath;
          actions.keyframeActionValue = v;
          actions.keyframeActionType = iota::model::KeyframeValueType::Bool;
        } else {
          if (std::holds_alternative<bool>(entry.value)) {
            entry.value = v;
          } else {
            entry.value = static_cast<int64_t>(v ? 1 : 0);
          }
        }
        actions.modified = true;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Toggle " + displayLabel;
      }
      if (armed) ImGui::PopStyleColor();
      ImGui::SameLine();
      drawStopwatchAndKeyNav(propPath, displayLabel, v, iota::model::KeyframeValueType::Bool, actions);
      break;
    }

    case PropertyTypeTag::Int:
    case PropertyTypeTag::HiddenInt: {
      const auto* tr = findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      int iv = 0;
      if (armed) {
        iv = extractIntVal(iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec), 0);
      } else {
        if (const auto* p = std::get_if<int64_t>(&entry.value)) iv = static_cast<int>(*p);
        else if (const auto* d = std::get_if<double>(&entry.value)) iv = static_cast<int>(*d);
      }
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, armed);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - calcStopwatchControlsWidth(armed)));
      const int minI = spec.hasBounds ? static_cast<int>(spec.minVal) : -10000;
      const int maxI = spec.hasBounds ? static_cast<int>(spec.maxVal) : 10000;
      if (armed) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
      bool edited = false;
      if (actions.preciseNumericInputs) {
        const int step = (ImGui::GetContentRegionAvail().x >= 130.0f) ? 1 : 0;
        edited = ImGui::InputInt("##v", &iv, step, step * 10);
      } else {
        edited = spec.hasBounds
                     ? ImGui::SliderInt("##v", &iv, minI, maxI)
                     : ImGui::DragInt("##v", &iv);
      }
      if (armed) ImGui::PopStyleColor();
      if (edited) {
        if (armed) {
          actions.autoKeyProp = propPath;
          actions.keyframeActionValue = static_cast<int64_t>(iv);
          actions.keyframeActionType = iota::model::KeyframeValueType::Int;
        } else {
          entry.value = static_cast<int64_t>(iv);
        }
        actions.modified = true;
      }
      markDeactivated(armed ? "Keyframe" : "Edit");
      ImGui::SameLine();
      drawStopwatchAndKeyNav(propPath, displayLabel, static_cast<int64_t>(iv), iota::model::KeyframeValueType::Int, actions);
      break;
    }

    case PropertyTypeTag::Float: {
      const auto* tr = findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      float fv = 0.0f;
      if (armed) {
        fv = extractFloatVal(iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec), 0.0f);
      } else {
        if (const auto* d = std::get_if<double>(&entry.value)) fv = static_cast<float>(*d);
        else if (const auto* p = std::get_if<int64_t>(&entry.value)) fv = static_cast<float>(*p);
      }
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, armed);
      ImGui::TableSetColumnIndex(1);
      const float lo = spec.hasBounds ? spec.minVal : -1000.0f;
      const float hi = spec.hasBounds ? spec.maxVal : 1000.0f;

      ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - calcStopwatchControlsWidth(armed)));
      if (armed) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
      const bool edited = actions.preciseNumericInputs
                              ? ImGui::InputFloat("##v", &fv, 0.0f, 0.0f, "%.6g")
                              : (spec.hasBounds ? ImGui::SliderFloat("##v", &fv, lo, hi, "%.3f")
                                                : ImGui::DragFloat("##v", &fv, 0.01f));
      if (armed) ImGui::PopStyleColor();
      if (edited) {
        if (armed) {
          actions.autoKeyProp = propPath;
          actions.keyframeActionValue = fv;
          actions.keyframeActionType = iota::model::KeyframeValueType::Float;
        } else {
          entry.value = static_cast<double>(fv);
        }
        actions.modified = true;
      }
      markDeactivated(armed ? "Keyframe" : "Edit");
      ImGui::SameLine();
      drawStopwatchAndKeyNav(propPath, displayLabel, fv, iota::model::KeyframeValueType::Float, actions);
      break;
    }

    case PropertyTypeTag::Vec2f: {
      std::string* sv = std::get_if<std::string>(&entry.value);
      iota::core::Vec2 vec = sv ? iota::core::parseF2(*sv).value_or(iota::core::Vec2{}) : iota::core::Vec2{};
      const bool separated = isPropSeparated(actions, propPath);
      const float lo = spec.hasBounds ? spec.minVal : -10.0f;
      const float hi = spec.hasBounds ? spec.maxVal : 10.0f;

      if (separated) {
        const auto* tx = findArmedTrack(propPath + ".x", actions);
        const auto* ty = findArmedTrack(propPath + ".y", actions);
        const bool anyDimArmed = (tx != nullptr || ty != nullptr);
        ImGui::TableNextRow();
        drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, anyDimArmed, true, true, propPath);
        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("Separated (X / Y)");

        float sx = vec.x;
        float sy = vec.y;
        renderSepAxisRow(".x", "X", sx, lo, hi, false);
        renderSepAxisRow(".y", "Y", sy, lo, hi, false);
        if (sx != vec.x || sy != vec.y) {
          entry.value = iota::core::formatF2({sx, sy});
        }
        break;
      }

      const auto* tr = findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      if (armed) {
        vec = extractVec2Val(iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec), vec);
      }
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, armed, true, false, propPath);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - calcStopwatchControlsWidth(armed)));
      float arr[2] = {vec.x, vec.y};
      if (armed) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
      const bool edited = actions.preciseNumericInputs
                              ? ImGui::InputFloat2("##v", arr, "%.6g")
                              : ImGui::DragFloat2("##v", arr, 0.005f, lo, hi, "%.3f");
      if (armed) ImGui::PopStyleColor();
      if (edited) {
        if (armed) {
          actions.autoKeyProp = propPath;
          actions.keyframeActionValue = iota::core::Vec2{arr[0], arr[1]};
          actions.keyframeActionType = iota::model::KeyframeValueType::Vec2;
        } else {
          entry.value = iota::core::formatF2({arr[0], arr[1]});
        }
        actions.modified = true;
      }
      markDeactivated(armed ? "Keyframe" : "Edit");
      ImGui::SameLine();
      drawStopwatchAndKeyNav(propPath, displayLabel, iota::core::Vec2{arr[0], arr[1]},
                             iota::model::KeyframeValueType::Vec2, actions);
      break;
    }

    case PropertyTypeTag::MVarFloat:
    case PropertyTypeTag::MVarVec2f: {
      const bool isV2 = (spec.tag == PropertyTypeTag::MVarVec2f);
      const bool separated = isV2 && isPropSeparated(actions, propPath);
      const auto* tr = separated ? nullptr : findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      const auto* tx = separated ? findArmedTrack(propPath + ".x", actions) : nullptr;
      const auto* ty = separated ? findArmedTrack(propPath + ".y", actions) : nullptr;
      const bool anyArmed = armed || (tx != nullptr) || (ty != nullptr);

      ImGui::TableNextRow();
      const bool open = drawTableTreeLabelCell(
          ownerType, key, entry.hint, &spec, actions, depth, false, anyArmed, isV2, separated, propPath);
      ImGui::TableSetColumnIndex(1);
      std::string* sv = std::get_if<std::string>(&entry.value);
      auto mvar = sv ? iota::model::parseMVarString(*sv) : iota::model::MVariableFloat{};

      iota::core::Vec2 curV2{0.0f, 0.0f};
      float curF = 0.0f;
      for (const auto& sl : mvar.slots) {
        if (sl.measureWhat == "Constant") {
          curV2 = {sl.a, sl.b};
          curF = sl.a;
          break;
        }
      }
      if (armed) {
        const auto liveVal = iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec);
        if (isV2) {
          curV2 = extractVec2Val(liveVal, curV2);
        } else {
          curF = extractFloatVal(liveVal, curF);
        }
      }

      if (separated) {
        ImGui::TextDisabled("Separated (X / Y)");
      } else {
        if (!mvar.slots.empty()) {
          if (armed) {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "%s (%zu slot%s)",
                               mvar.slots[0].measureWhat.c_str(),
                               mvar.slots.size(),
                               mvar.slots.size() == 1 ? "" : "s");
          } else {
            ImGui::TextDisabled("%s (%zu slot%s)",
                                mvar.slots[0].measureWhat.c_str(),
                                mvar.slots.size(),
                                mvar.slots.size() == 1 ? "" : "s");
          }
        } else {
          ImGui::TextDisabled("0 slots");
        }
        ImGui::SameLine();
        if (isV2) {
          drawStopwatchAndKeyNav(propPath, displayLabel, curV2, iota::model::KeyframeValueType::Vec2, actions);
        } else {
          drawStopwatchAndKeyNav(propPath, displayLabel, curF, iota::model::KeyframeValueType::Float, actions);
        }
      }

      const float lo = spec.hasBounds ? spec.minVal : -5.0f;
      const float hi = spec.hasBounds ? spec.maxVal : 5.0f;
      if (separated) {
        float sx = curV2.x;
        float sy = curV2.y;
        renderSepAxisRow(".x", "X", sx, lo, hi, true, &mvar);
        renderSepAxisRow(".y", "Y", sy, lo, hi, true, &mvar);
      }

      if (open) {
        auto mvarDisplay = mvar;
        if (armed) {
          bool replacedConst = false;
          for (auto& sl : mvarDisplay.slots) {
            if (sl.measureWhat == "Constant") {
              if (isV2) { sl.a = curV2.x; sl.b = curV2.y; }
              else { sl.a = curF; sl.b = curF; }
              replacedConst = true;
              break;
            }
          }
          if (!replacedConst) {
            if (isV2) mvarDisplay.slots.insert(mvarDisplay.slots.begin(), {"Constant", curV2.x, curV2.y});
            else mvarDisplay.slots.insert(mvarDisplay.slots.begin(), {"Constant", curF, curF});
          }
        }
        const bool prevMod = actions.modified;
        actions.modified = false;
        renderMVarSlotsEditor(mvarDisplay, isV2, lo, hi, depth + 1, actions);
        if (actions.modified) {
          if (armed) {
            iota::core::Vec2 nextConstV2 = curV2;
            float nextConstF = curF;
            bool foundConst = false;
            for (const auto& sl : mvarDisplay.slots) {
              if (sl.measureWhat == "Constant") {
                nextConstV2 = {sl.a, sl.b};
                nextConstF = sl.a;
                foundConst = true;
                break;
              }
            }
            const bool constChanged = isV2
                                          ? (foundConst && (nextConstV2.x != curV2.x || nextConstV2.y != curV2.y))
                                          : (foundConst && nextConstF != curF);
            if (constChanged) {
              actions.autoKeyProp = propPath;
              actions.keyframeActionValue = isV2 ? iota::model::KeyframeValue(nextConstV2)
                                                 : iota::model::KeyframeValue(nextConstF);
              actions.keyframeActionType = isV2 ? iota::model::KeyframeValueType::Vec2
                                                : iota::model::KeyframeValueType::Float;
            }
          }
          entry.value = iota::model::formatMVarString(mvarDisplay);
        }
        actions.modified = actions.modified || prevMod;
      }
      break;
    }

    case PropertyTypeTag::ColorRgb:
    case PropertyTypeTag::ColorRgba:
    case PropertyTypeTag::ColorRgbHl: {
      const auto* tr = findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      int64_t raw = -1;
      if (const auto* iv = std::get_if<int64_t>(&entry.value)) raw = *iv;
      auto col = iota::core::ColorRgba::fromArgbInt32(static_cast<int32_t>(raw));
      if (armed) {
        const auto liveVal = iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec);
        if (const auto* c = std::get_if<iota::core::ColorRgba>(&liveVal)) col = *c;
      }
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, armed);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - calcStopwatchControlsWidth(armed)));
      float f4[4]{};
      col.toFloat4(f4);
      const bool edited = (spec.tag == PropertyTypeTag::ColorRgba)
                              ? ImGui::ColorEdit4("##v", f4, ImGuiColorEditFlags_AlphaPreviewHalf)
                              : ImGui::ColorEdit3("##v", f4);
      if (edited) {
        if (spec.tag != PropertyTypeTag::ColorRgba) f4[3] = 1.0f;
        col = iota::core::ColorRgba::fromFloat4(f4);
        if (armed) {
          actions.autoKeyProp = propPath;
          actions.keyframeActionValue = col;
          actions.keyframeActionType = iota::model::KeyframeValueType::ColorRgba;
        } else {
          entry.value = static_cast<int64_t>(col.toArgbInt32());
        }
        actions.modified = true;
      }
      markDeactivated(armed ? "Keyframe Color" : "Color");
      ImGui::SameLine();
      drawStopwatchAndKeyNav(propPath, displayLabel, col, iota::model::KeyframeValueType::ColorRgba, actions);
      break;
    }

    case PropertyTypeTag::ColorHsla4f:
    case PropertyTypeTag::ColorHslaAlpha4f: {
      const auto* tr = findArmedTrack(propPath, actions);
      const bool armed = (tr != nullptr);
      std::string* sv = std::get_if<std::string>(&entry.value);
      auto hsla = sv ? iota::core::parseHsla4f(*sv).value_or(iota::core::ColorHslaNorm{})
                     : iota::core::ColorHslaNorm{};
      if (armed) {
        const auto liveVal = iota::model::evaluateKeyframeTrack(*tr, actions.currentLocalTimeSec);
        if (const auto* h = std::get_if<iota::core::ColorHslaNorm>(&liveVal)) hsla = *h;
      }
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth, armed);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - calcStopwatchControlsWidth(armed)));
      float f4[4]{};
      hsla.toRgba().toFloat4(f4);
      if (ImGui::ColorEdit4("##v", f4, ImGuiColorEditFlags_AlphaPreviewHalf)) {
        hsla = iota::core::ColorHslaNorm::fromRgba(iota::core::ColorRgba::fromFloat4(f4));
        if (armed) {
          actions.autoKeyProp = propPath;
          actions.keyframeActionValue = hsla;
          actions.keyframeActionType = iota::model::KeyframeValueType::ColorHsla;
        } else {
          entry.value = iota::core::formatHsla4f(hsla);
        }
        actions.modified = true;
      }
      markDeactivated(armed ? "Keyframe Color HSLA" : "Color HSLA");
      ImGui::SameLine();
      drawStopwatchAndKeyNav(propPath, displayLabel, hsla, iota::model::KeyframeValueType::ColorHsla, actions);
      break;
    }

    case PropertyTypeTag::Text:
    case PropertyTypeTag::ProText:
    case PropertyTypeTag::CodeText: {
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (!std::holds_alternative<std::string>(entry.value)) {
        entry.value = std::string{};
      }
      auto& s = std::get<std::string>(entry.value);
      if (drawInputTextString("##v", s, spec.tag == PropertyTypeTag::CodeText)) {
        actions.modified = true;
      }
      markDeactivated("Edit Text");
      if (ownerType == iota::model::ElementType::CustomShader &&
          (key == "shaderFragment" || key == "shaderVertex")) {
        if (ImGui::BeginDragDropTarget()) {
          if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayload)) {
            const char* dropped = static_cast<const char*>(payload->Data);
            if (dropped != nullptr && *dropped != '\0') {
              s = dropped;
              actions.modified = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Drop Shader onto " + key;
            }
          }
          ImGui::EndDragDropTarget();
        }
        if (ImGui::SmallButton("Pick Shader")) {
          ImGui::OpenPopup("ShaderPickPopup");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("File...")) {
          actions.requestLocalShaderImport = true;
          actions.assetTargetPropName = key;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Edit")) {
          actions.requestOpenShaderEditor = true;
          actions.editShaderTargetProp = key;
        }
        if (ImGui::BeginPopup("ShaderPickPopup")) {
          if (ImGui::Selectable("(Clear / Inline)", s.empty())) {
            s.clear();
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Clear Shader " + key;
          }
          if (actions.availableLocalAssets != nullptr) {
            bool anyShader = false;
            for (const auto& [assetName, bytes] : *actions.availableLocalAssets) {
              (void)bytes;
              if (!isShaderFileName(assetName)) continue;
              anyShader = true;
              const std::string uri = "local:" + assetName;
              if (ImGui::Selectable(uri.c_str(), s == uri)) {
                s = uri;
                actions.modified = true;
                actions.undoSnapshotNeeded = true;
                actions.editLabel = "Select Shader " + key;
              }
            }
            if (!anyShader) {
              ImGui::TextDisabled("(No shader assets imported yet)");
            }
          }
          ImGui::EndPopup();
        }
      }
      if (spec.tag == PropertyTypeTag::ProText && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Tokens: {Artist}, {Title}, {ArtistAndTitle}, {TimeCurrent}, {TimeLength}, {Fps} (press F1 for full list)");
      }
      break;
    }

    case PropertyTypeTag::Image:
    case PropertyTypeTag::ParticleImage: {
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth);
      ImGui::TableSetColumnIndex(1);
      if (!std::holds_alternative<std::string>(entry.value)) {
        entry.value = std::string{};
      }
      auto& s = std::get<std::string>(entry.value);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (drawInputTextString("##v", s)) {
        actions.modified = true;
      }
      markDeactivated("Change URI");
      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayload)) {
          const char* dropped = static_cast<const char*>(payload->Data);
          if (dropped != nullptr && *dropped != '\0') {
            s = dropped;
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Drop Asset onto " + key;
          }
        }
        ImGui::EndDragDropTarget();
      }
      if (ImGui::SmallButton("Pick")) {
        ImGui::OpenPopup("AssetPickPopup");
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("File...")) {
        actions.requestLocalAssetImport = true;
        actions.assetTargetPropName = key;
      }
      if (ImGui::BeginPopup("AssetPickPopup")) {
        for (const auto& ch : spec.choices) {
          if (ImGui::Selectable(ch.c_str(), s == ch)) {
            s = ch;
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Select Asset " + key;
          }
        }
        ImGui::EndPopup();
      }
      break;
    }

    case PropertyTypeTag::Select:
    case PropertyTypeTag::Asset:
    case PropertyTypeTag::ProAsset: {
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (!std::holds_alternative<std::string>(entry.value)) {
        entry.value = std::string{};
      }
      auto& s = std::get<std::string>(entry.value);
      std::vector<std::string> dynChoices;
      const auto* choiceList = &spec.choices;
      if (key == "measureWhat" && !spec.choices.empty()) {
        dynChoices = spec.choices;
        for (std::string_view m : iota::model::allMeasureWhatModes()) {
          if (std::find(dynChoices.begin(), dynChoices.end(), m) == dynChoices.end()) {
            dynChoices.emplace_back(m);
          }
        }
        choiceList = &dynChoices;
      }
      if (key == "typeFace") {
        if (drawInputTextString("##v", s)) {
          actions.modified = true;
        }
        markDeactivated("Edit Font");
        if (ImGui::SmallButton("Pick")) {
          ImGui::OpenPopup("FontPickPopup");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Font...")) {
          actions.requestLocalFontImport = true;
          actions.assetTargetPropName = key;
        }
        if (ImGui::BeginPopup("FontPickPopup")) {
          static constexpr const char* kFontChoices[] = {
              "Segoe UI", "Bahnschrift", "Impact", "Consolas", "Georgia",
              "Segoe Script", "Arial", "Yu Gothic UI", "Malgun Gothic", "Microsoft YaHei UI",
              "internal_0", "internal_1", "internal_2", "internal_3",
              "internal_4", "internal_5", "internal_6", "internal_7", "internal_8",
          };
          for (const char* fc : kFontChoices) {
            const bool selected = (s == fc);
            if (ImGui::Selectable(fc, selected)) {
              s = fc;
              actions.modified = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Select Font";
            }
            if (selected) ImGui::SetItemDefaultFocus();
          }
          ImGui::EndPopup();
        }
      } else if (choiceList->empty()) {
        if (drawInputTextString("##v", s)) {
          actions.modified = true;
        }
        markDeactivated("Edit");
      } else {
        auto formatChoiceDisplay = [&](const std::string& val) -> std::string {
          if (key == "mirrorMode") {
            if (val == "Horizontal") return "Horizontal (Left <-> Right)";
            if (val == "Vertical") return "Vertical (Top <-> Bottom)";
            if (val == "HorizontalAndVertical") return "Both (4-Quadrant)";
          }
          return val;
        };
        const std::string preview = formatChoiceDisplay(s);
        if (ImGui::BeginCombo("##v", preview.c_str())) {
          for (const auto& rawChoice : *choiceList) {
            std::string label = rawChoice;
            const size_t colon = rawChoice.find(':');
            if ((spec.tag == PropertyTypeTag::Asset || spec.tag == PropertyTypeTag::ProAsset) &&
                colon != std::string::npos) {
              label = rawChoice.substr(0, colon);
            }
            const bool selected = (s == label);
            const std::string displayLabel = formatChoiceDisplay(label);
            if (ImGui::Selectable(displayLabel.c_str(), selected)) {
              s = label;
              actions.modified = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Select " + iota::model::formatPropertyDisplayName(ownerType, key);
            }
            if (key == "measureWhat" && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
              drawMVarModeTooltip(label);
            }
            if (selected) ImGui::SetItemDefaultFocus();
          }
          ImGui::EndCombo();
        }
        if (key == "measureWhat" && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          drawMVarModeTooltip(s);
        }
      }
      break;
    }

    case PropertyTypeTag::Child:
    case PropertyTypeTag::DynamicGroup: {
      if (spec.tag == PropertyTypeTag::DynamicGroup &&
          ownerType == iota::model::ElementType::ParticleForm &&
          key == "displacementFields") {
        ImGui::TableNextRow();
        const bool open = drawTableTreeLabelCell(ownerType, key, entry.hint, &spec, actions, depth, true);
        ImGui::TableSetColumnIndex(1);
        const bool atLimit = entry.children.size() >= 8;
        ImGui::BeginDisabled(atLimit);
        if (ImGui::SmallButton("+ Add Field")) {
          ImGui::OpenPopup("AddDispFieldPopup");
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("(%zu/8)", entry.children.size());

        if (ImGui::BeginPopup("AddDispFieldPopup")) {
          auto addField = [&](const char* fieldType, const char* label) {
            int nextIdx = 0;
            while (entry.findChild("field_" + std::to_string(nextIdx)) != nullptr) {
              ++nextIdx;
            }
            entry.children.push_back(
                {"field_" + std::to_string(nextIdx),
                 iota::model::createDefaultDisplacementFieldEntry(fieldType)});
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = std::string("Add ") + label + " Field";
          };
          if (ImGui::MenuItem("Noise / Turbulence")) addField("Noise", "Noise");
          if (ImGui::MenuItem("Radial Wave")) addField("RadialWave", "Radial Wave");
          if (ImGui::MenuItem("Attractor / Repulsor")) addField("Attractor", "Attractor");
          ImGui::EndPopup();
        }

        if (open) {
          int removeIdx = -1;
          int moveUpIdx = -1;
          int moveDownIdx = -1;
          for (size_t fi = 0; fi < entry.children.size(); ++fi) {
            auto& child = entry.children[fi];
            ImGui::PushID(static_cast<int>(fi));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (depth + 1 > 0) ImGui::Indent(static_cast<float>(depth + 1) * 10.0f);
            std::string typeName = "Noise";
            if (const auto* sv = std::get_if<std::string>(&child.entry.value)) {
              if (!sv->empty()) typeName = *sv;
            }
            const std::string nodeLabel = "#" + std::to_string(fi + 1) + " " + typeName;
            const bool fieldOpen = ImGui::TreeNodeEx(
                nodeLabel.c_str(),
                ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen);
            if (depth + 1 > 0) ImGui::Unindent(static_cast<float>(depth + 1) * 10.0f);

            ImGui::TableSetColumnIndex(1);
            // Type selector
            ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 76.0f));
            if (ImGui::BeginCombo("##ftype", typeName.c_str())) {
              for (const char* opt : {"Noise", "RadialWave", "Attractor"}) {
                if (ImGui::Selectable(opt, typeName == opt)) {
                  iota::model::seedDisplacementFieldChildren(child.entry, opt);
                  actions.modified = true;
                  actions.undoSnapshotNeeded = true;
                  actions.editLabel = "Change Displacement Field Type";
                }
              }
              ImGui::EndCombo();
            }
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::BeginDisabled(fi == 0);
            if (ImGui::SmallButton("^")) moveUpIdx = static_cast<int>(fi);
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::BeginDisabled(fi + 1 >= entry.children.size());
            if (ImGui::SmallButton("v")) moveDownIdx = static_cast<int>(fi);
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::SmallButton("X")) removeIdx = static_cast<int>(fi);

            if (fieldOpen) {
              for (auto& param : child.entry.children) {
                renderPropertyEntry(ownerType, param.key, param.entry, actions, depth + 2,
                                    propPath + "." + child.key + "." + param.key);
              }
              ImGui::TreePop();
            }
            ImGui::PopID();
          }

          if (moveUpIdx > 0) {
            std::swap(entry.children[static_cast<size_t>(moveUpIdx)],
                      entry.children[static_cast<size_t>(moveUpIdx - 1)]);
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Reorder Displacement Field";
          } else if (moveDownIdx >= 0 && static_cast<size_t>(moveDownIdx + 1) < entry.children.size()) {
            std::swap(entry.children[static_cast<size_t>(moveDownIdx)],
                      entry.children[static_cast<size_t>(moveDownIdx + 1)]);
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Reorder Displacement Field";
          } else if (removeIdx >= 0) {
            entry.children.erase(entry.children.begin() + removeIdx);
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = "Remove Displacement Field";
          }
        }
        break;
      }

      ImGui::TableNextRow();
      const bool open = drawTableTreeLabelCell(ownerType, key, entry.hint, &spec, actions, depth, true);
      ImGui::TableSetColumnIndex(1);
      std::vector<std::string> dynChoices;
      const auto* choiceList = &spec.choices;
      if (key == "measureWhat" && !spec.choices.empty()) {
        dynChoices = spec.choices;
        for (std::string_view m : iota::model::allMeasureWhatModes()) {
          if (std::find(dynChoices.begin(), dynChoices.end(), m) == dynChoices.end()) {
            dynChoices.emplace_back(m);
          }
        }
        choiceList = &dynChoices;
      }
      if (!choiceList->empty()) {
        if (!std::holds_alternative<std::string>(entry.value)) {
          entry.value = std::string{};
        }
        auto& cur = std::get<std::string>(entry.value);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##variant", cur.c_str())) {
          for (const auto& ch : *choiceList) {
            if (ImGui::Selectable(ch.c_str(), cur == ch)) {
              cur = ch;
              iota::model::seedVariantChildren(entry, key, ch);
              actions.modified = true;
              actions.undoSnapshotNeeded = true;
              actions.editLabel = "Switch " + iota::model::formatPropertyDisplayName(ownerType, key);
            }
            if (key == "measureWhat" && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
              drawMVarModeTooltip(ch);
            }
          }
          ImGui::EndCombo();
        }
      }

      if (open) {
        if (auto* mw = entry.findChild("measureWhat")) {
          renderPropertyEntry(ownerType, "measureWhat", *mw, actions, depth + 1, propPath + ".measureWhat");
          const auto* mwStr = std::get_if<std::string>(&mw->value);
          if (mwStr && *mwStr != "Nothing") {
            iota::model::seedVariantChildren(entry, key, *mwStr);
          }
        }
        for (auto& child : entry.children) {
          if (child.key == "measureWhat") continue;
          renderPropertyEntry(ownerType, child.key, child.entry, actions, depth + 1, propPath + "." + child.key);
        }
      }
      break;
    }

    default: {
      ImGui::TableNextRow();
      drawTableLabelCell(ownerType, key, entry.hint, &spec, actions, depth);
      ImGui::TableSetColumnIndex(1);
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (auto* s = std::get_if<std::string>(&entry.value)) {
        if (drawInputTextString("##v", *s)) actions.modified = true;
        markDeactivated("Edit");
      } else if (auto* d = std::get_if<double>(&entry.value)) {
        float fv = static_cast<float>(*d);
        const bool edited = actions.preciseNumericInputs
                                ? ImGui::InputFloat("##v", &fv, 0.0f, 0.0f, "%.6g")
                                : ImGui::DragFloat("##v", &fv, 0.01f);
        if (edited) {
          *d = fv;
          actions.modified = true;
        }
        markDeactivated("Edit");
      } else if (auto* iv = std::get_if<int64_t>(&entry.value)) {
        int i32 = static_cast<int>(*iv);
        bool edited = false;
        if (actions.preciseNumericInputs) {
          const int step = (ImGui::GetContentRegionAvail().x >= 130.0f) ? 1 : 0;
          edited = ImGui::InputInt("##v", &i32, step, step * 10);
        } else {
          edited = ImGui::DragInt("##v", &i32);
        }
        if (edited) {
          *iv = i32;
          actions.modified = true;
        }
        markDeactivated("Edit");
      }
      break;
    }
  }

  ImGui::PopID();
}

}  // namespace

void renderPropertyBagInspector(iota::model::PropertyBag& bag,
                                iota::model::ElementType ownerType,
                                InspectorActions& actions,
                                std::function<void()> /*onBeforeDiscreteEdit*/) {
  struct ItemRef {
    std::string key;
    iota::model::PropertyEntry* entry = nullptr;
  };
  std::map<std::string, std::vector<ItemRef>> grouped;
  for (auto& bagItem : bag.items()) {
    const auto spec = iota::model::parseTypeTag(bagItem.entry.typeTag);
    if (spec.tag == iota::model::PropertyTypeTag::HiddenInt && !actions.showHiddenProperties) {
      continue;
    }
    if (!entryMatchesFilter(ownerType, bagItem.key, bagItem.entry, actions.propertyFilter)) {
      continue;
    }
    const std::string tag = bagItem.entry.groupTag.empty() ? "misc" : bagItem.entry.groupTag;
    grouped[tag].push_back({bagItem.key, &bagItem.entry});
  }

  if (grouped.empty()) {
    if (!actions.propertyFilter.empty()) {
      ImGui::TextDisabled("No properties match \"%s\".", actions.propertyFilter.c_str());
    } else {
      ImGui::TextDisabled("No editable properties.");
    }
    return;
  }

  for (auto& [tag, vec] : grouped) {
    std::stable_sort(vec.begin(), vec.end(), [](const ItemRef& a, const ItemRef& b) {
      return a.entry->order < b.entry->order;
    });
    const std::string header = iota::model::formatGroupDisplayName(tag);
    const std::string headerId = header + "##grp_" + tag;
    const bool open = ImGui::CollapsingHeader(headerId.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      if (const auto* gdoc = iota::model::findGroupDoc(tag)) {
        drawSimpleDocTooltip(gdoc->displayName, gdoc->summary, "Section tag", tag);
      } else {
        drawSimpleDocTooltip(header, "Property group", "Section tag", tag);
      }
    }
    if (open) {
      const ImGuiTableFlags tblFlags = ImGuiTableFlags_Resizable |
                                       ImGuiTableFlags_SizingStretchProp |
                                       ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_NoSavedSettings;
      if (ImGui::BeginTable(("##prop_tbl_" + tag).c_str(), 2, tblFlags)) {
        ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthStretch, 0.44f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.56f);
        for (auto& item : vec) {
          renderPropertyEntry(ownerType, item.key, *item.entry, actions, 0);
        }
        ImGui::EndTable();
      }
    }
  }

  auto& confirmSt = getClearConfirmState();
  if (confirmSt.requestOpen) {
    ImGui::OpenPopup("##insp_clear_kf_confirm");
    confirmSt.requestOpen = false;
  }
  if (ImGui::BeginPopupModal("##insp_clear_kf_confirm", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Clear all %d keyframes on \"%s\"?", confirmSt.keyCount, confirmSt.label.c_str());
    ImGui::TextDisabled("The current value at the playhead will be kept as the static value.");
    ImGui::Spacing();
    if (ImGui::Button("Clear Keyframes", ImVec2(140.0f, 0.0f))) {
      actions.armStopwatchProp = confirmSt.propPath;
      actions.disarmStopwatch = true;
      actions.keyframeActionValue = confirmSt.bakedValue;
      actions.keyframeActionType = confirmSt.valueType;
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(90.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

}  // namespace iota::studio
