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

#include "doctest/doctest.h"

#include "iota/audio/audio_engine.hpp"
#include "iota/core/utf8_path.hpp"
#include "iota/engine/scene_renderer.hpp"
#include "iota/engine/video_decoder.hpp"
#include "iota/model/property_docs.hpp"
#include "iota/model/scene.hpp"
#include "iota/rhi/gl45_device.hpp"

#ifdef IOTA_ENABLE_MCP
#include "iota/mcp/mcp_server.hpp"
#include "iota/mcp/studio_session.hpp"
#include <nlohmann/json.hpp>
#endif

#include <GLFW/glfw3.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

bool generateRedBlueTestMp4(const std::filesystem::path& outPath) {
#ifdef _WIN32
  constexpr const char* kNullRedirect = " >NUL 2>&1";
#else
  constexpr const char* kNullRedirect = " >/dev/null 2>&1";
#endif
  std::string cmd =
      "ffmpeg -y -v error "
      "-f lavfi -i color=c=red:s=64x64:d=0.5:r=25 "
      "-f lavfi -i color=c=blue:s=64x64:d=0.5:r=25 "
      "-filter_complex \"[0:v][1:v]concat=n=2:v=1:a=0\" "
      "-pix_fmt yuv420p -c:v libx264 -g 5 \"" +
      iota::core::pathToUtf8(outPath) + "\"" + kNullRedirect;
  if (std::system(cmd.c_str()) == 0 && iota::core::pathExistsNoThrow(outPath)) {
    return true;
  }
  cmd =
      "ffmpeg -y -v error "
      "-f lavfi -i color=c=red:s=64x64:d=0.5:r=25 "
      "-f lavfi -i color=c=blue:s=64x64:d=0.5:r=25 "
      "-filter_complex \"[0:v][1:v]concat=n=2:v=1:a=0\" "
      "-pix_fmt yuv420p -c:v mpeg4 \"" +
      iota::core::pathToUtf8(outPath) + "\"" + kNullRedirect;
  return std::system(cmd.c_str()) == 0 && iota::core::pathExistsNoThrow(outPath);
}

struct ScopedTempFile {
  std::filesystem::path path;
  ~ScopedTempFile() {
    if (!path.empty()) {
      std::error_code ec;
      std::filesystem::remove(path, ec);
    }
  }
};

}  // namespace

TEST_CASE("ElementType::Video defaults, docs, portable media paths, and time mapping") {
  using namespace iota::model;
  using namespace iota::engine;

  CHECK(elementTypeFromString("Video") == ElementType::Video);
  CHECK(elementTypeToString(ElementType::Video) == "Video");
  CHECK(elementSupportsTimelineTrim(ElementType::Video));
  CHECK(isVideoAssetUri("intro.mp4"));
  CHECK(isVideoAssetUri("local:LoopClip.WEBM"));
  CHECK_FALSE(isVideoAssetUri("logo.png"));

  auto el = createDefaultElement(ElementType::Video);
  CHECK(el.type == ElementType::Video);
  CHECK(el.props.contains("videoPath"));
  CHECK(el.props.contains("loopMode"));
  CHECK(el.props.contains("playbackRate"));
  CHECK(el.props.contains("clipStartSec"));
  CHECK(el.props.contains("clipEndSec"));
  CHECK(el.props.contains("freezeFrame"));
  CHECK(el.props.contains("Color"));
  CHECK(el.props.contains("saturation"));
  CHECK(el.props.contains("MaskImage"));

  CHECK(assignAssetToElement(el, "media/intro.mp4", false));
  CHECK(el.props.getString("videoPath") == "media/intro.mp4");
  CHECK(assignAssetToElement(el, "internalres:vignette80", true));
  CHECK(el.props.getString("MaskImage") == "internalres:vignette80");

  CHECK(getElementDoc(ElementType::Video).type == ElementType::Video);
  CHECK(findPropertyDoc(ElementType::Video, "videoPath") != nullptr);
  CHECK(findPropertyDoc(ElementType::Video, "loopMode") != nullptr);
  CHECK(findPropertyDoc(ElementType::Video, "playbackRate") != nullptr);

  // Portable path rewrite & resolution
  const std::filesystem::path projFile =
      std::filesystem::temp_directory_path() / "iota_portable_vid_test" / "scene.iota";
  const std::filesystem::path mediaFile =
      projFile.parent_path() / "clips" / "demo.mp4";
  const std::string rel =
      iota::core::makePortableMediaPath(iota::core::pathToUtf8(mediaFile), projFile);
  CHECK(rel == "clips/demo.mp4");

  // Source timestamp mapping modes
  bool vis = true;
  CHECK(computeVideoSourceTimeSec(2.5, 1.0, 0.2, 2.2, 5.0, 1.0, "Loop", false, vis) == doctest::Approx(1.7));
  CHECK(vis);
  CHECK(computeVideoSourceTimeSec(4.0, 0.0, 0.0, 2.0, 2.0, 1.0, "Clamp", false, vis) == doctest::Approx(2.0));
  CHECK(vis);
  CHECK(computeVideoSourceTimeSec(2.5, 0.0, 0.0, 2.0, 2.0, 1.0, "Hide", false, vis) == doctest::Approx(2.0));
  CHECK_FALSE(vis);
  CHECK(computeVideoSourceTimeSec(3.0, 0.0, 0.0, 2.0, 2.0, 1.0, "PingPong", false, vis) == doctest::Approx(1.0));
  CHECK(vis);
  CHECK(computeVideoSourceTimeSec(9.0, 0.0, 0.75, 2.0, 2.0, 2.0, "Loop", true, vis) == doctest::Approx(0.75));
  CHECK(vis);
}

TEST_CASE("IVideoDecoder file, memory SharedBytes, duplicate-PTS skip, and async decode") {
  if (!iota::engine::isLibavDecoderAvailable()) {
    MESSAGE("Skipping libav IVideoDecoder test (IOTA_HAS_LIBAV == 0).");
    return;
  }

  ScopedTempFile tmpMp4{
      std::filesystem::temp_directory_path() / "iota_test_red_blue_video.mp4"};
  if (!generateRedBlueTestMp4(tmpMp4.path)) {
    MESSAGE("Skipping libav IVideoDecoder test (ffmpeg CLI test generator unavailable).");
    return;
  }

  auto dec = iota::engine::createVideoDecoder();
  std::string err;
  REQUIRE_MESSAGE(dec->openFromFile(tmpMp4.path, &err), err);
  CHECK(dec->isOpen());
  CHECK(dec->info().width == 64);
  CHECK(dec->info().height == 64);
  CHECK(dec->info().durationSec > 0.8);

  auto f0 = dec->decodeFrameExactSync(0.10, &err);
  REQUIRE_MESSAGE(f0 != nullptr, err);
  CHECK(f0->width == 64);
  CHECK(f0->height == 64);
  CHECK(f0->layout == iota::engine::VideoPixelLayout::Yuv420P);

  // Duplicate-PTS skip must return the identical frameSerial without re-decoding
  auto f0Again = dec->decodeFrameExactSync(0.10, &err);
  REQUIRE_MESSAGE(f0Again != nullptr, err);
  CHECK(f0Again->frameSerial == f0->frameSerial);

  auto f1 = dec->decodeFrameExactSync(0.75, &err);
  REQUIRE_MESSAGE(f1 != nullptr, err);
  CHECK(f1->frameSerial != f0->frameSerial);
  CHECK(f1->ptsSec > f0->ptsSec + 0.3);

  auto fAsync = dec->requestFrameAsync(0.25, &err);
  CHECK(fAsync != nullptr);
  dec->close();
  CHECK_FALSE(dec->isOpen());

  // Open same clip from CoW SharedBytes memory stream (bundled local:* simulation)
  std::ifstream ifs(tmpMp4.path, std::ios::binary | std::ios::ate);
  REQUIRE(ifs.is_open());
  const auto sz = static_cast<size_t>(ifs.tellg());
  ifs.seekg(0, std::ios::beg);
  std::vector<uint8_t> bytes(sz);
  REQUIRE(ifs.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz)).good());

  REQUIRE_MESSAGE(dec->openFromMemory(iota::model::SharedBytes(std::move(bytes)), "clip.mp4", &err), err);
  auto fm = dec->decodeFrameExactSync(0.75, &err);
  REQUIRE(fm != nullptr);
  CHECK(fm->width == 64);
  dec->close();
}

TEST_CASE("OpenGL 4.5 Video planar R8/PBO SceneRenderer playback, offline fallback, and MCP") {
  if (!iota::engine::isLibavDecoderAvailable()) {
    MESSAGE("Skipping libav OpenGL Video test (IOTA_HAS_LIBAV == 0).");
    return;
  }

  ScopedTempFile tmpMp4{
      std::filesystem::temp_directory_path() / "iota_test_red_blue_video_gl.mp4"};
  if (!generateRedBlueTestMp4(tmpMp4.path)) {
    MESSAGE("Skipping libav OpenGL Video test (ffmpeg CLI test generator unavailable).");
    return;
  }

  // Headless OpenGL 4.5 SceneRenderer test (red @ 0.1s, blue @ 0.75s, offline card when missing)
  if (!glfwInit()) {
    FAIL("glfwInit failed");
    return;
  }
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

  GLFWwindow* win = glfwCreateWindow(128, 128, "iota_video_gl_test", nullptr, nullptr);
  REQUIRE(win != nullptr);
  glfwMakeContextCurrent(win);

  iota::rhi::Gl45RenderDevice device;
  REQUIRE(device.initialize());
  iota::engine::SceneRenderer renderer;
  REQUIRE(renderer.initialize(&device));
  iota::audio::AudioEngine audio;

  constexpr int kW = 128;
  constexpr int kH = 128;
  auto readRgba = [&]() {
    std::vector<uint8_t> px;
    int rw = 0, rh = 0;
    REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, px, true));
    return px;
  };
  auto sumChannel = [](const std::vector<uint8_t>& rgba, int ch) -> int64_t {
    int64_t s = 0;
    for (size_t i = 0; i + 3 < rgba.size(); i += 4u) {
      s += rgba[i + static_cast<size_t>(ch)];
    }
    return s;
  };

  {
    iota::model::Project proj;
    proj.version = "10";
    proj.compositions.push_back(iota::model::createDefaultComposition(0));
    proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;

    auto vidEl = iota::model::createDefaultElement(iota::model::ElementType::Video);
    const int vidRid = vidEl.runtimeId();
    vidEl.props.setString("videoPath", iota::core::pathToUtf8(tmpMp4.path), "asset", "1_video");
    proj.compositions[0].elements.push_back(std::move(vidEl));

    renderer.resetSimulation();
    iota::engine::RenderFrameStats st0;
    REQUIRE(renderer.renderFrame(
        proj, audio, {1.0f / 60.0f, 0.10, 0.10, true, 0.0f, false, 60.0f}, kW, kH, {}, &st0));
    CHECK(st0.lastError.empty());
    const auto pxRed = readRgba();
    CHECK(sumChannel(pxRed, 0) > sumChannel(pxRed, 2) + 50000);

    const auto statusOpt = renderer.queryVideoLayerStatus(vidRid);
    REQUIRE(statusOpt.has_value());
    CHECK(statusOpt->open);
    CHECK_FALSE(statusOpt->offline);
    CHECK(statusOpt->width == 64);
    CHECK(statusOpt->height == 64);

    iota::engine::RenderFrameStats st1;
    REQUIRE(renderer.renderFrame(
        proj, audio, {1.0f / 60.0f, 0.75, 0.75, true, 0.0f, false, 60.0f}, kW, kH, {}, &st1));
    CHECK(st1.lastError.empty());
    const auto pxBlue = readRgba();
    CHECK(sumChannel(pxBlue, 2) > sumChannel(pxBlue, 0) + 50000);

    // Offline media card fallback
    proj.compositions[0].elements[0].props.setString(
        "videoPath", "/nonexistent_iota_test_clip_99999.mp4", "asset", "1_video");
    REQUIRE(renderer.renderFrame(
        proj, audio, {1.0f / 60.0f, 0.10, 0.10, true, 0.0f, false, 60.0f}, kW, kH));
    const auto pxOffline = readRgba();
    CHECK(sumChannel(pxOffline, 0) > 10000);
    const auto offStatus = renderer.queryVideoLayerStatus(vidRid);
    REQUIRE(offStatus.has_value());
    CHECK(offStatus->offline);
  }

  renderer.shutdown();
  device.shutdown();
  glfwDestroyWindow(win);
  glfwTerminate();

#ifdef IOTA_ENABLE_MCP
  {
    iota::mcp::HeadlessStudioSession session;
    iota::mcp::McpServer server(session);
    auto exec = [&](int id, const std::string& name, const nlohmann::json& args) {
      auto opt = server.handleJsonRpcMessage({
          {"jsonrpc", "2.0"},
          {"id", id},
          {"method", "tools/call"},
          {"params", {{"name", name}, {"arguments", args}}},
      });
      REQUIRE(opt.has_value());
      return *opt;
    };

    REQUIRE(!exec(1, "project_new", {{"name", "MCP Video"}})["result"]["isError"].get<bool>());
    auto addV = exec(2, "layer_add", {{"element_type", "Video"}, {"name", "Intro"}});
    REQUIRE(!addV["result"]["isError"].get<bool>());
    const int vidIdx = nlohmann::json::parse(addV["result"]["content"][0]["text"].get<std::string>())["element_index"].get<int>();

    auto setV = exec(3, "layer_set_properties",
                     {{"composition_index", 0},
                      {"element_index", vidIdx},
                      {"properties", {{"videoPath", iota::core::pathToUtf8(tmpMp4.path)}}}});
    REQUIRE(!setV["result"]["isError"].get<bool>());

    auto prev = exec(4, "render_preview_frame",
                     {{"width", 64}, {"height", 64}, {"time_sec", 0.1}, {"pre_roll_frames", 0}, {"return_image", false}});
    REQUIRE(!prev["result"]["isError"].get<bool>());
    const auto prevJson = nlohmann::json::parse(prev["result"]["content"][0]["text"].get<std::string>());
    CHECK(prevJson["last_error"] == "");
    session.releaseGraphicsContext();
  }
#endif
}
