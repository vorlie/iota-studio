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

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace iota::engine {

enum class VideoPixelLayout {
  None = 0,
  Yuv420P = 1,
  Yuva420P = 2,
  Rgba8 = 3,
};

enum class VideoColorSpace {
  Bt709 = 0,
  Bt601 = 1,
  Bt2020 = 2,
};

struct VideoStreamInfo {
  int width = 0;
  int height = 0;
  double durationSec = 0.0;
  double fps = 30.0;
  bool hasAlpha = false;
  bool hasAudio = false;
  VideoColorSpace colorSpace = VideoColorSpace::Bt709;
  bool fullRange = false;
  std::string codecName;
};

struct DecodedVideoFrame {
  int width = 0;
  int height = 0;
  int uvWidth = 0;
  int uvHeight = 0;
  double ptsSec = 0.0;
  uint64_t frameSerial = 0;
  VideoPixelLayout layout = VideoPixelLayout::None;
  VideoColorSpace colorSpace = VideoColorSpace::Bt709;
  bool fullRange = false;
  std::vector<uint8_t> planeY;
  std::vector<uint8_t> planeU;
  std::vector<uint8_t> planeV;
  std::vector<uint8_t> planeA;
  int strideY = 0;
  int strideU = 0;
  int strideV = 0;
  int strideA = 0;
};

/// Maps composition-local time and clip properties to source media timestamp in seconds.
[[nodiscard]] inline double computeVideoSourceTimeSec(double compLocalTime,
                                                      double inPointSec,
                                                      double clipStartSec,
                                                      double clipEndSec,
                                                      double durationSec,
                                                      double playbackRate,
                                                      std::string_view loopMode,
                                                      bool freezeFrame,
                                                      bool& outVisible) noexcept {
  outVisible = true;
  const double startC = std::max(0.0, clipStartSec);
  double rawEnd = 0.0;
  if (clipEndSec > startC + 1e-4) {
    rawEnd = (durationSec > 0.0) ? std::min(clipEndSec, durationSec) : clipEndSec;
  } else if (durationSec > 0.0) {
    rawEnd = durationSec;
  }

  if (freezeFrame) {
    return startC;
  }

  const double rate = std::max(0.0, playbackRate);
  const double elapsed = std::max(0.0, compLocalTime - std::max(0.0, inPointSec)) * rate;
  const double span = (rawEnd > startC + 1e-4) ? (rawEnd - startC) : 0.0;
  if (span <= 1e-4) {
    return startC + elapsed;
  }

  auto eqCI = [](std::string_view a, std::string_view b) noexcept -> bool {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(a[i])) !=
          std::tolower(static_cast<unsigned char>(b[i]))) {
        return false;
      }
    }
    return true;
  };

  if (eqCI(loopMode, "Clamp")) {
    return startC + std::min(elapsed, span);
  }
  if (eqCI(loopMode, "Hide")) {
    if (elapsed >= span) {
      outVisible = false;
      return rawEnd;
    }
    return startC + elapsed;
  }
  if (eqCI(loopMode, "PingPong")) {
    const double twoSpan = 2.0 * span;
    double m = std::fmod(elapsed, twoSpan);
    if (m < 0.0) m += twoSpan;
    return (m <= span) ? (startC + m) : (startC + twoSpan - m);
  }

  double m = std::fmod(elapsed, span);
  if (m < 0.0) m += span;
  return startC + m;
}

class IVideoDecoder {
 public:
  virtual ~IVideoDecoder() = default;

  virtual bool openFromFile(const std::filesystem::path& path,
                            std::string* outError = nullptr) = 0;

  virtual bool openFromMemory(iota::model::SharedBytes bytes,
                              std::string_view hintName = {},
                              std::string* outError = nullptr) = 0;

  virtual void close() = 0;

  [[nodiscard]] virtual bool isOpen() const noexcept = 0;
  [[nodiscard]] virtual const VideoStreamInfo& info() const noexcept = 0;

  /// Synchronous frame-accurate decode for offline VideoExportSession & deterministic tests.
  virtual std::shared_ptr<const DecodedVideoFrame> decodeFrameExactSync(
      double timeSec,
      std::string* outError = nullptr) = 0;

  /// Non-blocking cache lookup + background decode trigger for real-time studio playback.
  virtual std::shared_ptr<const DecodedVideoFrame> requestFrameAsync(
      double timeSec,
      std::string* outError = nullptr) = 0;
};

[[nodiscard]] std::unique_ptr<IVideoDecoder> createVideoDecoder();
[[nodiscard]] bool isLibavDecoderAvailable() noexcept;

}  // namespace iota::engine
