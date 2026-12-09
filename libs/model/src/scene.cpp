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

#include "iota/model/scene.hpp"

#include <atomic>
#include <cctype>
#include <cstdlib>

namespace iota::model {

namespace {

int nextElementId() {
  static std::atomic<int> sId{1000};
  return sId.fetch_add(1, std::memory_order_relaxed);
}

constexpr const char* kBlendChoices =
    "_child Alpha PreMulAlpha Screen Add AddAlpha Multiply Overlay SoftLight HardLight ColorDodge Difference Exclusion Subtract Lighten Darken";
constexpr const char* kBlendChoicesWithOpaque =
    "_child Opaque Alpha PreMulAlpha Screen Add AddAlpha Multiply Overlay SoftLight HardLight ColorDodge Difference Exclusion Subtract Lighten Darken";
constexpr const char* kAnchorChoices = "sel unset start center end";
constexpr const char* kMaskImageChoices =
    "img internalres:transparent internalres:white internalres:black internalres:particle_circle_blur4 internalres:particle_blur01 internalres:particle_blur_inv internalres:vignette80";
constexpr const char* kMaskModeChoices =
    "sel Transparency InvertedTransparency Luma InvertedLuma InvertedLumaAlpha TransparencyAndBlacks TransparencyAndWhites";
constexpr const char* kMaskSpaceChoices = "sel LocalUV CanvasSpace";
constexpr const char* kPosMeasureChoices =
    "_child Nothing BeatCamShakeMore BeatCamShakeLess BeatRandomShake ConstantShakeMore ConstantShake TrackPosition SoundKeys1 SoundKeys2 SoundKeys3 SoundKeysShake1 SoundKeysShake2 SoundKeysShake3";
constexpr const char* kAllMeasureChoices =
    "_child Nothing Beat TotalTime TotalTimeBackward TotalTimeWhenPlaying TotalTimeAndBeat TrackPosition BeatRandomShake BeatCamShakeRotMore BeatCamShakeRotLess ConstantShakeRotMore ConstantShakeRotLess BeatTriggerAnim SoundKeys1 SoundKeys2 SoundKeys3 SoundKeysShake1 SoundKeysShake2 SoundKeysShake3";

void setLegacyChildMVar(PropertyBag& props, std::string_view key, std::string_view what,
                        float a, float b, const char* whatChoices, std::string_view group) {
  auto& e = props.getOrAdd(key);
  e.typeTag = "_child";
  e.groupTag = std::string(group);
  e.value = std::string("");

  auto& mw = e.getOrAddChild("measureWhat");
  mw.value = std::string(what);
  mw.typeTag = whatChoices;
  mw.groupTag = "misc";

  if (what != "Nothing") {
    auto& ea = e.getOrAddChild("A");
    ea.value = static_cast<double>(a);
    ea.typeTag = "f 0.0 1.0";
    ea.groupTag = "misc";

    auto& eb = e.getOrAddChild("B");
    eb.value = static_cast<double>(b);
    eb.typeTag = "f 0.0 1.0";
    eb.groupTag = "misc";
  }
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

void ensureChildValue(PropertyEntry& parent, std::string_view key, PropertyValue val,
                      std::string_view typeTag, std::string_view groupTag) {
  if (parent.findChild(key) != nullptr) return;
  auto& c = parent.getOrAddChild(key);
  c.typeTag = std::string(typeTag);
  c.groupTag = std::string(groupTag);
  c.value = std::move(val);
}

void seedSegmentChildren(PropertyEntry& seg, std::string_view typeName,
                         iota::core::ColorRgba c0, iota::core::ColorRgba c1,
                         float heightMul, float width, bool mirror) {
  if (typeName.empty() || eqCI(typeName, "None")) return;

  ensureChildValue(seg, "colorFrom", static_cast<int64_t>(c0.toArgbInt32()), "crgba", "misc");
  ensureChildValue(seg, "colorTo", static_cast<int64_t>(c1.toArgbInt32()), "crgba", "misc");
  ensureChildValue(seg, "fixedHeight", 0.0, "f -50.0 50.0", "misc");
  ensureChildValue(seg, "barHeightMultiplier", static_cast<double>(heightMul), "f -2.0 2.0", "misc");

  if (eqCI(typeName, "Bars") || eqCI(typeName, "SharpBars") || eqCI(typeName, "RoundBars")) {
    ensureChildValue(seg, "barWidth", static_cast<double>(width), "f 0.0 2.0", "misc");
  }
  if (eqCI(typeName, "Bars") || eqCI(typeName, "RoundBars")) {
    ensureChildValue(seg, "barWidthAffectedByShape", static_cast<int64_t>(1), "b", "b");
  }
  ensureChildValue(seg, "mirror", static_cast<int64_t>(mirror ? 1 : 0), "b", "b");
}

void addDefaultSegment(PropertyEntry& seg, std::string_view typeName,
                       iota::core::ColorRgba c0, iota::core::ColorRgba c1,
                       float heightMul, float width, bool mirror) {
  seg.typeTag = "_child None Bars Line SharpBars RoundBars";
  seg.groupTag = "1_bars";
  seg.value = std::string(typeName);
  seedSegmentChildren(seg, typeName, c0, c1, heightMul, width, mirror);
}

} // namespace

ElementType elementTypeFromString(std::string_view name) noexcept {
  if (name == "Root") return ElementType::Root;
  if (name == "Composition") return ElementType::Composition;
  if (name == "AudioProvider") return ElementType::AudioProvider;
  if (name == "Bars") return ElementType::Bars;
  if (name == "Particles") return ElementType::Particles;
  if (name == "Image") return ElementType::Image;
  if (name == "Text") return ElementType::Text;
  if (name == "BlurEffect") return ElementType::BlurEffect;
  if (name == "RgbSplitEffect") return ElementType::RgbSplitEffect;
  if (name == "MotionBlurEffect") return ElementType::MotionBlurEffect;
  if (name == "MirrorEffect") return ElementType::MirrorEffect;
  if (name == "AppLogo") return ElementType::AppLogo;
  if (name == "StatText") return ElementType::StatText;
  if (name == "CustomShader") return ElementType::CustomShader;
  if (name == "SoundKeys") return ElementType::SoundKeys;
  if (name == "ShakeEffect") return ElementType::ShakeEffect;
  if (name == "TwitchEffect") return ElementType::TwitchEffect;
  if (name == "Video") return ElementType::Video;
  if (name == "Shape") return ElementType::Shape;
  if (name == "Null") return ElementType::Null;
  if (name == "ParticleForm") return ElementType::ParticleForm;
  return ElementType::Unknown;
}

std::string_view elementTypeToString(ElementType type) noexcept {
  switch (type) {
    case ElementType::Root: return "Root";
    case ElementType::Composition: return "Composition";
    case ElementType::AudioProvider: return "AudioProvider";
    case ElementType::Bars: return "Bars";
    case ElementType::Particles: return "Particles";
    case ElementType::Image: return "Image";
    case ElementType::Text: return "Text";
    case ElementType::BlurEffect: return "BlurEffect";
    case ElementType::RgbSplitEffect: return "RgbSplitEffect";
    case ElementType::MotionBlurEffect: return "MotionBlurEffect";
    case ElementType::MirrorEffect: return "MirrorEffect";
    case ElementType::AppLogo: return "AppLogo";
    case ElementType::StatText: return "StatText";
    case ElementType::CustomShader: return "CustomShader";
    case ElementType::SoundKeys: return "SoundKeys";
    case ElementType::ShakeEffect: return "ShakeEffect";
    case ElementType::TwitchEffect: return "TwitchEffect";
    case ElementType::Video: return "Video";
    case ElementType::Shape: return "Shape";
    case ElementType::Null: return "Null";
    case ElementType::ParticleForm: return "ParticleForm";
    default: return "None";
  }
}

const std::vector<ElementType>& addableElementTypes() noexcept {
  static const std::vector<ElementType> kTypes = {
      ElementType::Null,
      ElementType::AudioProvider,
      ElementType::SoundKeys,
      ElementType::Image,
      ElementType::Video,
      ElementType::Shape,
      ElementType::Bars,
      ElementType::Particles,
      ElementType::ParticleForm,
      ElementType::Text,
      ElementType::BlurEffect,
      ElementType::RgbSplitEffect,
      ElementType::MotionBlurEffect,
      ElementType::ShakeEffect,
      ElementType::TwitchEffect,
      ElementType::MirrorEffect,
      ElementType::CustomShader,
  };
  return kTypes;
}

const std::vector<ElementType>& addableEffectTypes() noexcept {
  static const std::vector<ElementType> kFxTypes = {
      ElementType::BlurEffect,
      ElementType::RgbSplitEffect,
      ElementType::MotionBlurEffect,
      ElementType::ShakeEffect,
      ElementType::TwitchEffect,
      ElementType::MirrorEffect,
      ElementType::CustomShader,
  };
  return kFxTypes;
}

void addBaseElementProperties(PropertyBag& props, int id, iota::core::BlendMode defaultBlend) {
  props.setInt("_id", id, 0, 0, "", "ih");
  props.setBool("visible", true, "0_general", "b");
  props.setFloat("opacity", 1.0f, 0.0f, 1.0f, "0_general");
  const bool isOpaque = (defaultBlend == iota::core::BlendMode::Opaque);
  const std::string_view blendName =
      isOpaque ? std::string_view("Opaque") : iota::core::blendModeToString(defaultBlend);
  const char* blendTag = isOpaque ? kBlendChoicesWithOpaque : kBlendChoices;
  props.setString("blendMode", blendName, blendTag, "0_general");
  props.setVec2("position", {0.5f, 0.5f}, -1.0f, 1.0f, "0_general");
  props.setString("anchorX", "unset", kAnchorChoices, "0_general");
  props.setString("anchorY", "unset", kAnchorChoices, "0_general");
  setLegacyChildMVar(props, "MeasurePos", "Nothing", 0.5f, 0.5f, kPosMeasureChoices, "0_general");
  props.setVec2("alignmentPosition", {0.5f, 0.5f}, 0.0f, 1.0f, "0_general");
  props.setBool("scaleIsUniform", false, "0_general", "b");
  props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 2.0f, "0_general");
  setLegacyChildMVar(props, "measureScale", "Nothing", 0.5f, 0.5f, kAllMeasureChoices, "0_general");
  props.setFloat("rotation", 0.0f, 0.0f, 300.0f, "0_general");
  setLegacyChildMVar(props, "measureRot", "Nothing", 0.5f, 0.5f, kAllMeasureChoices, "0_general");
  props.setFloat("inPointSec", 0.0f, 0.0f, 3600.0f, "9_timeline");
  props.setFloat("outPointSec", -1.0f, -1.0f, 3600.0f, "9_timeline");
  props.setFloat("fadeInSec", 0.0f, 0.0f, 30.0f, "9_timeline");
  props.setFloat("fadeOutSec", 0.0f, 0.0f, 30.0f, "9_timeline");
}

bool ensureLayerOpacityProperty(Element& el) {
  if (!elementSupportsTimelineTrim(el.type) || el.props.contains("opacity")) {
    return false;
  }
  PropertyBag::Item opacityItem;
  opacityItem.key = "opacity";
  opacityItem.entry.typeTag = "f 0.00 1.00";
  opacityItem.entry.groupTag = "0_general";
  opacityItem.entry.value = 1.0;

  auto& items = el.props.items();
  for (auto it = items.begin(); it != items.end(); ++it) {
    if (eqCI(it->key, "visible")) {
      opacityItem.entry.order = it->entry.order;
      items.insert(it + 1, std::move(opacityItem));
      return true;
    }
  }
  items.insert(items.begin(), std::move(opacityItem));
  return true;
}

void seedVariantChildren(PropertyEntry& entry, std::string_view propKey, std::string_view variant) {
  if (entry.findChild("measureWhat") != nullptr) {
    if (!variant.empty() && !eqCI(variant, "Nothing")) {
      ensureChildValue(entry, "A", 0.5, "f -2.0 2.0", "misc");
      ensureChildValue(entry, "B", 0.5, "f -2.0 2.0", "misc");
    }
    return;
  }

  if (eqCI(propKey, "ShapePath")) {
    if (eqCI(variant, "Circle")) {
      ensureChildValue(entry, "radius", 0.7, "f 0.5 3.0", "misc");
      ensureChildValue(entry, "gap", 0.0, "f 0.0 0.9", "misc");
    } else if (eqCI(variant, "SidedPolygon")) {
      ensureChildValue(entry, "sides", int64_t{6}, "i 3 18", "misc");
      ensureChildValue(entry, "radius", 0.7, "f 0.1 3.0", "misc");
      ensureChildValue(entry, "gap", 0.0, "f 0.0 0.9", "misc");
    } else if (eqCI(variant, "Letter") || eqCI(variant, "Year")) {
      ensureChildValue(entry, "radius", 0.8, "f 0.1 3.0", "misc");
      ensureChildValue(entry, "gap", 0.0, "f 0.0 0.9", "misc");
    }
    return;
  }

  if (eqCI(propKey, "Segment1") || eqCI(propKey, "Segment2")) {
    seedSegmentChildren(entry, variant, {255, 255, 255, 255}, {255, 255, 255, 255}, 1.0f, 0.5f, false);
    return;
  }

  if (eqCI(propKey, "Shape")) {
    if (eqCI(variant, "Circle")) {
      ensureChildValue(entry, "radius", 1.0, "f 0.1 2.0", "misc");
      ensureChildValue(entry, "gap", 0.0, "f 0.0 0.9", "misc");
    } else if (eqCI(variant, "SidedPolygon")) {
      ensureChildValue(entry, "sides", int64_t{6}, "i 3 18", "misc");
      ensureChildValue(entry, "radius", 1.0, "f 0.1 2.0", "misc");
      ensureChildValue(entry, "gap", 0.0, "f 0.0 0.9", "misc");
    }
    return;
  }

  if (eqCI(propKey, "SpawnArea") && !variant.empty() && !eqCI(variant, "None")) {
    ensureChildValue(entry, "vectorRelativeToCenter", int64_t{1}, "b", "misc");
    ensureChildValue(entry, "useRandomVectorInstead", int64_t{0}, "b", "misc");
    ensureChildValue(entry, "vectorAngle", 270.0, "f 0.0 360.0", "misc");
    ensureChildValue(entry, "vectorAngleZ", 0.0, "f -1.0 1.0", "misc");
    return;
  }

  if (eqCI(propKey, "shapeType")) {
    if (eqCI(variant, "Rectangle")) {
      ensureChildValue(entry, "cornerRadius", 0.12, "f 0.0 0.5", "misc");
    } else if (eqCI(variant, "Ring")) {
      ensureChildValue(entry, "innerRadius", 0.60, "f 0.0 0.98", "misc");
      ensureChildValue(entry, "startAngle", 0.0, "f -360.0 360.0", "misc");
      ensureChildValue(entry, "sweepAngle", 360.0, "f 0.0 360.0", "misc");
    } else if (eqCI(variant, "Polygon")) {
      ensureChildValue(entry, "sides", int64_t{6}, "i 3 24", "misc");
      ensureChildValue(entry, "cornerRadius", 0.0, "f 0.0 0.5", "misc");
    } else if (eqCI(variant, "Star")) {
      ensureChildValue(entry, "points", int64_t{5}, "i 3 24", "misc");
      ensureChildValue(entry, "innerRadius", 0.45, "f 0.05 0.95", "misc");
      ensureChildValue(entry, "cornerRadius", 0.0, "f 0.0 0.5", "misc");
    } else if (eqCI(variant, "Line")) {
      ensureChildValue(entry, "lineAngle", 0.0, "f -180.0 180.0", "misc");
      ensureChildValue(entry, "lineLength", 1.0, "f 0.0 1.0", "misc");
    }
    return;
  }

  if (entry.typeTag.find("RadialWave") != std::string::npos ||
      propKey.rfind("field_", 0) == 0) {
    seedDisplacementFieldChildren(entry, variant);
    return;
  }
}

void seedDisplacementFieldChildren(PropertyEntry& entry, std::string_view fieldType) {
  bool wasEnabled = true;
  if (const auto* en = entry.findChild("enabled")) {
    if (const auto* b = std::get_if<bool>(&en->value)) wasEnabled = *b;
  }
  entry.children.clear();
  ensureChildValue(entry, "enabled", wasEnabled, "b", "3_displace");

  if (eqCI(fieldType, "RadialWave")) {
    entry.value = std::string("RadialWave");
    ensureChildValue(entry, "centerX", 0.0, "f -1000.0 1000.0", "3_displace");
    ensureChildValue(entry, "centerY", 0.0, "f -1000.0 1000.0", "3_displace");
    ensureChildValue(entry, "centerZ", 0.0, "f -1000.0 1000.0", "3_displace");
    ensureChildValue(entry, "amplitude", 65.0, "f -500.0 500.0", "3_displace");
    ensureChildValue(entry, "wavelength", 140.0, "f 10.0 1000.0", "3_displace");
    ensureChildValue(entry, "frequency", 1.0, "f 0.05 10.0", "3_displace");
    ensureChildValue(entry, "animSpeed", 1.2, "f -5.0 5.0", "3_displace");
    ensureChildValue(entry, "falloff", 0.35, "f 0.0 5.0", "3_displace");
    ensureChildValue(entry, "measureStrength", std::string("Nothing 0.0 0.0"), "mvarf -250.0 250.0", "3_displace");
  } else if (eqCI(fieldType, "Attractor")) {
    entry.value = std::string("Attractor");
    ensureChildValue(entry, "mode", std::string("Attract"), "sel Attract Repel", "3_displace");
    ensureChildValue(entry, "centerX", 0.0, "f -1000.0 1000.0", "3_displace");
    ensureChildValue(entry, "centerY", 0.0, "f -1000.0 1000.0", "3_displace");
    ensureChildValue(entry, "centerZ", 0.0, "f -1000.0 1000.0", "3_displace");
    ensureChildValue(entry, "strength", 140.0, "f 0.0 500.0", "3_displace");
    ensureChildValue(entry, "radius", 320.0, "f 10.0 2000.0", "3_displace");
    ensureChildValue(entry, "falloff", 1.5, "f 0.25 4.0", "3_displace");
    ensureChildValue(entry, "measureStrength", std::string("Nothing 0.0 0.0"), "mvarf -250.0 250.0", "3_displace");
  } else {
    // Default: Noise / Turbulence
    entry.value = std::string("Noise");
    ensureChildValue(entry, "strength", 55.0, "f 0.0 500.0", "3_displace");
    ensureChildValue(entry, "scale", 0.008, "f 0.0005 0.08", "3_displace");
    ensureChildValue(entry, "animSpeed", 0.65, "f 0.0 5.0", "3_displace");
    ensureChildValue(entry, "timeOffset", 0.0, "f -100.0 100.0", "3_displace");
    ensureChildValue(entry, "axisWeightX", 1.0, "f 0.0 2.0", "3_displace");
    ensureChildValue(entry, "axisWeightY", 1.0, "f 0.0 2.0", "3_displace");
    ensureChildValue(entry, "axisWeightZ", 1.0, "f 0.0 2.0", "3_displace");
    ensureChildValue(entry, "measureStrength", std::string("Nothing 0.0 0.0"), "mvarf -250.0 250.0", "3_displace");
  }
}

PropertyEntry createDefaultDisplacementFieldEntry(std::string_view fieldType) {
  PropertyEntry e;
  e.typeTag = "_child Noise RadialWave Attractor";
  e.groupTag = "3_displace";
  seedDisplacementFieldChildren(e, fieldType);
  return e;
}

Element createDefaultElement(ElementType type) {
  Element el;
  el.type = type;
  el.typeName = std::string(elementTypeToString(type));
  el.version = "10";
  el.displayName = el.typeName;
  const int id = nextElementId();

  switch (type) {
    case ElementType::AudioProvider: {
      el.displayName = "Audio Provider";
      el.props.setString("sampleProvider", "Spectrum2", "_child Waveform Spectrum Spectrum2", "0_general");
      el.props.setInt("audioDurationMs", 60, 20, 300, "1_AudioCapture");
      el.props.setInt("inputSize", 11, 5, 13, "Performance");
      el.props.setBool("highQualityAudioCapture", false, "1_AudioCapture");
      el.props.setInt("sampleOutCountPower", 8, 3, 9, "Waveform");
      el.props.setInt("sampleOutCount", 64, 0, 512, "2_spectrum");
      el.props.setFloat("lowerHz", 20.0f, 0.0f, 300.0f, "2_spectrumHz");
      el.props.setFloat("higherHz", 18000.0f, 300.0f, 18000.0f, "2_spectrumHz");
      el.props.setFloat("hzLinearFactor", 0.10f, 0.0f, 1.0f, "2_spectrumHz");
      el.props.setFloat("freqShift", 0.0f, 0.0f, 1.0f, "2_spectrumHz");
      el.props.setBool("mirrorSamples", false, "2_spectrum");
      el.props.setInt("repeatSamples", 1, 1, 6, "2_spectrum");
      el.props.setInt("starAndEndGap", 0, 0, 30, "2_spectrum");
      el.props.setFloat("smooth", 1.0f, 0.1f, 1.0f, "2_spectrum");
      el.props.setFloat("preSmooth", 1.0f, 0.1f, 1.0f, "2_spectrum");
      el.props.setInt("filterRadius", 4, 0, 20, "2_spectrum");
      el.props.setFloat("filterStrength", 1.0f, 0.1f, 2.0f, "2_spectrum");
      el.props.setFloat("beatSmooth", 0.4f, 0.1f, 1.0f, "beat");
      el.props.setFloat("beatRangeBarFirst", 0.0f, 0.0f, 1.0f, "beat");
      el.props.setFloat("beatRangeBarLast", 0.2f, 0.0f, 1.0f, "beat");
      el.props.setFloat("beatRangeValueLower", 0.7f, 0.0f, 50.0f, "beat");
      el.props.setFloat("beatRangeValueHigher", 35.0f, 0.0f, 100.0f, "beat");
      el.props.setFloat("lowerFreqMagnitude", 0.25f, 0.0f, 1.0f, "2_spectrum");
      el.props.setFloat("aWeight", 0.2f, 0.0f, 1.0f, "2_spectrum");
      el.props.setFloat("outputMultiplier", 1.2f, 0.1f, 3.0f, "2_spectrum");
      el.props.setBool("useAttackRelease", true, "2_temporal", "b");
      el.props.setFloat("temporalSmooth", 0.5f, 0.0f, 1.0f, "2_temporal");
      el.props.setFloat("attackMs", 25.0f, 0.0f, 250.0f, "2_temporal");
      el.props.setFloat("releaseMs", 150.0f, 0.0f, 1000.0f, "2_temporal");
      el.props.setString("freqSmoothMode", "None",
                         "sel None MovingAverage Gaussian SavitzkyGolay",
                         "3_frequencySmooth");
      el.props.setFloat("freqSmoothRadius", 2.0f, 0.0f, 8.0f, "3_frequencySmooth");
      el.props.setFloat("freqSmoothStrength", 0.7f, 0.0f, 1.0f, "3_frequencySmooth");
      break;
    }

    case ElementType::Image: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Alpha);
      el.props.setString("customImage", "internalres:placeholderart5",
                         "img internalres:white internalres:black internalres:particle_circle_blur4 internalres:vignette80 internalres:rainbow128 internalres:particle_blur01_more internalres:lens_flare internalres:lens_flare_2 composition:0",
                         "1_image");
      setLegacyChildMVar(el.props, "measureAnimationSpeed", "TotalTimeAndBeat", 0.5f, 0.5f, kAllMeasureChoices, "1_image");
      el.props.setInt("generatedAlbumArtHint", 0, 0, 7, "generatedAlbumArt", "ih");
      el.props.setBool("generatedAlbumArtHintShiftHue", false, "generatedAlbumArt");
      el.props.setBool("generatedAlbumArtHintNoText", false, "generatedAlbumArt");
      el.props.setBool("generatedAlbumArtHintForceGen", false, "generatedAlbumArt");
      el.props.setColorArgb("generatedAlbumArtColor", {255, 255, 255, 255}, "crgba", "generatedAlbumArt");
      el.props.setBool("keepAspectRatioAndCropToFit", false, "1_image");
      el.props.setBool("colorKeyEnabled", false, "2_ColorKey");
      el.props.setBool("autoDetectColorKey", true, "2_ColorKey");
      el.props.setColorArgb("colorKey", {0, 255, 0, 255}, "crgb_hl", "2_ColorKey");
      el.props.setFloat("transparencyStrength", 1.0f, 0.0f, 4.0f, "2_ColorKey");
      el.props.setFloat("opacityStrength", 1.0f, 0.0f, 4.0f, "2_ColorKey");
      el.props.setBool("keepAspectRatio", true, "1_image");
      el.props.setBool("blurredBorder", false, "1_image");
      el.props.setColorHsla("Color", {0.0f, 0.0f, 1.0f, 1.0f}, "2_color");
      el.props.setColorHsla("ColorTo", {0.0f, 0.0f, 1.0f, 1.0f}, "2_color");
      setLegacyChildMVar(el.props, "MeasureColorBlend", "Nothing", 0.5f, 0.5f, kAllMeasureChoices, "2_color");
      el.props.setMVar("saturation", MVariableFloat::constant2(1.0f, 1.0f), "mvarf 0.0 1.0", "2_color");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "2_color");
      el.props.setBool("blurEnabled", false, "blur");
      el.props.setInt("blurDivider", 5, 0, 10, "blur");
      el.props.setInt("blurRadius", 7, 1, 25, "blur");
      el.props.setString("Shape", "None", "_child None Circle SidedPolygon", "1_image");
      el.props.setString("MaskImage", "", kMaskImageChoices, "1_image");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "1_image");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "1_image");
      break;
    }

    case ElementType::Bars: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Alpha);
      el.props.setVec2("scale", {0.6f, 0.6f}, 0.0f, 2.0f, "0_general");
      el.props.setBool("flipInput", false, "1_bars");
      el.props.setFloat("heightScale", 2.0f, -10.0f, 10.0f, "1_bars");
      el.props.setFloat("minHeightScale", 0.01f, -0.03f, 0.03f, "1_bars");
      el.props.setFloat("maxHeightScale", 1.0f, 0.1f, 1.0f, "1_bars");
      auto& sp = el.props.getOrAdd("ShapePath");
      sp.typeTag = "_child HorizontalLine Circle SidedPolygon Letter";
      sp.groupTag = "1_bars";
      sp.value = std::string("Circle");
      auto& rad = sp.getOrAddChild("radius");
      rad.typeTag = "f 0.5 3.0";
      rad.groupTag = "misc";
      rad.value = 0.7f;
      auto& gap = sp.getOrAddChild("gap");
      gap.typeTag = "f 0.0 0.9";
      gap.groupTag = "misc";
      gap.value = 0.0;

      el.props.setMVar("colorBlendOffset", MVariableFloat{{{"TotalTime", 0.35f, 0.0f}}}, "mvarf 0.0 1.0", "1_bars");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_bars");
      el.props.setMVar("measureHdrIntensity", MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 8.0", "1_bars");
      el.props.setString("curveInterpolation", "None", "sel None Linear CatmullRom CubicBSpline", "1_bars");
      el.props.setInt("curveSubdivisions", 4, 1, 8, "1_bars");
      el.props.setInt("softness", 2, 0, 20, "2_Behavior");
      el.props.setInt("reactionDelay", 0, 0, 9, "2_Behavior");
      el.props.setInt("reactionAccumulatedDelay", 0, 0, 9, "2_Behavior");
      el.props.setInt("audioProviderIndex", 1, 1, 4, "2_Behavior");

      addDefaultSegment(el.props.getOrAdd("Segment1"), "Bars",
                        {0, 210, 255, 230}, {255, 80, 200, 230}, 1.0f, 0.65f, true);
      addDefaultSegment(el.props.getOrAdd("Segment2"), "None",
                        {255, 255, 255, 255}, {255, 255, 255, 255}, 1.0f, 0.5f, false);
      el.props.setString("MaskImage", "", kMaskImageChoices, "3_mask");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "3_mask");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "3_mask");
      break;
    }

    case ElementType::Particles: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Add);
      el.props.erase("rotation");
      el.props.erase("measureRot");
      el.props.setString("customImage", "internalres:particle_blur01",
                         "pimg internalres:particle_blur01 internalres:particle_circle_blur4 internalres:particle_circle_w_a_64 internalres:particle_sharp composition:0",
                         "appearance");
      el.props.setString("particleShape", "Sprite",
                         "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
      el.props.setFloat("feather", 0.5f, 0.0f, 1.0f, "appearance");
      el.props.setFloat("glowSize", 3.0f, 1.0f, 6.0f, "appearance");
      el.props.setFloat("glowOpacity", 0.25f, 0.0f, 1.0f, "appearance");
      el.props.setFloat("glowFeather", 1.0f, 0.0f, 1.0f, "appearance");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "appearance");
      el.props.setMVar("measureHdrIntensity", MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 8.0", "appearance");
      el.props.setColorArgb("color", {255, 255, 255, 255}, "crgba", "1_overall");
      el.props.setInt("CountLimit", 400, 1, 50000, "1_overall");
      el.props.setFloat("particleScale", 2.5f, 0.25f, 16.0f, "appearance");
      el.props.setFloat("spawnTime", 0.015f, 0.001f, 0.5f, "behaviour");
      el.props.setFloat("particlesPerSec", 0.0f, 0.0f, 5000.0f, "1_overall");
      el.props.setMVar("measureEmitRate", MVariableFloat::constant(1.0f), "mvarf 0.0 5.0", "1_overall");
      el.props.setFloat("preRunSec", 0.0f, 0.0f, 10.0f, "1_overall");
      el.props.setBool("mirrorX", false, "1_overall");
      el.props.setBool("mirrorY", false, "1_overall");
      el.props.setFloat("emitterSizeZ", 0.0f, 0.0f, 4000.0f, "1_overall");
      el.props.setString("emitterLayer", "", "img composition:0", "1_overall");
      el.props.setFloat("perspectiveDepth", 0.0f, 0.0f, 1000.0f, "1_overall");
      el.props.setFloat("perspectiveFov", 110.0f, 15.0f, 170.0f, "1_overall");
      auto& sa = el.props.getOrAdd("SpawnArea");
      sa.typeTag = "_child HorizontalLine Rectangle Point Box3D Sphere Ring Grid LayerMask";
      sa.groupTag = "1_overall";
      sa.value = std::string("Rectangle");
      sa.getOrAddChild("vectorRelativeToCenter").value = static_cast<int64_t>(1);
      sa.getOrAddChild("vectorRelativeToCenter").typeTag = "b";
      sa.getOrAddChild("useRandomVectorInstead").value = static_cast<int64_t>(0);
      sa.getOrAddChild("useRandomVectorInstead").typeTag = "b";
      sa.getOrAddChild("vectorAngle").value = 270.0;
      sa.getOrAddChild("vectorAngle").typeTag = "f 0.0 360.0";
      sa.getOrAddChild("vectorAngleZ").value = 0.0;
      sa.getOrAddChild("vectorAngleZ").typeTag = "f -1.0 1.0";

      setLegacyChildMVar(el.props, "MeasureOverallSpeed", "Beat", 1.5f, 1.5f, kAllMeasureChoices, "behaviour");
      el.props.setMVar("measurePhysicsTime", MVariableFloat::constant(1.0f), "mvarf 0.0 25.0", "behaviour");
      el.props.setFloat("Speed", 90.0f, -500.0f, 500.0f, "behaviour");
      el.props.setFloat("speedRandom", 40.0f, 0.0f, 500.0f, "behaviour");
      el.props.setFloat("directionSpread", 35.0f, 0.0f, 180.0f, "behaviour");
      el.props.setFloat("velocityFromMotion", 0.0f, -2.0f, 2.0f, "behaviour");
      el.props.setFloat("airResistance", 0.0f, 0.0f, 10.0f, "behaviour");
      el.props.setFloat("trailLength", 0.0f, 0.0f, 5.0f, "appearance");
      el.props.setColorHsla("ColorFrom", {0.55f, 0.8f, 0.65f, 0.85f}, "appearance");
      el.props.setColorHsla("ColorMid", {0.70f, 0.9f, 0.65f, 0.90f}, "appearance");
      el.props.setColorHsla("ColorTo", {0.85f, 0.9f, 0.55f, 0.0f}, "appearance");
      el.props.setBool("useMidColor", false, "appearance");
      el.props.setFloat("colorRandomHue", 0.0f, 0.0f, 1.0f, "appearance");
      el.props.setFloat("lifetime", 2.2f, 0.05f, 20.0f, "behaviour");
      el.props.setFloat("lifetimeRandom", 0.25f, 0.0f, 0.95f, "behaviour");
      el.props.setFloat("fadeInAndOutTime", 0.25f, 0.0f, 0.5f, "appearance");
      el.props.setVec2("gravity", {0.0f, -20.0f}, -500.0f, 500.0f, "behaviour");
      el.props.setFloat("gravityZ", 0.0f, -500.0f, 500.0f, "behaviour");
      el.props.setFloat("windX", 0.0f, -500.0f, 500.0f, "behaviour");
      el.props.setFloat("windY", 0.0f, -500.0f, 500.0f, "behaviour");
      el.props.setFloat("windZ", 0.0f, -500.0f, 500.0f, "behaviour");
      el.props.setBool("velocityAngle", true, "appearance");
      el.props.setBool("initialRotationRandom", false, "appearance");
      el.props.setFloat("spinSpeed", 0.0f, -360.0f, 360.0f, "appearance");
      el.props.setFloat("spinRandom", 0.0f, 0.0f, 360.0f, "appearance");
      el.props.setFloat("orbitalSpinAmp", 0.0f, 0.0f, 200.0f, "behaviour");
      el.props.setFloat("orbitalSpinFreq", 0.5f, 0.0f, 10.0f, "behaviour");
      el.props.setFloat("orbitalSpinFadeIn", 1.0f, 0.0f, 5.0f, "behaviour");
      el.props.setFloat("sizeAspectRatio", 1.0f, 0.1f, 10.0f, "appearance");
      el.props.setString("sizeOverLife", "Linear",
                         "sel Linear FadeInOut EaseOut EaseIn Pulse Constant HoldFadeOut", "appearance");
      el.props.setString("opacityOverLife", "FadeInOut",
                         "sel FadeInOut Linear EaseOut EaseIn Pulse Constant HoldFadeOut", "appearance");
      el.props.setFloat("startSize", 1.0f, 0.0f, 20.0f, "appearance");
      el.props.setFloat("fadeInSize", 1.0f, 0.0f, 20.0f, "appearance");
      el.props.setFloat("endSize", 0.2f, 0.0f, 20.0f, "appearance");
      el.props.setFloat("sizeRandom", 0.2f, 0.0f, 1.0f, "appearance");
      el.props.setFloat("endSizeRandom", 0.0f, 0.0f, 20.0f, "appearance");
      el.props.setFloat("endSizeZFactor", 0.0f, 0.0f, 40.0f, "appearance");
      el.props.setFloat("opacityRandom", 0.0f, 0.0f, 1.0f, "appearance");
      el.props.setFloat("sideSineWaveFreq", 2.0f, 0.0f, 10.0f, "waveBehaviour");
      el.props.setFloat("sideSineWaveFreqRandom", 1.0f, -10.0f, 10.0f, "waveBehaviour");
      el.props.setFloat("sideSineWaveMag", 1.5f, 0.0f, 10.0f, "waveBehaviour");
      el.props.setFloat("sideSineWaveMagRandom", 1.0f, -10.0f, 10.0f, "waveBehaviour");
      el.props.setString("ForceField", "None",
                         "_child None Vortex Attract Repel TurbulentVortex", "1_overall");
      el.props.setFloat("forceFieldStrength", 60.0f, -500.0f, 500.0f, "behaviour");
      el.props.setFloat("forceFieldRadius", 400.0f, 20.0f, 2000.0f, "behaviour");
      el.props.setBool("bounceEnabled", false, "behaviour");
      el.props.setFloat("bounceFloorY", 0.9f, 0.0f, 1.2f, "behaviour");
      el.props.setFloat("bounceRestitution", 0.6f, 0.0f, 1.0f, "behaviour");
      el.props.setFloat("bounceFriction", 0.2f, 0.0f, 1.0f, "behaviour");
      el.props.setFloat("nearCameraFadeOutDistance", 40.0f, 0.0f, 500.0f, "appearance");

      el.props.setFloat("turbulenceAffectPos", 0.0f, 0.0f, 500.0f, "4_turbulence");
      el.props.setFloat("turbulenceAffectSize", 0.0f, 0.0f, 2.0f, "4_turbulence");
      el.props.setFloat("turbulenceAffectOpacity", 0.0f, 0.0f, 1.0f, "4_turbulence");
      el.props.setFloat("turbulenceScale", 1.5f, 0.1f, 10.0f, "4_turbulence");
      el.props.setFloat("turbulenceEvolution", 0.6f, 0.0f, 5.0f, "4_turbulence");
      el.props.setInt("turbulenceOctaves", 2, 1, 3, "4_turbulence");
      el.props.setFloat("turbulenceFadeIn", 0.35f, 0.0f, 5.0f, "4_turbulence");

      el.props.setString("auxEmitMode", "Off", "sel Off Continuously AtBounce AtDeath", "5_auxSystem");
      el.props.setFloat("auxParticlesPerSec", 12.0f, 0.0f, 60.0f, "5_auxSystem");
      el.props.setInt("auxBurstCount", 6, 1, 24, "5_auxSystem");
      el.props.setFloat("auxLifetime", 0.6f, 0.05f, 5.0f, "5_auxSystem");
      el.props.setFloat("auxSizeScale", 0.45f, 0.1f, 3.0f, "5_auxSystem");
      el.props.setFloat("auxVelocityScale", 0.08f, 0.0f, 1.0f, "5_auxSystem");
      el.props.setFloat("auxColorFromMain", 0.75f, 0.0f, 1.0f, "5_auxSystem");
      el.props.setColorHsla("auxColor", {0.12f, 0.95f, 0.65f, 0.8f}, "5_auxSystem");
      el.props.setFloat("auxOpacity", 0.65f, 0.0f, 1.0f, "5_auxSystem");

      el.props.setBool("camera3DEnabled", false, "6_cameraDof");
      el.props.setFloat("cameraDistance", 420.0f, 80.0f, 5000.0f, "6_cameraDof");
      el.props.setFloat("cameraOrbitYaw", 0.0f, -180.0f, 180.0f, "6_cameraDof");
      el.props.setFloat("cameraOrbitPitch", 0.0f, -85.0f, 85.0f, "6_cameraDof");
      el.props.setBool("dofEnabled", false, "6_cameraDof");
      el.props.setFloat("dofFocusDist", 420.0f, 40.0f, 5000.0f, "6_cameraDof");
      el.props.setFloat("dofAperture", 0.35f, 0.0f, 2.0f, "6_cameraDof");
      el.props.setFloat("dofMaxBlur", 0.85f, 0.0f, 1.0f, "6_cameraDof");
      break;
    }

    case ElementType::Text: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::PreMulAlpha);
      el.props.setBool("scaleIsUniform", true, "0_general");
      el.props.setVec2("position", {0.5f, 0.88f}, -1.0f, 1.0f, "0_general");
      el.props.setString("text", "{ArtistAndTitle}", "ptxt", "appearance");
      el.props.setColorArgb("color", {240, 244, 255, 255}, "crgba", "appearance");
      el.props.setInt("fontSize", 32, 8, 100, "appearance");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "appearance");
      el.props.setString("typeFace", "internal_2",
                         "passet internal_0:2131230884 internal_1:2131230885 internal_2:2131230886 internal_3:2131230887 internal_4 internal_5 internal_8 Segoe_UI Bahnschrift Impact Consolas Georgia",
                         "appearance");
      el.props.setString("fontWeight", "Default", "sel Default Light Regular SemiBold Bold Black", "2_typography");
      el.props.setBool("fontItalic", false, "2_typography", "b");
      el.props.setString("textAlign", "Center", "sel Center Left Right", "2_typography");
      el.props.setBool("wordWrap", false, "2_typography", "b");
      el.props.setFloat("letterSpacing", 0.0f, -10.0f, 40.0f, "2_typography");
      el.props.setFloat("lineSpacing", 1.0f, 0.6f, 2.5f, "2_typography");
      el.props.setFloat("outlineWidth", 0.0f, 0.0f, 12.0f, "2_typography");
      el.props.setColorArgb("outlineColor", {0, 0, 0, 255}, "crgba", "2_typography");
      el.props.setVec2("shadowOffset", {0.0f, 0.0f}, -40.0f, 40.0f, "2_typography");
      el.props.setColorArgb("shadowColor", {0, 0, 0, 180}, "crgba", "2_typography");
      el.props.setString("MaskImage", "", kMaskImageChoices, "3_mask");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "3_mask");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "3_mask");
      break;
    }

    case ElementType::BlurEffect: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Add);
      el.props.setString("blendModeContent", "Add", kBlendChoices, "1_appearance");
      el.props.setColorArgb("color", {0, 0, 0, 255}, "crgba", "1_appearance");
      el.props.setInt("sourceCompositionIndex", 1, 0, 5, "1_appearance");
      el.props.setString("MaskImage", "internalres:white", kMaskImageChoices, "1_appearance");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "1_appearance");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "1_appearance");
      el.props.setString("blurType", "DualKawase", "sel DualKawase Gaussian Radial Directional", "2_blur");
      el.props.setFloat("blurRadius", 1.5f, 0.0f, 6.0f, "2_blur");
      el.props.setFloat("blurMultiplier", 4.0f, 1.0f, 6.0f, "2_blur");
      el.props.setFloat("blurAngle", 0.0f, 0.0f, 360.0f, "2_blur");
      el.props.setVec2("blurCenter", {0.5f, 0.5f}, 0.0f, 1.0f, "2_blur");
      el.props.setMVar("measureBlurRadius", MVariableFloat{{{"Nothing", 0.5f, 0.5f}}}, "mvarf 0.0 3.0", "2_blur");
      el.props.setBool("showUnblurredContent", true, "1_appearance");
      el.props.setBool("showUnblurredContentUnder", false, "1_appearance");
      el.props.setVec2("1layerScale", {1.0f, 1.0f}, 0.0f, 10.0f, "2_blur");
      el.props.setVec2("2layerScale", {1.05f, 1.05f}, 0.0f, 10.0f, "2_blur");
      el.props.setVec2("3layerScale", {0.0f, 0.0f}, 0.0f, 10.0f, "2_blur");
      el.props.setColorArgb("1layerColor", {255, 255, 255, 255}, "crgba", "2_blur");
      el.props.setColorArgb("2layerColor", {100, 180, 255, 180}, "crgba", "2_blur");
      el.props.setColorArgb("3layerColor", {255, 255, 255, 255}, "crgba", "2_blur");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_appearance");
      break;
    }

    case ElementType::RgbSplitEffect: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::PreMulAlpha);
      el.props.setString("blendModeContent", "Add", kBlendChoices, "1_appearance");
      el.props.setColorArgb("color", {255, 255, 255, 255}, "crgb", "1_appearance");
      el.props.setString("targetImage", "composition:1", "img composition:0", "1_appearance");
      el.props.setBool("showUnblurredContent", true, "1_appearance");
      el.props.setBool("showUnblurredContentUnder", false, "1_appearance");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_appearance");
      el.props.setMVar("splitMultiplier", MVariableFloat::constant(1.5f), "mvarf 0.0 6.0", "2_splitEffect");
      el.props.setMVar("splitAmount", MVariableFloat{{{"BeatRandomShake", 0.5f, 0.5f}}}, "mvarf2 -0.5 0.5", "2_splitEffect");
      el.props.setColorArgb("splitColor0", {255, 0, 0, 255}, "crgb", "2_splitEffect");
      el.props.setColorArgb("splitColor1", {0, 255, 0, 255}, "crgb", "2_splitEffect");
      el.props.setColorArgb("splitColor2", {0, 0, 255, 255}, "crgb", "2_splitEffect");
      break;
    }

    case ElementType::MotionBlurEffect: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::PreMulAlpha);
      el.props.setString("blendModeContent", "Add", kBlendChoices, "1_appearance");
      el.props.setColorArgb("color", {255, 255, 255, 255}, "crgb", "1_appearance");
      el.props.setString("TargetImage", "composition:1", "img composition:0", "1_appearance");
      el.props.setBool("showUnblurredContent", false, "1_appearance");
      el.props.setBool("showUnblurredContentUnder", false, "1_appearance");
      el.props.setMVar("blurAmountMultiplier", MVariableFloat::constant2(1.0f, 1.0f), "mvarf 0.0 3.0", "2_motionBlur");
      el.props.setString("motionSource", "EffectTransform", "_child EffectTransform Manual Temporal Hybrid", "2_motionBlur");
      el.props.setBool("relativeMotionMode", true, "2_motionBlur");
      el.props.setFloat("shutterAngle", 180.0f, 0.0f, 720.0f, "2_motionBlur");
      el.props.setFloat("shutterPhase", 0.0f, -0.5f, 0.5f, "2_motionBlur");
      el.props.setInt("blurSamples", 24, 8, 64, "2_motionBlur");
      el.props.setVec2("blurCenter", {0.5f, 0.5f}, 0.0f, 1.0f, "2_motionBlur");
      el.props.setFloat("manualAngle", 0.0f, 0.0f, 360.0f, "2_motionBlur");
      el.props.setFloat("manualDirectional", 0.0f, 0.0f, 0.5f, "2_motionBlur");
      el.props.setFloat("manualZoom", 0.08f, -0.5f, 0.5f, "2_motionBlur");
      el.props.setFloat("manualSpin", 0.0f, -45.0f, 45.0f, "2_motionBlur");
      el.props.setFloat("trailDecayMs", 120.0f, 10.0f, 1000.0f, "2_motionBlur");
      el.props.setString("trailBlend", "Mix", "sel Mix Lighten Screen", "2_motionBlur");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_appearance");
      break;
    }

    case ElementType::ShakeEffect: {
      el.displayName = "Camera Shake";
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Opaque);
      el.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
      el.props.setColorArgb("color", {255, 255, 255, 255}, "crgba", "1_appearance");
      el.props.setString("wrapX", "Reflect", "sel No Tile Reflect Clamp", "1_appearance");
      el.props.setString("wrapY", "Reflect", "sel No Tile Reflect Clamp", "1_appearance");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_appearance");

      el.props.setString("style", "Normal", "sel Normal Twitchy Jumpy", "2_shakeMaster");
      el.props.setFloat("amplitude", 0.35f, 0.0f, 5.0f, "2_shakeMaster");
      el.props.setMVar("measureAmplitude", MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
      el.props.setFloat("frequency", 6.0f, 0.05f, 30.0f, "2_shakeMaster");
      el.props.setFloat("stillness", 0.70f, 0.0f, 1.0f, "2_shakeMaster");
      el.props.setFloat("twitchFreq", 2.0f, 0.05f, 20.0f, "2_shakeMaster");
      el.props.setFloat("drift", 0.30f, 0.0f, 1.0f, "2_shakeMaster");
      el.props.setFloat("centerBias", 0.0f, 0.0f, 10.0f, "2_shakeMaster");
      el.props.setFloat("zDist", 1.0f, 0.15f, 3.0f, "2_shakeMaster");
      el.props.setInt("octaves", 3, 1, 10, "2_shakeMaster");
      el.props.setFloat("phase", 0.0f, -100.0f, 100.0f, "2_shakeMaster");
      el.props.setFloat("seed", 0.0f, 0.0f, 1000.0f, "2_shakeMaster");
      el.props.setBool("still", false, "2_shakeMaster", "b");

      el.props.setFloat("xRandAmp", 0.18f, 0.0f, 1.0f, "3_axes");
      el.props.setFloat("xRandFreq", 1.0f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("xWaveAmp", 0.0f, 0.0f, 1.0f, "3_axes");
      el.props.setFloat("xWaveFreq", 0.5f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("xPhase", 0.0f, -20.0f, 20.0f, "3_axes");
      el.props.setFloat("yRandAmp", 0.14f, 0.0f, 1.0f, "3_axes");
      el.props.setFloat("yRandFreq", 1.0f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("yWaveAmp", 0.0f, 0.0f, 1.0f, "3_axes");
      el.props.setFloat("yWaveFreq", 0.5f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("yPhase", 0.0f, -20.0f, 20.0f, "3_axes");
      el.props.setFloat("zRandAmp", 0.08f, 0.0f, 1.0f, "3_axes");
      el.props.setFloat("zRandFreq", 1.0f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("zWaveAmp", 0.0f, 0.0f, 1.0f, "3_axes");
      el.props.setFloat("zWaveFreq", 0.5f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("zPhase", 0.0f, -20.0f, 20.0f, "3_axes");
      el.props.setFloat("tiltRandAmp", 3.5f, 0.0f, 45.0f, "3_axes");
      el.props.setFloat("tiltRandFreq", 1.0f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("tiltWaveAmp", 0.0f, 0.0f, 45.0f, "3_axes");
      el.props.setFloat("tiltWaveFreq", 0.5f, 0.1f, 5.0f, "3_axes");
      el.props.setFloat("tiltPhase", 0.0f, -20.0f, 20.0f, "3_axes");
      el.props.setFloat("twitchAmp", 0.0f, 0.0f, 1.0f, "3_axes");

      el.props.setFloat("redAmp", 1.0f, 0.0f, 3.0f, "4_channels");
      el.props.setFloat("greenAmp", 1.0f, 0.0f, 3.0f, "4_channels");
      el.props.setFloat("blueAmp", 1.0f, 0.0f, 3.0f, "4_channels");
      el.props.setFloat("redPhase", 0.0f, -10.0f, 10.0f, "4_channels");
      el.props.setFloat("greenPhase", 0.0f, -10.0f, 10.0f, "4_channels");
      el.props.setFloat("bluePhase", 0.0f, -10.0f, 10.0f, "4_channels");
      el.props.setFloat("rgbRandomness", 0.0f, 0.0f, 2.0f, "4_channels");
      el.props.setFloat("rgbFrequency", 2.0f, 0.05f, 30.0f, "4_channels");
      el.props.setFloat("rgbPhase", 0.0f, 0.0f, 1.0f, "4_channels");

      el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
      el.props.setFloat("moBlurLength", 0.65f, 0.0f, 4.0f, "5_motionAndCrop");
      el.props.setInt("blurSamples", 16, 4, 48, "5_motionAndCrop");
      el.props.setFloat("cropLeft", 0.0f, 0.0f, 0.45f, "5_motionAndCrop");
      el.props.setFloat("cropRight", 0.0f, 0.0f, 0.45f, "5_motionAndCrop");
      el.props.setFloat("cropTop", 0.0f, 0.0f, 0.45f, "5_motionAndCrop");
      el.props.setFloat("cropBottom", 0.0f, 0.0f, 0.45f, "5_motionAndCrop");
      break;
    }

    case ElementType::TwitchEffect: {
      el.displayName = "Twitch";
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Opaque);
      el.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
      el.props.setColorArgb("color", {255, 255, 255, 255}, "crgba", "1_appearance");
      el.props.setString("wrapX", "Reflect", "sel No Tile Reflect Clamp", "1_appearance");
      el.props.setString("wrapY", "Reflect", "sel No Tile Reflect Clamp", "1_appearance");
      el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_appearance");

      el.props.setFloat("amount", 0.0f, 0.0f, 5.0f, "2_twitchMaster");
      el.props.setMVar("measureAmount", MVariableFloat{{{"SoundKeys1", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
      el.props.setFloat("speed", 12.0f, 0.1f, 60.0f, "2_twitchMaster");
      el.props.setMVar("measureSpeed", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 30.0", "2_twitchMaster");
      el.props.setString("twitchMode", "Random", "sel Direct Random Pulse Stutter Smooth", "2_twitchMaster");
      el.props.setFloat("threshold", 0.45f, 0.0f, 0.95f, "2_twitchMaster");
      el.props.setFloat("randomSeed", 0.0f, 0.0f, 10000.0f, "2_twitchMaster");
      el.props.setFloat("timePhase", 0.0f, -100.0f, 100.0f, "2_twitchMaster");
      el.props.setBool("motionBlur", true, "2_twitchMaster", "b");
      el.props.setFloat("moBlurLength", 0.65f, 0.0f, 4.0f, "2_twitchMaster");
      el.props.setInt("blurSamples", 12, 4, 32, "2_twitchMaster");

      el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
      el.props.setBool("enableScale", true, "3_twitchEnable", "b");
      el.props.setBool("enableLight", true, "3_twitchEnable", "b");
      el.props.setBool("enableColor", false, "3_twitchEnable", "b");
      el.props.setBool("enableBlur", true, "3_twitchEnable", "b");
      el.props.setBool("enableSlice", false, "3_twitchEnable", "b");

      el.props.setMVar("measureSlide", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "4_twitchSlideScale");
      el.props.setFloat("slideAmount", 0.22f, 0.0f, 1.5f, "4_twitchSlideScale");
      el.props.setString("slideDirection", "Both",
                         "sel Both Horizontal Vertical Diagonal Up Down Left Right CustomAngle",
                         "4_twitchSlideScale");
      el.props.setFloat("slideAngle", 90.0f, 0.0f, 360.0f, "4_twitchSlideScale");
      el.props.setFloat("slideRandomness", 1.0f, 0.0f, 1.0f, "4_twitchSlideScale");
      el.props.setFloat("slideRgbSplit", 0.35f, 0.0f, 2.0f, "4_twitchSlideScale");
      el.props.setFloat("slideRgbAngle", 0.0f, 0.0f, 360.0f, "4_twitchSlideScale");
      el.props.setBool("slideRgbAutoAngle", true, "4_twitchSlideScale", "b");
      el.props.setMVar("measureScale", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "4_twitchSlideScale");
      el.props.setFloat("scaleAmount", 0.18f, 0.0f, 1.5f, "4_twitchSlideScale");
      el.props.setString("scaleDirection", "ZoomIn", "sel ZoomIn ZoomOut Both", "4_twitchSlideScale");
      el.props.setFloat("scaleRotation", 3.0f, 0.0f, 45.0f, "4_twitchSlideScale");
      el.props.setFloat("scaleRandomness", 1.0f, 0.0f, 1.0f, "4_twitchSlideScale");

      el.props.setMVar("measureLight", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "5_twitchLightColor");
      el.props.setFloat("lightAmount", 0.55f, 0.0f, 3.0f, "5_twitchLightColor");
      el.props.setString("lightBehavior", "Brighten", "sel Brighten Darken Both", "5_twitchLightColor");
      el.props.setColorArgb("lightTint", {255, 255, 255, 255}, "crgba", "5_twitchLightColor");
      el.props.setFloat("lightVignette", 0.20f, 0.0f, 1.0f, "5_twitchLightColor");
      el.props.setFloat("lightRandomness", 1.0f, 0.0f, 1.0f, "5_twitchLightColor");
      el.props.setMVar("measureColor", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "5_twitchLightColor");
      el.props.setFloat("colorAmount", 0.55f, 0.0f, 1.0f, "5_twitchLightColor");
      el.props.setString("colorMode", "HueShift", "sel HueShift Tint Invert ChannelSwap", "5_twitchLightColor");
      el.props.setColorArgb("colorTint", {255, 70, 180, 255}, "crgba", "5_twitchLightColor");
      el.props.setFloat("colorSaturation", 1.35f, 0.0f, 2.5f, "5_twitchLightColor");
      el.props.setFloat("colorRandomness", 1.0f, 0.0f, 1.0f, "5_twitchLightColor");

      el.props.setMVar("measureBlur", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "6_twitchBlurSlice");
      el.props.setFloat("blurAmount", 0.35f, 0.0f, 1.5f, "6_twitchBlurSlice");
      el.props.setString("blurDirection", "Directional", "sel Directional RadialZoom Isotropic", "6_twitchBlurSlice");
      el.props.setFloat("blurAngle", 0.0f, 0.0f, 360.0f, "6_twitchBlurSlice");
      el.props.setFloat("blurRandomness", 1.0f, 0.0f, 1.0f, "6_twitchBlurSlice");
      el.props.setMVar("measureSlice", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "6_twitchBlurSlice");
      el.props.setFloat("sliceAmount", 0.25f, 0.0f, 1.0f, "6_twitchBlurSlice");
      el.props.setInt("sliceCount", 18, 2, 96, "6_twitchBlurSlice");
      el.props.setFloat("sliceRgbSplit", 0.40f, 0.0f, 2.0f, "6_twitchBlurSlice");
      el.props.setFloat("sliceRandomness", 1.0f, 0.0f, 1.0f, "6_twitchBlurSlice");
      break;
    }

    case ElementType::MirrorEffect: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::PreMulAlpha);
      el.props.setString("TargetImage", "composition:1", "img composition:0", "1_appearance");
      el.props.setString("mirrorMode", "Horizontal", "sel Horizontal Vertical HorizontalAndVertical", "1_appearance");
      el.props.setBool("flipMirror", false, "1_appearance");
      el.props.setColorArgb("color", {255, 255, 255, 255}, "crgba", "1_appearance");
      break;
    }

    case ElementType::AppLogo: {
      el.props.setString("typeFace", "internal_3", "passet internal_0:2131230884 internal_1:2131230885 internal_2:2131230886 internal_3:2131230887", "appearance");
      el.props.setBool("visible", false, "0_general", "pb");
      el.props.setFloat("opacity", 1.0f, 0.0f, 1.0f, "0_general");
      el.props.setColorArgb("color", {255, 255, 255, 160}, "crgba", "0_general");
      break;
    }

    case ElementType::CustomShader: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::PreMulAlpha);
      el.props.setString("TargetImage", "composition:1", "img composition:0", "1_appearance");
      el.props.setString("TargetImage1", "", "img composition:0", "1_appearance");
      el.props.setString("TargetImage2", "", "img composition:0", "1_appearance");
      el.props.setString("TargetImage3", "", "img composition:0", "1_appearance");
      el.props.setString("shaderVertex", "", "etxt", "shader");
      el.props.setString("shaderFragment", "", "etxt", "shader");
      el.props.setString("MaskImage", "", kMaskImageChoices, "3_mask");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "3_mask");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "3_mask");
      break;
    }

    case ElementType::Video: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Alpha);
      el.props.setString("videoPath", "", "asset", "1_video");
      el.props.setString("loopMode", "Loop", "sel Loop Clamp Hide PingPong", "1_video");
      el.props.setFloat("playbackRate", 1.0f, 0.05f, 8.0f, "1_video");
      el.props.setFloat("clipStartSec", 0.0f, 0.0f, 36000.0f, "1_video");
      el.props.setFloat("clipEndSec", -1.0f, -1.0f, 36000.0f, "1_video");
      el.props.setBool("freezeFrame", false, "1_video", "b");
      el.props.setBool("keepAspectRatio", true, "2_appearance", "b");
      el.props.setBool("keepAspectRatioAndCropToFit", false, "2_appearance", "b");
      el.props.setColorHsla("Color", {0.0f, 0.0f, 1.0f, 1.0f}, "2_appearance");
      el.props.setMVar("saturation", MVariableFloat::constant(1.0f), "mvarf 0.0 2.0", "2_appearance");
      el.props.setMVar("measureHdrIntensity", MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 8.0", "2_appearance");
      el.props.setString("MaskImage", "", kMaskImageChoices, "3_mask");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "3_mask");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "3_mask");
      break;
    }

    case ElementType::Shape: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Alpha);
      el.props.setVec2("scale", {0.45f, 0.45f}, 0.0f, 4.0f, "0_general");
      auto& st = el.props.getOrAdd("shapeType");
      st.typeTag = "_child Rectangle Ellipse Ring Polygon Star Line";
      st.groupTag = "1_shape";
      st.value = std::string("Rectangle");
      seedVariantChildren(st, "shapeType", "Rectangle");
      el.props.setBool("keepAspectRatio", true, "1_shape", "b");
      el.props.setFloat("featherPx", 0.0f, 0.0f, 80.0f, "1_shape");

      el.props.setBool("fillEnabled", true, "2_fill", "b");
      el.props.setString("fillType", "Solid", "sel Solid LinearGradient RadialGradient", "2_fill");
      el.props.setColorArgb("fillColor", {255, 255, 255, 255}, "crgba", "2_fill");
      el.props.setColorArgb("fillColorTo", {80, 175, 255, 255}, "crgba", "2_fill");
      el.props.setFloat("gradientAngle", 0.0f, -360.0f, 360.0f, "2_fill");
      el.props.setFloat("fillOpacity", 1.0f, 0.0f, 1.0f, "2_fill");
      el.props.setMVar("measureHdrIntensity", MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 8.0", "2_fill");

      el.props.setBool("strokeEnabled", true, "3_stroke", "b");
      el.props.setColorArgb("strokeColor", {255, 255, 255, 255}, "crgba", "3_stroke");
      el.props.setFloat("strokeWidth", 4.0f, 0.0f, 120.0f, "3_stroke");
      el.props.setFloat("strokeOpacity", 1.0f, 0.0f, 1.0f, "3_stroke");
      el.props.setString("strokeAlign", "Center", "sel Center Inside Outside", "3_stroke");
      el.props.setString("strokeCap", "Round", "sel Butt Round", "3_stroke");
      el.props.setFloat("trimStart", 0.0f, 0.0f, 1.0f, "3_stroke");
      el.props.setFloat("trimEnd", 1.0f, 0.0f, 1.0f, "3_stroke");
      el.props.setFloat("trimOffset", 0.0f, -10.0f, 10.0f, "3_stroke");
      el.props.setFloat("dashCount", 0.0f, 0.0f, 64.0f, "3_stroke");
      el.props.setFloat("dashDuty", 0.5f, 0.05f, 0.95f, "3_stroke");
      el.props.setFloat("dashOffset", 0.0f, -10.0f, 10.0f, "3_stroke");

      el.props.setString("MaskImage", "", kMaskImageChoices, "3_mask");
      el.props.setString("maskMode", "Transparency", kMaskModeChoices, "3_mask");
      el.props.setString("maskSpace", "LocalUV", kMaskSpaceChoices, "3_mask");
      break;
    }

    case ElementType::ParticleForm: {
      el.displayName = "Particle Form";
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Add);
      el.props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 4.0f, "0_general");

      // Base Form distribution
      el.props.setString("distribution", "Grid", "sel Grid Sphere SphereGrid Box Torus ImagePlane Mesh", "1_form");
      el.props.setString("meshAsset", "", "asset", "1_form");
      el.props.setString("meshSampleMode", "Surface", "sel Surface Vertices", "1_form");
      el.props.setInt("gridX", 32, 1, 512, "1_form");
      el.props.setInt("gridY", 1, 1, 512, "1_form");
      el.props.setInt("gridZ", 32, 1, 512, "1_form");
      el.props.setInt("particleCount", 4096, 16, 100000, "1_form");
      el.props.setFloat("sizeX", 520.0f, 10.0f, 2000.0f, "1_form");
      el.props.setFloat("sizeY", 260.0f, 10.0f, 2000.0f, "1_form");
      el.props.setFloat("sizeZ", 520.0f, 10.0f, 2000.0f, "1_form");
      el.props.setFloat("spacing", 1.0f, 0.1f, 4.0f, "1_form");
      el.props.setFloat("torusMinorRadius", 0.35f, 0.05f, 0.95f, "1_form");
      el.props.setBool("boxSurfaceOnly", false, "1_form", "b");
      el.props.setFloat("randomness", 0.0f, 0.0f, 1.0f, "1_form");
      el.props.setInt("seed", 1337, 0, 999999, "1_form");

      // Particle appearance
      el.props.setFloat("particleSize", 5.5f, 0.3f, 80.0f, "2_particle");
      el.props.setString("particleShape", "GlowSphere", "sel GlowSphere Sphere Star BokehRing", "2_particle");
      el.props.setFloat("feather", 0.45f, 0.02f, 1.0f, "2_particle");
      el.props.setColorArgb("particleColor", {115, 215, 255, 255}, "crgba", "2_particle");
      el.props.setColorArgb("particleColor2", {255, 110, 210, 255}, "crgba", "2_particle");
      el.props.setFloat("particleOpacity", 0.90f, 0.0f, 1.0f, "2_particle");
      el.props.setFloat("rimFocus", 0.0f, 0.0f, 1.0f, "2_particle");
      el.props.setFloat("hdrIntensity", 1.35f, 0.0f, 8.0f, "2_particle");

      // Procedural GPU displacement + composable displacement field stack
      el.props.setFloat("displaceStrength", 48.0f, 0.0f, 500.0f, "3_displace");
      el.props.setFloat("noiseScale", 0.006f, 0.0005f, 0.08f, "3_displace");
      el.props.setFloat("animSpeed", 0.45f, 0.0f, 5.0f, "3_displace");
      el.props.setFloat("timeOffset", 0.0f, -100.0f, 100.0f, "3_displace");
      el.props.setBool("displaceClampRadius", false, "3_displace", "b");
      {
        auto& fields = el.props.getOrAdd("displacementFields");
        fields.value = std::string{};
        fields.typeTag = "_dyn";
        fields.groupTag = "3_displace";
      }

      // 3D camera & form orientation
      el.props.setFloat("cameraDistance", 680.0f, 80.0f, 4000.0f, "4_camera");
      el.props.setFloat("perspectiveFov", 55.0f, 15.0f, 120.0f, "4_camera");
      el.props.setFloat("cameraOrbitYaw", 24.0f, -360.0f, 360.0f, "4_camera");
      el.props.setFloat("cameraOrbitPitch", 28.0f, -89.0f, 89.0f, "4_camera");
      el.props.setFloat("formRotateX", 0.0f, -360.0f, 360.0f, "4_camera");
      el.props.setFloat("formRotateY", 0.0f, -360.0f, 360.0f, "4_camera");
      el.props.setFloat("formRotateZ", 0.0f, -360.0f, 360.0f, "4_camera");
      el.props.setBool("dofEnabled", false, "4_camera", "b");
      el.props.setFloat("dofFocusDistance", 680.0f, 80.0f, 4000.0f, "4_camera");
      el.props.setFloat("dofFocusRange", 220.0f, 10.0f, 2000.0f, "4_camera");
      el.props.setFloat("dofMaxBlur", 0.75f, 0.0f, 1.0f, "4_camera");
      el.props.setFloat("dofBokehExpand", 1.2f, 0.0f, 3.0f, "4_camera");

      // Audio-reactive modulation (MVar)
      el.props.setMVar("measureDisplaceStrength", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf -250.0 250.0", "5_audio");
      el.props.setMVar("measureParticleSize", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf -20.0 40.0", "5_audio");
      el.props.setMVar("measureParticleColor", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 1.0", "5_audio");
      el.props.setMVar("measureParticleOpacity", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf -1.0 1.0", "5_audio");
      el.props.setMVar("measureNoiseScale", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf -0.04 0.04", "5_audio");
      el.props.setMVar("measureCameraOrbit", MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf2 -180.0 180.0", "5_audio");
      el.props.setString("audioReactMode", "Off", "sel Off RadialInward RadialOutward RadialBoth", "5_audio");
      el.props.setFloat("audioReactStrength", 0.0f, 0.0f, 500.0f, "5_audio");
      el.props.setBool("audioReactSymmetry", true, "5_audio", "b");
      el.props.setFloat("audioReactFreqRange", 0.65f, 0.1f, 1.0f, "5_audio");
      el.props.setFloat("audioReactHarmonicWarp", 0.35f, 0.0f, 2.0f, "5_audio");

      // Source Layer Map (Image / Composition sampling)
      el.props.setBool("sourceMapEnabled", false, "6_sourceMap", "b");
      el.props.setString("sourceMapImage", "", "img internalres:placeholderart5", "6_sourceMap");
      el.props.setVec2("sourceMapScale", {1.0f, 1.0f}, 0.05f, 8.0f, "6_sourceMap");
      el.props.setVec2("sourceMapOffset", {0.0f, 0.0f}, -2.0f, 2.0f, "6_sourceMap");
      el.props.setBool("sourceMapFlipX", false, "6_sourceMap", "b");
      el.props.setBool("sourceMapFlipY", false, "6_sourceMap", "b");
      el.props.setBool("sourceMapKeepAspect", true, "6_sourceMap", "b");
      el.props.setString("sourceMapWrap", "Clamp", "sel Clamp Repeat", "6_sourceMap");
      el.props.setFloat("sourceColorMix", 1.0f, 0.0f, 1.0f, "6_sourceMap");
      el.props.setString("sourceOpacityChannel", "Alpha", "sel None Alpha Luminance LumaTimesAlpha", "6_sourceMap");
      el.props.setFloat("sourceOpacityStrength", 1.0f, 0.0f, 1.0f, "6_sourceMap");
      el.props.setString("sourceSizeChannel", "None", "sel None Luminance Alpha LumaTimesAlpha", "6_sourceMap");
      el.props.setFloat("sourceSizeMin", 0.25f, 0.0f, 4.0f, "6_sourceMap");
      el.props.setFloat("sourceSizeMax", 1.75f, 0.0f, 4.0f, "6_sourceMap");
      el.props.setBool("sourceSizeInvert", false, "6_sourceMap", "b");
      el.props.setString("sourceVisibilityChannel", "LumaTimesAlpha", "sel None Alpha Luminance LumaTimesAlpha", "6_sourceMap");
      el.props.setFloat("sourceVisibilityThreshold", 0.05f, 0.0f, 1.0f, "6_sourceMap");
      el.props.setFloat("sourceDepthDisplacement", 0.0f, -400.0f, 400.0f, "6_sourceMap");
      break;
    }

    case ElementType::SoundKeys: {
      el.displayName = "Sound Keys";
      el.props.setInt("_id", id, 0, 0, "", "ih");
      el.props.setBool("visible", true, "0_general", "b");
      el.props.setInt("audioProviderIndex", 1, 1, 4, "0_general");
      el.props.setBool("useRawSpectrum", false, "0_general", "b");
      el.props.setBool("autoScaleCeiling", true, "0_general", "b");
      el.props.setFloat("displayCeiling", 50.0f, 10.0f, 2000.0f, "0_general");

      struct RangeDef {
        float minFreq, maxFreq, minAmp, maxAmp;
      };
      constexpr RangeDef kRangeDefs[3] = {
          {0.00f, 0.20f, 2.0f, 70.0f},
          {0.25f, 0.55f, 2.0f, 55.0f},
          {0.60f, 0.95f, 2.0f, 45.0f},
      };
      for (int r = 0; r < 3; ++r) {
        const std::string pfx = "range" + std::to_string(r + 1);
        const std::string grp = std::to_string(r + 1) + "_range" + std::to_string(r + 1);
        el.props.setBool(pfx + "Enabled", true, grp, "b");
        el.props.setFloat(pfx + "MinFreq", kRangeDefs[r].minFreq, 0.0f, 1.0f, grp);
        el.props.setFloat(pfx + "MaxFreq", kRangeDefs[r].maxFreq, 0.0f, 1.0f, grp);
        el.props.setFloat(pfx + "MinAmp", kRangeDefs[r].minAmp, 0.0f, 1000.0f, grp);
        el.props.setFloat(pfx + "MaxAmp", kRangeDefs[r].maxAmp, 1.0f, 2000.0f, grp);
        el.props.setString(pfx + "Mode", "Peak", "sel Average Peak OnOff", grp);
        el.props.setString(pfx + "Falloff", "Exponential", "sel None Linear Exponential Integrate", grp);
        el.props.setFloat(pfx + "AttackMs", 15.0f, 0.0f, 250.0f, grp);
        el.props.setFloat(pfx + "FalloffSec", 0.35f, 0.01f, 5.0f, grp);
        el.props.setFloat(pfx + "OutputMin", 0.0f, -5.0f, 5.0f, grp);
        el.props.setFloat(pfx + "OutputMax", 1.0f, -5.0f, 10.0f, grp);
        el.props.setFloat(pfx + "IntegrateSpeed", 1.0f, 0.05f, 10.0f, grp);
      }
      break;
    }

    case ElementType::Null: {
      el.displayName = "Null Object";
      el.props.setInt("_id", id, 0, 0, "", "ih");
      el.props.setBool("visible", true, "0_general", "b");
      el.props.setFloat("opacity", 1.0f, 0.0f, 1.0f, "0_general");
      el.props.setVec2("position", {0.5f, 0.5f}, -1.0f, 1.0f, "0_general");
      setLegacyChildMVar(el.props, "MeasurePos", "Nothing", 0.5f, 0.5f, kPosMeasureChoices, "0_general");
      el.props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 4.0f, "0_general");
      setLegacyChildMVar(el.props, "measureScale", "Nothing", 0.5f, 0.5f, kAllMeasureChoices, "0_general");
      el.props.setFloat("rotation", 0.0f, -3600.0f, 3600.0f, "0_general");
      setLegacyChildMVar(el.props, "measureRot", "Nothing", 0.5f, 0.5f, kAllMeasureChoices, "0_general");
      el.props.setFloat("inPointSec", 0.0f, 0.0f, 3600.0f, "9_timeline");
      el.props.setFloat("outPointSec", -1.0f, -1.0f, 3600.0f, "9_timeline");
      break;
    }

    default: {
      addBaseElementProperties(el.props, id, iota::core::BlendMode::Alpha);
      break;
    }
  }
  return el;
}

Composition createDefaultComposition(int index) {
  Composition comp;
  comp.id = "comp_" + std::to_string(std::max(0, index));
  comp.version = "10";
  comp.displayName = index == 0 ? "Final Composition" : "Composition " + std::to_string(index);
  comp.props.setString("introBlendMode", "Alpha", "sel Alpha AddAlpha", "2_introOutro");
  comp.props.setFloat("introFadeDuration", 0.0f, 0.0f, 10.0f, "2_introOutro");
  comp.props.setFloat("outroFadeDuration", 0.0f, 0.0f, 10.0f, "2_introOutro");
  comp.props.setColorArgb("introFadeColor", {0, 0, 0, 223}, "crgba", "2_introOutro");
  comp.props.setBool("allowRecursion", false, "0_general");
  comp.props.setFloat("startOffsetSec", 0.0f, 0.0f, 3600.0f, "9_timeline");
  comp.props.setFloat("durationSec", 0.0f, 0.0f, 3600.0f, "9_timeline");
  if (index == 0) {
    comp.props.setBool("hdrPipeline", true, "3_hdrPost", "b");
    comp.props.setString("tonemapMode", "None", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
    comp.props.setFloat("exposureEv", 0.0f, -4.0f, 4.0f, "3_hdrPost");
    comp.props.setBool("bloomEnabled", false, "3_hdrPost", "b");
    comp.props.setFloat("bloomThreshold", 0.90f, 0.0f, 5.0f, "3_hdrPost");
    comp.props.setFloat("bloomSoftKnee", 0.50f, 0.0f, 1.0f, "3_hdrPost");
    comp.props.setFloat("bloomIntensity", 0.50f, 0.0f, 4.0f, "3_hdrPost");
    comp.props.setMVar("measureBloomIntensity",
                       MVariableFloat{{{"Nothing", 0.5f, 0.0f}}},
                       "mvarf 0.0 3.0",
                       "3_hdrPost");
    comp.props.setFloat("bloomRadius", 0.72f, 0.10f, 0.98f, "3_hdrPost");
    comp.props.setFloat("bloomAnamorphic", 0.0f, 0.0f, 1.0f, "3_hdrPost");
    comp.props.setColorArgb("bloomTint", {255, 255, 255, 255}, "crgb", "3_hdrPost");
    comp.props.setFloat("contrast", 1.0f, 0.5f, 2.0f, "3_hdrPost");
    comp.props.setFloat("saturation", 1.0f, 0.0f, 2.0f, "3_hdrPost");
    comp.props.setFloat("gamma", 1.0f, 0.4f, 2.5f, "3_hdrPost");
    comp.props.setFloat("vignette", 0.0f, 0.0f, 1.0f, "3_hdrPost");
  }
  return comp;
}

Project createStarterProject() {
  Project proj;
  proj.version = "10";
  proj.templateId = 0;

  // Composition 0: Final output (AudioProvider + SoundKeys + Background Image + Particles + Bars + Text)
  Composition finalComp = createDefaultComposition(0);
  finalComp.props.setString("tonemapMode", "ACES", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
  finalComp.props.setBool("bloomEnabled", true, "3_hdrPost", "b");
  finalComp.props.setFloat("bloomThreshold", 0.85f, 0.0f, 5.0f, "3_hdrPost");
  finalComp.props.setFloat("bloomIntensity", 0.45f, 0.0f, 4.0f, "3_hdrPost");
  finalComp.props.setFloat("bloomRadius", 0.72f, 0.10f, 0.98f, "3_hdrPost");

  finalComp.elements.push_back(createDefaultElement(ElementType::AudioProvider));
  finalComp.elements.push_back(createDefaultElement(ElementType::SoundKeys));

  Element bg = createDefaultElement(ElementType::Image);
  bg.displayName = "Background";
  bg.props.setColorHsla("Color", {0.62f, 0.55f, 0.14f, 1.0f}, "2_color");
  bg.props.setColorHsla("ColorTo", {0.82f, 0.65f, 0.28f, 1.0f}, "2_color");
  bg.props.getOrAdd("MeasureColorBlend").getOrAddChild("measureWhat").value = std::string("Beat");
  finalComp.elements.push_back(std::move(bg));

  Element particles = createDefaultElement(ElementType::Particles);
  particles.displayName = "Reactive Particles";
  particles.props.setFloat("hdrIntensity", 1.8f, 0.0f, 16.0f, "appearance");
  finalComp.elements.push_back(std::move(particles));

  Element bars = createDefaultElement(ElementType::Bars);
  bars.displayName = "Circular Spectrum";
  bars.props.setFloat("hdrIntensity", 1.65f, 0.0f, 16.0f, "1_bars");
  finalComp.elements.push_back(std::move(bars));

  Element titleText = createDefaultElement(ElementType::Text);
  titleText.displayName = "Track Label";
  finalComp.elements.push_back(std::move(titleText));

  proj.compositions.push_back(std::move(finalComp));
  ensureCompositionIds(proj);
  return proj;
}

std::string allocateFreshCompositionId(const Project& project) {
  auto idExists = [&](std::string_view candidate) {
    for (const auto& c : project.compositions) {
      if (c.id == candidate) return true;
    }
    return false;
  };
  int nextNum = static_cast<int>(project.compositions.size());
  for (const auto& c : project.compositions) {
    if (c.id.rfind("comp_", 0) == 0 && c.id.size() > 5) {
      bool allDigits = true;
      for (size_t i = 5; i < c.id.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(c.id[i]))) {
          allDigits = false;
          break;
        }
      }
      if (allDigits) {
        const int parsed = std::atoi(c.id.c_str() + 5);
        if (parsed >= nextNum) nextNum = parsed + 1;
      }
    }
  }
  std::string candidate = "comp_" + std::to_string(std::max(0, nextNum));
  while (idExists(candidate)) {
    ++nextNum;
    candidate = "comp_" + std::to_string(nextNum);
  }
  return candidate;
}

void ensureCompositionIds(Project& project) {
  std::vector<std::string> seen;
  seen.reserve(project.compositions.size());
  auto isUsed = [&](std::string_view s) {
    for (const auto& x : seen) {
      if (x == s) return true;
    }
    return false;
  };
  for (size_t i = 0; i < project.compositions.size(); ++i) {
    auto& c = project.compositions[i];
    if (c.id.empty() || isUsed(c.id)) {
      std::string cand = "comp_" + std::to_string(i);
      int suffix = static_cast<int>(i);
      while (isUsed(cand)) {
        ++suffix;
        cand = "comp_" + std::to_string(suffix);
      }
      c.id = std::move(cand);
    }
    seen.push_back(c.id);
  }
  if (!project.compositions.empty()) {
    if (project.metadata.mainCompositionId.empty() ||
        findCompositionIndexById(project, project.metadata.mainCompositionId) < 0) {
      project.metadata.mainCompositionId = project.compositions[0].id;
    }
  } else {
    project.metadata.mainCompositionId.clear();
  }
}

std::string formatCompIdUri(std::string_view compId) {
  return "comp:" + std::string(compId);
}

std::optional<std::string_view> parseCompIdUri(std::string_view uri) noexcept {
  constexpr std::string_view kPrefix = "comp:";
  if (uri.size() <= kPrefix.size()) return std::nullopt;
  for (size_t i = 0; i < kPrefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(uri[i])) != kPrefix[i]) {
      return std::nullopt;
    }
  }
  const std::string_view id = uri.substr(kPrefix.size());
  return id.empty() ? std::nullopt : std::optional<std::string_view>(id);
}

int findCompositionIndexById(const Project& project, std::string_view compId) noexcept {
  if (compId.empty()) return -1;
  for (size_t i = 0; i < project.compositions.size(); ++i) {
    if (project.compositions[i].id == compId) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int resolveCompositionRefIndex(const Project& project, std::string_view uri) noexcept {
  if (auto stableId = parseCompIdUri(uri)) {
    return findCompositionIndexById(project, *stableId);
  }
  constexpr std::string_view kLegacy = "composition:";
  if (uri.size() <= kLegacy.size()) return -1;
  for (size_t i = 0; i < kLegacy.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(uri[i])) != kLegacy[i]) {
      return -1;
    }
  }
  const std::string_view tail = uri.substr(kLegacy.size());
  int idx = 0;
  for (char ch : tail) {
    if (!std::isdigit(static_cast<unsigned char>(ch))) return -1;
    idx = idx * 10 + (ch - '0');
  }
  // Legacy "composition:0" is reserved for inline canvas-below capture
  if (idx <= 0 || idx >= static_cast<int>(project.compositions.size())) {
    return -1;
  }
  return idx;
}

int resolveMainCompositionIndex(const Project& project) noexcept {
  if (project.compositions.empty()) return -1;
  if (!project.metadata.mainCompositionId.empty()) {
    const int idx = findCompositionIndexById(project, project.metadata.mainCompositionId);
    if (idx >= 0) return idx;
  }
  return 0;
}

int effectiveCompositionWidth(const Project& project, int compIdx) noexcept {
  if (compIdx >= 0 && compIdx < static_cast<int>(project.compositions.size())) {
    const int cw = project.compositions[static_cast<size_t>(compIdx)].width;
    if (cw >= 16) return cw;
  }
  return std::max(16, project.metadata.previewWidth);
}

int effectiveCompositionHeight(const Project& project, int compIdx) noexcept {
  if (compIdx >= 0 && compIdx < static_cast<int>(project.compositions.size())) {
    const int ch = project.compositions[static_cast<size_t>(compIdx)].height;
    if (ch >= 16) return ch;
  }
  return std::max(16, project.metadata.previewHeight);
}

int effectiveCompositionFps(const Project& project, int compIdx) noexcept {
  if (compIdx >= 0 && compIdx < static_cast<int>(project.compositions.size())) {
    const int cf = project.compositions[static_cast<size_t>(compIdx)].fps;
    if (cf >= 1) return std::clamp(cf, 1, 240);
  }
  return std::clamp(project.metadata.targetFps, 1, 240);
}

namespace {

int countUriInEntry(const PropertyEntry& entry, std::string_view uri) noexcept {
  int count = 0;
  if (const auto* s = std::get_if<std::string>(&entry.value); s != nullptr && *s == uri) {
    ++count;
  }
  for (const auto& ch : entry.children) {
    count += countUriInEntry(ch.entry, uri);
  }
  return count;
}

void rewriteUriInEntry(PropertyEntry& entry, std::string_view oldUri, std::string_view newUri) {
  if (auto* s = std::get_if<std::string>(&entry.value); s != nullptr && *s == oldUri) {
    *s = std::string(newUri);
  }
  for (auto& ch : entry.children) {
    rewriteUriInEntry(ch.entry, oldUri, newUri);
  }
}

bool eqIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

void setUriPropertyPreservingMeta(PropertyBag& bag,
                                 std::string_view preferredKey,
                                 std::string_view uri,
                                 std::string_view defaultTypeTag,
                                 std::string_view defaultGroup) {
  for (auto& item : bag.items()) {
    if (eqIgnoreCaseAscii(item.key, preferredKey)) {
      item.entry.value = std::string(uri);
      return;
    }
  }
  bag.setString(preferredKey, uri, defaultTypeTag, defaultGroup);
}

}  // namespace

int countAssetReferences(const Project& project, std::string_view assetUri) noexcept {
  if (assetUri.empty()) {
    return 0;
  }
  int total = 0;
  for (const auto& comp : project.compositions) {
    for (const auto& item : comp.props.items()) {
      total += countUriInEntry(item.entry, assetUri);
    }
    for (const auto& el : comp.elements) {
      for (const auto& item : el.props.items()) {
        total += countUriInEntry(item.entry, assetUri);
      }
    }
  }
  return total;
}

bool renameLocalAsset(Project& project, std::string_view oldName, std::string_view newName) {
  if (oldName.empty() || newName.empty() || oldName == newName ||
      newName == "." || newName == ".." ||
      newName.find_first_of("/\\\0", 0, 3) != std::string_view::npos) {
    return false;
  }
  const std::string oldKey(oldName);
  const std::string newKey(newName);
  auto it = project.localAssets.find(oldKey);
  if (it == project.localAssets.end() || project.localAssets.find(newKey) != project.localAssets.end()) {
    return false;
  }

  auto bytes = std::move(it->second);
  project.localAssets.erase(it);
  project.localAssets.emplace(newKey, std::move(bytes));

  if (auto fit = project.metadata.assetFolders.find(oldKey); fit != project.metadata.assetFolders.end()) {
    std::string folder = std::move(fit->second);
    project.metadata.assetFolders.erase(fit);
    project.metadata.assetFolders.emplace(newKey, std::move(folder));
  }

  const std::string oldUri = "local:" + oldKey;
  const std::string newUri = "local:" + newKey;
  for (auto& comp : project.compositions) {
    for (auto& item : comp.props.items()) {
      rewriteUriInEntry(item.entry, oldUri, newUri);
    }
    for (auto& el : comp.elements) {
      for (auto& item : el.props.items()) {
        rewriteUriInEntry(item.entry, oldUri, newUri);
      }
    }
  }
  return true;
}

int removeUnusedLocalAssets(Project& project) {
  int removed = 0;
  for (auto it = project.localAssets.begin(); it != project.localAssets.end();) {
    const std::string uri = "local:" + it->first;
    if (countAssetReferences(project, uri) == 0) {
      project.metadata.assetFolders.erase(it->first);
      it = project.localAssets.erase(it);
      ++removed;
    } else {
      ++it;
    }
  }
  return removed;
}

bool endsWithCI(std::string_view text, std::string_view suffix) noexcept {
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

bool isVideoAssetUri(std::string_view uriOrPath) noexcept {
  return endsWithCI(uriOrPath, ".mp4") ||
         endsWithCI(uriOrPath, ".m4v") ||
         endsWithCI(uriOrPath, ".mov") ||
         endsWithCI(uriOrPath, ".webm") ||
         endsWithCI(uriOrPath, ".mkv") ||
         endsWithCI(uriOrPath, ".avi");
}

bool isMeshAssetUri(std::string_view uriOrPath) noexcept {
  return endsWithCI(uriOrPath, ".obj");
}

bool isVertexShaderAssetUri(std::string_view uri) noexcept {
  return endsWithCI(uri, ".vert") || endsWithCI(uri, ".vsh") || endsWithCI(uri, ".vs");
}

bool isShaderAssetUri(std::string_view uri) noexcept {
  return isVertexShaderAssetUri(uri) ||
         endsWithCI(uri, ".glsl") ||
         endsWithCI(uri, ".frag") ||
         endsWithCI(uri, ".fsh") ||
         endsWithCI(uri, ".fs");
}

bool assignAssetToElement(Element& el, std::string_view uri, bool asMask) {
  if (uri.empty()) {
    return false;
  }
  if (asMask) {
    if (el.type == ElementType::Image) {
      setUriPropertyPreservingMeta(el.props, "MaskImage", uri, "img internalres:white", "1_image");
      return true;
    }
    if (el.type == ElementType::BlurEffect) {
      setUriPropertyPreservingMeta(el.props, "MaskImage", uri, "img internalres:white", "1_appearance");
      return true;
    }
    if (el.type == ElementType::Video ||
        el.type == ElementType::Shape ||
        el.type == ElementType::Bars ||
        el.type == ElementType::Text ||
        el.type == ElementType::CustomShader) {
      setUriPropertyPreservingMeta(el.props, "MaskImage", uri, kMaskImageChoices, "3_mask");
      return true;
    }
    return false;
  }

  switch (el.type) {
    case ElementType::Image:
      setUriPropertyPreservingMeta(el.props, "customImage", uri, "img internalres:placeholderart5", "1_image");
      return true;
    case ElementType::Video:
      setUriPropertyPreservingMeta(el.props, "videoPath", uri, "asset", "1_video");
      return true;
    case ElementType::Particles:
      setUriPropertyPreservingMeta(el.props, "customImage", uri, "pimg internalres:particle_blur01", "appearance");
      return true;
    case ElementType::ParticleForm:
      if (isMeshAssetUri(uri)) {
        setUriPropertyPreservingMeta(el.props, "meshAsset", uri, "asset", "1_form");
        el.props.setString("distribution", "Mesh", "sel Grid Sphere Box Torus ImagePlane Mesh", "1_form");
      } else {
        setUriPropertyPreservingMeta(el.props, "sourceMapImage", uri, "img internalres:placeholderart5", "6_sourceMap");
        el.props.setBool("sourceMapEnabled", true, "6_sourceMap", "b");
      }
      return true;
    case ElementType::RgbSplitEffect:
      setUriPropertyPreservingMeta(el.props, "targetImage", uri, "img composition:1", "1_appearance");
      return true;
    case ElementType::MotionBlurEffect:
    case ElementType::MirrorEffect:
      setUriPropertyPreservingMeta(el.props, "TargetImage", uri, "img composition:1", "1_appearance");
      return true;
    case ElementType::CustomShader:
      if (isShaderAssetUri(uri)) {
        const char* propKey = isVertexShaderAssetUri(uri) ? "shaderVertex" : "shaderFragment";
        setUriPropertyPreservingMeta(el.props, propKey, uri, "etxt", "shader");
      } else {
        setUriPropertyPreservingMeta(el.props, "TargetImage", uri, "img composition:1", "1_appearance");
      }
      return true;
    case ElementType::ShakeEffect:
    case ElementType::TwitchEffect:
      setUriPropertyPreservingMeta(el.props, "TargetImage", uri, "img composition:0", "1_appearance");
      return true;
    default:
      return false;
  }
}

} // namespace iota::model
