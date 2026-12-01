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

#include "iota/engine/video_decoder.hpp"

namespace iota::engine {

namespace {

class StubVideoDecoder final : public IVideoDecoder {
 public:
  bool openFromFile(const std::filesystem::path&, std::string* outError) override {
    if (outError) {
      *outError = "Video layer decoding requires FFmpeg libav* support (not enabled in this build).";
    }
    return false;
  }

  bool openFromMemory(iota::model::SharedBytes, std::string_view, std::string* outError) override {
    if (outError) {
      *outError = "Video layer decoding requires FFmpeg libav* support (not enabled in this build).";
    }
    return false;
  }

  void close() override {}
  bool isOpen() const noexcept override { return false; }
  const VideoStreamInfo& info() const noexcept override { return info_; }

  std::shared_ptr<const DecodedVideoFrame> decodeFrameExactSync(double, std::string* outError) override {
    if (outError) {
      *outError = "Video layer decoding is disabled in this build.";
    }
    return nullptr;
  }

  std::shared_ptr<const DecodedVideoFrame> requestFrameAsync(double, std::string* outError) override {
    if (outError) {
      *outError = "Video layer decoding is disabled in this build.";
    }
    return nullptr;
  }

 private:
  VideoStreamInfo info_{};
};

}  // namespace

std::unique_ptr<IVideoDecoder> createVideoDecoder() {
  return std::make_unique<StubVideoDecoder>();
}

bool isLibavDecoderAvailable() noexcept {
  return false;
}

}  // namespace iota::engine
