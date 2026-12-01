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
#include "iota/engine/scene_renderer.hpp"
#include "iota/model/property_docs.hpp"
#include "iota/model/scene.hpp"
#include "iota/rhi/gl45_device.hpp"

#ifdef IOTA_ENABLE_MCP
#include "iota/mcp/mcp_server.hpp"
#include "iota/mcp/studio_session.hpp"
#include <nlohmann/json.hpp>
#endif

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

TEST_CASE("ElementType::Shape defaults, primitives, docs, and expanded MaskImage assignment") {
  using namespace iota::model;

  CHECK(elementTypeFromString("Shape") == ElementType::Shape);
  CHECK(elementTypeToString(ElementType::Shape) == "Shape");
  CHECK(elementSupportsTimelineTrim(ElementType::Shape));

  auto sh = createDefaultElement(ElementType::Shape);
  CHECK(sh.props.contains("shapeType"));
  CHECK(sh.props.contains("fillEnabled"));
  CHECK(sh.props.contains("strokeEnabled"));
  CHECK(sh.props.contains("trimEnd"));
  CHECK(sh.props.contains("dashCount"));
  CHECK(sh.props.contains("MaskImage"));
  CHECK(sh.props.contains("maskMode"));
  CHECK(sh.props.contains("maskSpace"));

  auto* st = sh.props.find("shapeType");
  REQUIRE(st != nullptr);
  seedVariantChildren(*st, "shapeType", "Star");
  CHECK(st->findChild("points") != nullptr);
  CHECK(st->findChild("innerRadius") != nullptr);
  seedVariantChildren(*st, "shapeType", "Ring");
  CHECK(st->findChild("sweepAngle") != nullptr);
  seedVariantChildren(*st, "shapeType", "Line");
  CHECK(st->findChild("lineAngle") != nullptr);
  CHECK(st->findChild("lineLength") != nullptr);

  CHECK(getElementDoc(ElementType::Shape).type == ElementType::Shape);
  CHECK(findPropertyDoc(ElementType::Shape, "shapeType") != nullptr);
  CHECK(findPropertyDoc(ElementType::Shape, "maskSpace") != nullptr);
  CHECK(findPropertyDoc(ElementType::Shape, "trimEnd") != nullptr);

  // composition:0 is excluded from MaskImage choices
  auto img = createDefaultElement(ElementType::Image);
  const auto* imgMask = img.props.find("MaskImage");
  REQUIRE(imgMask != nullptr);
  CHECK(imgMask->typeTag.find("composition:0") == std::string::npos);

  for (ElementType et : {ElementType::Image, ElementType::Video, ElementType::Shape,
                         ElementType::BlurEffect, ElementType::Bars,
                         ElementType::Text, ElementType::CustomShader}) {
    auto el = createDefaultElement(et);
    CHECK(assignAssetToElement(el, "composition:1", true));
    CHECK(el.props.getString("MaskImage") == "composition:1");
  }
}

TEST_CASE("Headless OpenGL 4.5 Shape primitives, Trim Paths, and fixed Mask Pipeline") {
  if (!glfwInit()) {
    FAIL("glfwInit failed");
    return;
  }

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

  GLFWwindow* win = glfwCreateWindow(128, 128, "iota_shape_mask_test", nullptr, nullptr);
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
  auto sumLuma = [](const std::vector<uint8_t>& rgba) -> int64_t {
    int64_t s = 0;
    for (size_t i = 0; i + 3 < rgba.size(); i += 4u) {
      s += rgba[i + 0] + rgba[i + 1] + rgba[i + 2];
    }
    return s;
  };
  auto regionLuma = [&](const std::vector<uint8_t>& rgba, int x0, int y0, int x1, int y1) -> int64_t {
    int64_t s = 0;
    for (int y = std::max(0, y0); y < std::min(kH, y1); ++y) {
      for (int x = std::max(0, x0); x < std::min(kW, x1); ++x) {
        const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(kW) + static_cast<size_t>(x)) * 4u;
        s += rgba[idx + 0] + rgba[idx + 1] + rgba[idx + 2];
      }
    }
    return s;
  };

  SUBCASE("All 6 Shape SDF primitives render cleanly and Trim Paths scale stroke length") {
    for (const char* kind : {"Rectangle", "Ellipse", "Ring", "Polygon", "Star", "Line"}) {
      iota::model::Project proj;
      proj.version = "10";
      proj.compositions.push_back(iota::model::createDefaultComposition(0));
      proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;

      auto sh = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      auto* st = sh.props.find("shapeType");
      REQUIRE(st != nullptr);
      st->value = std::string(kind);
      iota::model::seedVariantChildren(*st, "shapeType", kind);
      sh.props.setVec2("scale", {0.75f, 0.75f}, 0.0f, 4.0f, "0_general");
      sh.props.setColorArgb("fillColor", {255, 220, 120, 255}, "crgba", "2_fill");
      sh.props.setFloat("strokeWidth", 10.0f, 0.0f, 120.0f, "3_stroke");
      proj.compositions[0].elements.push_back(std::move(sh));

      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      REQUIRE(renderer.renderFrame(
          proj, audio, {1.0f / 60.0f, 0.1, 0.1, true, 0.0f, false, 60.0f}, kW, kH, {}, &stats));
      CHECK(stats.lastError.empty());
      CHECK(sumLuma(readRgba()) > 120000);
    }

    // Trim Paths test (stroke-only Rectangle at trimEnd 0.0 vs 0.5 vs 1.0)
    auto renderTrim = [&](float trimEndVal) -> int64_t {
      iota::model::Project proj;
      proj.version = "10";
      proj.compositions.push_back(iota::model::createDefaultComposition(0));
      proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;

      auto sh = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      sh.props.setVec2("scale", {0.7f, 0.7f}, 0.0f, 4.0f, "0_general");
      sh.props.setBool("fillEnabled", false, "2_fill", "b");
      sh.props.setBool("strokeEnabled", true, "3_stroke", "b");
      sh.props.setFloat("strokeWidth", 16.0f, 0.0f, 120.0f, "3_stroke");
      sh.props.setColorArgb("strokeColor", {255, 255, 255, 255}, "crgba", "3_stroke");
      sh.props.setFloat("trimEnd", trimEndVal, 0.0f, 1.0f, "3_stroke");
      proj.compositions[0].elements.push_back(std::move(sh));

      renderer.resetSimulation();
      REQUIRE(renderer.renderFrame(
          proj, audio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, false, 60.0f}, kW, kH));
      return sumLuma(readRgba());
    };
    const int64_t l0 = renderTrim(0.0f);
    const int64_t l50 = renderTrim(0.5f);
    const int64_t l100 = renderTrim(1.0f);
    CHECK(l50 > l0 + 100000);
    CHECK(l100 > l50 + 100000);
  }

  SUBCASE("CanvasSpace masks, InvertedLumaAlpha mattes, no Alpha dark fringe, and broad Bars masking") {
    // 1. CanvasSpace mask on scaled/offset Image
    {
      iota::model::Project proj;
      proj.version = "10";
      proj.compositions.push_back(iota::model::createDefaultComposition(0));
      proj.compositions.push_back(iota::model::createDefaultComposition(1));
      proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;

      // Sub-comp 1: white Shape covering only the right half (x >= 0.5)
      auto maskSh = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      maskSh.props.setBool("keepAspectRatio", false, "1_shape", "b");
      maskSh.props.setBool("strokeEnabled", false, "3_stroke", "b");
      maskSh.props.setVec2("position", {0.75f, 0.5f}, -1.0f, 1.0f, "0_general");
      maskSh.props.setVec2("scale", {0.5f, 1.0f}, 0.0f, 4.0f, "0_general");
      proj.compositions[1].elements.push_back(std::move(maskSh));

      // Comp 0: shifted white Image using composition:1 as CanvasSpace mask
      auto img = iota::model::createDefaultElement(iota::model::ElementType::Image);
      img.props.setString("customImage", "internalres:white", "img", "1_image");
      img.props.setVec2("position", {0.4f, 0.5f}, -1.0f, 1.0f, "0_general");
      img.props.setVec2("scale", {0.8f, 1.0f}, 0.0f, 4.0f, "0_general");
      img.props.setString("MaskImage", "composition:1", "img", "1_image");
      img.props.setString("maskMode", "Transparency", "sel", "1_image");
      img.props.setString("maskSpace", "CanvasSpace", "sel", "1_image");
      proj.compositions[0].elements.push_back(std::move(img));

      renderer.resetSimulation();
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, false, 60.0f}, kW, kH));
      const auto px = readRgba();
      const int64_t leftQuarter = regionLuma(px, 8, 24, 52, 104);
      const int64_t rightMasked = regionLuma(px, 68, 24, 96, 104);
      CHECK(rightMasked > leftQuarter * 4);
    }

    // 2. InvertedLumaAlpha on transparent sub-comp punches a dark center hole with bright border
    {
      iota::model::Project proj;
      proj.version = "10";
      proj.compositions.push_back(iota::model::createDefaultComposition(0));
      proj.compositions.push_back(iota::model::createDefaultComposition(1));
      proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;

      auto holeSh = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      holeSh.props.setBool("strokeEnabled", false, "3_stroke", "b");
      holeSh.props.setVec2("position", {0.5f, 0.5f}, -1.0f, 1.0f, "0_general");
      holeSh.props.setVec2("scale", {0.35f, 0.35f}, 0.0f, 4.0f, "0_general");
      proj.compositions[1].elements.push_back(std::move(holeSh));

      auto img = iota::model::createDefaultElement(iota::model::ElementType::Image);
      img.props.setString("customImage", "internalres:white", "img", "1_image");
      img.props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 4.0f, "0_general");
      img.props.setString("MaskImage", "composition:1", "img", "1_image");
      img.props.setString("maskMode", "InvertedLumaAlpha", "sel", "1_image");
      proj.compositions[0].elements.push_back(std::move(img));

      renderer.resetSimulation();
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, false, 60.0f}, kW, kH));
      const auto px = readRgba();
      const int64_t centerHole = regionLuma(px, 56, 56, 72, 72);
      const int64_t cornerOuter = regionLuma(px, 4, 4, 20, 20);
      CHECK(cornerOuter > centerHole * 5);
    }

    // 3. No double-premultiplication dark fringe on BlendMode::Alpha with 50% mask
    {
      iota::model::Project proj;
      proj.version = "10";
      proj.compositions.push_back(iota::model::createDefaultComposition(0));
      proj.compositions.push_back(iota::model::createDefaultComposition(1));
      proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;

      auto bg = iota::model::createDefaultElement(iota::model::ElementType::Image);
      bg.props.setString("customImage", "internalres:white", "img", "1_image");
      bg.props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 4.0f, "0_general");
      proj.compositions[0].elements.push_back(std::move(bg));

      auto halfMaskSh = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      halfMaskSh.props.setBool("keepAspectRatio", false, "1_shape", "b");
      halfMaskSh.props.setBool("strokeEnabled", false, "3_stroke", "b");
      halfMaskSh.props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 4.0f, "0_general");
      halfMaskSh.props.setColorArgb("fillColor", {255, 255, 255, 128}, "crgba", "2_fill");
      proj.compositions[1].elements.push_back(std::move(halfMaskSh));

      auto fg = iota::model::createDefaultElement(iota::model::ElementType::Image);
      fg.props.setString("customImage", "internalres:white", "img", "1_image");
      fg.props.setString("blendMode", "Alpha", "sel", "0_general");
      fg.props.setVec2("scale", {1.0f, 1.0f}, 0.0f, 4.0f, "0_general");
      fg.props.setString("MaskImage", "composition:1", "img", "1_image");
      proj.compositions[0].elements.push_back(std::move(fg));

      renderer.resetSimulation();
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, false, 60.0f}, kW, kH));
      const auto px = readRgba();
      const size_t midIdx = (64u * static_cast<size_t>(kW) + 64u) * 4u;
      CHECK(px[midIdx + 0] >= 252);
      CHECK(px[midIdx + 1] >= 252);
      CHECK(px[midIdx + 2] >= 252);
    }

    // 4. Broad masking on Bars layer using composition:1
    {
      iota::model::Project proj;
      proj.version = "10";
      proj.compositions.push_back(iota::model::createDefaultComposition(0));
      proj.compositions.push_back(iota::model::createDefaultComposition(1));
      proj.compositions[0].props.getOrAdd("hdrPipeline").value = false;
      proj.compositions[0].elements.push_back(
          iota::model::createDefaultElement(iota::model::ElementType::AudioProvider));

      auto rightMask = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      rightMask.props.setBool("keepAspectRatio", false, "1_shape", "b");
      rightMask.props.setBool("strokeEnabled", false, "3_stroke", "b");
      rightMask.props.setVec2("position", {0.75f, 0.5f}, -1.0f, 1.0f, "0_general");
      rightMask.props.setVec2("scale", {0.5f, 1.0f}, 0.0f, 4.0f, "0_general");
      proj.compositions[1].elements.push_back(std::move(rightMask));

      auto bars = iota::model::createDefaultElement(iota::model::ElementType::Bars);
      bars.props.setString("blendMode", "Alpha", "sel", "0_general");
      bars.props.setString("ShapePath", "HorizontalLine", "_child", "1_bars");
      bars.props.setFloat("minHeightScale", 0.30f, 0.0f, 1.0f, "1_bars");
      auto& s1 = bars.props.getOrAdd("Segment1");
      s1.value = std::string("Bars");
      s1.getOrAddChild("colorFrom").value = static_cast<int64_t>(0xFFFFFFFF);
      s1.getOrAddChild("colorTo").value = static_cast<int64_t>(0xFFFFFFFF);
      bars.props.setString("MaskImage", "composition:1", "img", "3_mask");
      bars.props.setString("maskSpace", "CanvasSpace", "sel", "3_mask");
      proj.compositions[0].elements.push_back(std::move(bars));

      renderer.resetSimulation();
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.05, 0.05, true, 0.0f, false, 60.0f}, kW, kH));
      const auto px = readRgba();
      const int64_t leftBars = regionLuma(px, 8, 20, 52, 108);
      const int64_t rightBars = regionLuma(px, 72, 20, 120, 108);
      CHECK(rightBars > leftBars * 3);
    }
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

    REQUIRE(!exec(1, "project_new", {{"name", "MCP Shape"}})["result"]["isError"].get<bool>());
    auto addS = exec(2, "layer_add", {{"element_type", "Shape"}, {"name", "StarBadge"}});
    REQUIRE(!addS["result"]["isError"].get<bool>());
    const int shIdx = nlohmann::json::parse(addS["result"]["content"][0]["text"].get<std::string>())["element_index"].get<int>();

    auto setS = exec(3, "layer_set_properties",
                     {{"composition_index", 0},
                      {"element_index", shIdx},
                      {"properties", {{"shapeType", "Star"}, {"shapeType.points", 6}, {"trimEnd", 0.65}}}});
    REQUIRE(!setS["result"]["isError"].get<bool>());

    auto prev = exec(4, "render_preview_frame",
                     {{"width", 64}, {"height", 64}, {"time_sec", 0.1}, {"pre_roll_frames", 0}, {"return_image", false}});
    REQUIRE(!prev["result"]["isError"].get<bool>());
    const auto prevJson = nlohmann::json::parse(prev["result"]["content"][0]["text"].get<std::string>());
    CHECK(prevJson["last_error"] == "");
    session.releaseGraphicsContext();
  }
#endif
}
