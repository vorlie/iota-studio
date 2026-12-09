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

#include "iota/audio/audio_decoder.hpp"
#include "iota/audio/audio_engine.hpp"
#include "iota/engine/particle_form.hpp"
#include "iota/engine/scene_renderer.hpp"
#include "iota/model/command_stack.hpp"
#include "iota/model/property_docs.hpp"
#include "iota/model/scene.hpp"
#include "iota/preset_io/preset_io.hpp"
#include "iota/rhi/gl45_device.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

iota::model::Project makeParticleFormTestProject(const std::string& distribution,
                                                 bool hdrEnabled = true) {
  iota::model::Project proj;
  iota::model::Composition comp = iota::model::createDefaultComposition(0);
  comp.props.setBool("hdrEnabled", hdrEnabled, "0_general", "b");

  iota::model::Element el = iota::model::createDefaultElement(iota::model::ElementType::ParticleForm);
  el.props.setString("distribution", distribution, "sel Grid Sphere Box Torus", "1_form");
  comp.elements.push_back(std::move(el));
  proj.compositions.push_back(std::move(comp));
  return proj;
}

double meanAbsDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  if (a.size() != b.size() || a.empty()) return 0.0;
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
  }
  return sum / static_cast<double>(a.size());
}

uint64_t rgbLumaSum(const std::vector<uint8_t>& rgba) {
  uint64_t sum = 0;
  for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
    sum += static_cast<uint64_t>(rgba[i]) + rgba[i + 1] + rgba[i + 2];
  }
  return sum;
}

}  // namespace

TEST_CASE("ParticleForm model registration, defaults, docs, and serialization round-trip") {
  using namespace iota::model;

  CHECK(elementTypeFromString("ParticleForm") == ElementType::ParticleForm);
  CHECK(elementTypeToString(ElementType::ParticleForm) == "ParticleForm");

  const auto addable = addableElementTypes();
  CHECK(std::find(addable.begin(), addable.end(), ElementType::ParticleForm) != addable.end());
  CHECK(elementSupportsTimelineTrim(ElementType::ParticleForm));

  const auto& doc = getElementDoc(ElementType::ParticleForm);
  CHECK(doc.type == ElementType::ParticleForm);
  CHECK(!doc.overview.empty());

  Project proj = makeParticleFormTestProject("Torus");
  auto& props = proj.compositions[0].elements[0].props;
  props.setInt("particleCount", 8192, 16, 100000, "1_form");
  props.setFloat("spacing", 1.35f, 0.1f, 4.0f, "1_form");
  props.setFloat("torusMinorRadius", 0.42f, 0.05f, 0.95f, "1_form");
  props.setFloat("randomness", 0.25f, 0.0f, 1.0f, "1_form");
  props.setInt("seed", 4242, 0, 999999, "1_form");
  props.setFloat("displaceStrength", 85.0f, 0.0f, 500.0f, "3_displace");
  props.setFloat("noiseScale", 0.012f, 0.0005f, 0.08f, "3_displace");
  props.setFloat("animSpeed", 1.25f, 0.0f, 5.0f, "3_displace");
  props.setFloat("timeOffset", 3.5f, -100.0f, 100.0f, "3_displace");

  const std::string json = iota::preset_io::serializeProjectToJsonString(proj);
  std::string err;
  const auto loaded = iota::preset_io::parseProjectJsonString(json, &err);
  REQUIRE_MESSAGE(loaded.has_value(), err);
  REQUIRE(loaded->compositions.size() == 1);
  REQUIRE(loaded->compositions[0].elements.size() == 1);

  const auto& el = loaded->compositions[0].elements[0];
  CHECK(el.type == ElementType::ParticleForm);
  CHECK(el.props.getString("distribution") == "Torus");
  CHECK(el.props.getInt("particleCount") == 8192);
  CHECK(el.props.getFloat("spacing") == doctest::Approx(1.35f));
  CHECK(el.props.getFloat("torusMinorRadius") == doctest::Approx(0.42f));
  CHECK(el.props.getFloat("randomness") == doctest::Approx(0.25f));
  CHECK(el.props.getInt("seed") == 4242);
  CHECK(el.props.getFloat("displaceStrength") == doctest::Approx(85.0f));
  CHECK(el.props.getFloat("noiseScale") == doctest::Approx(0.012f));
  CHECK(el.props.getFloat("animSpeed") == doctest::Approx(1.25f));
  CHECK(el.props.getFloat("timeOffset") == doctest::Approx(3.5f));
}

TEST_CASE("ParticleForm Phase 2: audio MVars, displacement fields serialization, and undo/redo") {
  using namespace iota::model;

  Project proj = makeParticleFormTestProject("Grid");
  auto& el = proj.compositions[0].elements[0];

  // Configure audio MVars
  el.props.setMVar("measureDisplaceStrength", MVariableFloat{{{"Beat", 120.0f, 0.0f}}}, "mvarf -250.0 250.0", "5_audio");
  el.props.setMVar("measureParticleSize", MVariableFloat{{{"SoundKeys1", 8.0f, 0.0f}}}, "mvarf -20.0 40.0", "5_audio");
  el.props.setMVar("measureParticleColor", MVariableFloat{{{"Beat", 1.0f, 0.0f}}}, "mvarf 0.0 1.0", "5_audio");
  el.props.setMVar("measureParticleOpacity", MVariableFloat{{{"SoundKeys2", 0.3f, 0.0f}}}, "mvarf -1.0 1.0", "5_audio");
  el.props.setMVar("measureNoiseScale", MVariableFloat{{{"SoundKeys3", 0.01f, 0.0f}}}, "mvarf -0.04 0.04", "5_audio");
  el.props.setMVar("measureCameraOrbit", MVariableFloat{{{"Beat", 25.0f, -10.0f}}}, "mvarf2 -180.0 180.0", "5_audio");

  // Push undo snapshot before adding displacement fields
  CommandStack undo;
  undo.clear(proj);

  auto& fields = el.props.getOrAdd("displacementFields");
  fields.children.push_back({"field_0", createDefaultDisplacementFieldEntry("RadialWave")});
  fields.children.push_back({"field_1", createDefaultDisplacementFieldEntry("Noise")});
  fields.children.push_back({"field_2", createDefaultDisplacementFieldEntry("Attractor")});
  fields.children[0].entry.findChild("amplitude")->value = 90.0;
  fields.children[2].entry.findChild("mode")->value = std::string("Repel");
  undo.pushSnapshot("Add 3 Displacement Fields", proj);

  // Verify JSON round-trip preserves exact field order, types, parameters, and MVars
  const std::string json = iota::preset_io::serializeProjectToJsonString(proj);
  std::string err;
  const auto loaded = iota::preset_io::parseProjectJsonString(json, &err);
  REQUIRE_MESSAGE(loaded.has_value(), err);
  const auto& loadedEl = loaded->compositions[0].elements[0];
  CHECK(loadedEl.props.getMVar("measureDisplaceStrength").slots[0].measureWhat == "Beat");
  CHECK(loadedEl.props.getMVar("measureCameraOrbit").slots[0].b == doctest::Approx(-10.0f));

  const auto* loadedFields = loadedEl.props.find("displacementFields");
  REQUIRE(loadedFields != nullptr);
  REQUIRE(loadedFields->children.size() == 3);
  CHECK(std::get<std::string>(loadedFields->children[0].entry.value) == "RadialWave");
  CHECK(std::get<double>(loadedFields->children[0].entry.findChild("amplitude")->value) == doctest::Approx(90.0));
  CHECK(std::get<std::string>(loadedFields->children[1].entry.value) == "Noise");
  CHECK(std::get<std::string>(loadedFields->children[2].entry.value) == "Attractor");
  CHECK(std::get<std::string>(loadedFields->children[2].entry.findChild("mode")->value) == "Repel");

  // Verify zero-rebuild cache invariance when color/opacity change
  {
    iota::engine::ParticleFormCache cache;
    iota::engine::ParticleFormLayoutConfig cfg;
    CHECK(cache.rebuildIfNeeded(cfg) == true);
    cfg.color = {255, 10, 20, 255};
    cfg.opacity = 0.25f;
    CHECK(cache.rebuildIfNeeded(cfg) == false);
    CHECK(cache.rebuildCount() == 1u);
  }

  // Verify Undo / Redo restores field stack cleanly
  REQUIRE(undo.canUndo());
  const Project* undone = undo.undo();
  REQUIRE(undone != nullptr);
  CHECK(undone->compositions[0].elements[0].props.find("displacementFields")->children.empty());
  REQUIRE(undo.canRedo());
  const Project* redone = undo.redo();
  REQUIRE(redone != nullptr);
  CHECK(redone->compositions[0].elements[0].props.find("displacementFields")->children.size() == 3);
}

TEST_CASE("ParticleForm Phase 3A: ImagePlane layout, Layer Map serialization, asset assignment, and undo") {
  using namespace iota::model;

  Project proj = makeParticleFormTestProject("ImagePlane");
  auto& el = proj.compositions[0].elements[0];
  CHECK(assignAssetToElement(el, "local:hero.png", false));
  CHECK(el.props.getBool("sourceMapEnabled") == true);
  CHECK(el.props.getString("sourceMapImage") == "local:hero.png");

  CommandStack undo;
  undo.clear(proj);

  el.props.setVec2("sourceMapScale", {1.5f, 1.25f}, 0.05f, 8.0f, "6_sourceMap");
  el.props.setVec2("sourceMapOffset", {0.1f, -0.2f}, -2.0f, 2.0f, "6_sourceMap");
  el.props.setBool("sourceMapFlipX", true, "6_sourceMap", "b");
  el.props.setString("sourceMapWrap", "Repeat", "sel Clamp Repeat", "6_sourceMap");
  el.props.setFloat("sourceColorMix", 0.85f, 0.0f, 1.0f, "6_sourceMap");
  el.props.setString("sourceOpacityChannel", "Luminance", "sel None Alpha Luminance LumaTimesAlpha", "6_sourceMap");
  el.props.setString("sourceSizeChannel", "LumaTimesAlpha", "sel None Luminance Alpha LumaTimesAlpha", "6_sourceMap");
  el.props.setFloat("sourceSizeMin", 0.4f, 0.0f, 4.0f, "6_sourceMap");
  el.props.setFloat("sourceSizeMax", 2.2f, 0.0f, 4.0f, "6_sourceMap");
  el.props.setBool("sourceSizeInvert", true, "6_sourceMap", "b");
  el.props.setFloat("sourceVisibilityThreshold", 0.12f, 0.0f, 1.0f, "6_sourceMap");
  el.props.setFloat("sourceDepthDisplacement", 80.0f, -400.0f, 400.0f, "6_sourceMap");
  undo.pushSnapshot("Edit Layer Map", proj);

  const std::string json = iota::preset_io::serializeProjectToJsonString(proj);
  std::string err;
  const auto loaded = iota::preset_io::parseProjectJsonString(json, &err);
  REQUIRE_MESSAGE(loaded.has_value(), err);
  const auto& lel = loaded->compositions[0].elements[0];
  CHECK(lel.props.getString("distribution") == "ImagePlane");
  CHECK(lel.props.getBool("sourceMapEnabled") == true);
  CHECK(lel.props.getString("sourceMapImage") == "local:hero.png");
  CHECK(lel.props.getVec2("sourceMapScale").x == doctest::Approx(1.5f));
  CHECK(lel.props.getBool("sourceMapFlipX") == true);
  CHECK(lel.props.getString("sourceMapWrap") == "Repeat");
  CHECK(lel.props.getFloat("sourceColorMix") == doctest::Approx(0.85f));
  CHECK(lel.props.getString("sourceOpacityChannel") == "Luminance");
  CHECK(lel.props.getString("sourceSizeChannel") == "LumaTimesAlpha");
  CHECK(lel.props.getBool("sourceSizeInvert") == true);
  CHECK(lel.props.getFloat("sourceDepthDisplacement") == doctest::Approx(80.0f));

  // Verify deterministic ImagePlane layout (z == 0, centered texel UVs)
  iota::engine::ParticleFormLayoutConfig cfg;
  cfg.distribution = iota::engine::ParticleFormDistribution::ImagePlane;
  cfg.gridX = 64;
  cfg.gridY = 36;
  cfg.sizeX = 640.0f;
  cfg.sizeY = 360.0f;
  iota::engine::ParticleFormCache cache;
  CHECK(cache.rebuildIfNeeded(cfg) == true);
  CHECK(cache.particleCount() == 64u * 36u);
  for (const auto& inst : cache.instances()) {
    CHECK(inst.halfW == doctest::Approx(0.0f));  // z == 0
    CHECK(inst.angle >= 0.0f);
    CHECK(inst.angle <= 1.0f);
    CHECK(inst.coc >= 0.0f);
    CHECK(inst.coc <= 1.0f);
  }

  // Undo restores previous sourceColorMix (1.0)
  const Project* undone = undo.undo();
  REQUIRE(undone != nullptr);
  CHECK(undone->compositions[0].elements[0].props.getFloat("sourceColorMix") == doctest::Approx(1.0f));
}

TEST_CASE("ParticleForm Phase 3B/4: Wavefront .obj mesh sampling, DoF, and per-field MVar serialization") {
  using namespace iota::model;
  using namespace iota::engine;

  const std::string objText =
      "v 0 2 0\n"
      "v -1 0 -1\n"
      "v 1 0 -1\n"
      "v 1 0 1\n"
      "v -1 0 1\n"
      "vt 0.5 1.0\n"
      "vt 0.0 0.0\n"
      "vt 1.0 0.0\n"
      "vt 1.0 1.0\n"
      "vt 0.0 1.0\n"
      "f 1/1 2/2 3/3\n"
      "f 1/1 3/3 4/4\n"
      "f 1/1 4/4 5/5\n"
      "f 1/1 5/5 2/2\n"
      "f 2/2 5/5 4/4 3/3\n";
  std::vector<uint8_t> objBytes(objText.begin(), objText.end());

  // Asset assignment recognizes .obj and switches distribution to Mesh
  Project proj = makeParticleFormTestProject("Grid");
  auto& el = proj.compositions[0].elements[0];
  CHECK(assignAssetToElement(el, "local:pyramid.obj", false));
  CHECK(el.props.getString("distribution") == "Mesh");
  CHECK(el.props.getString("meshAsset") == "local:pyramid.obj");

  // Surface-area-weighted sampling is deterministic, normalized, and cache-reused
  ParticleFormLayoutConfig cfg;
  cfg.distribution = ParticleFormDistribution::Mesh;
  cfg.particleCount = 2048;
  cfg.sizeX = 400.0f;
  cfg.sizeY = 400.0f;
  cfg.sizeZ = 400.0f;
  cfg.meshContentHash = hashBytesFnv1a(objBytes);
  cfg.meshVerticesOnly = false;

  ParticleFormCache cache;
  CHECK(cache.rebuildIfNeeded(cfg, objBytes) == true);
  CHECK(cache.particleCount() == 2048u);
  CHECK(cache.rebuildIfNeeded(cfg, objBytes) == false);
  CHECK(cache.rebuildCount() == 1u);
  for (const auto& inst : cache.instances()) {
    CHECK(std::abs(inst.cx) <= 200.5f);
    CHECK(std::abs(inst.cy) <= 200.5f);
    CHECK(std::abs(inst.halfW) <= 200.5f);
    CHECK(inst.angle >= 0.0f);
    CHECK(inst.angle <= 1.0f);
  }

  // Fallback icosahedron when meshBytes is empty
  ParticleFormLayoutConfig fallbackCfg = cfg;
  fallbackCfg.meshContentHash = 0;
  ParticleFormCache fallbackCache;
  CHECK(fallbackCache.rebuildIfNeeded(fallbackCfg, {}) == true);
  CHECK(fallbackCache.particleCount() == 2048u);

  // Per-field measureStrength and DoF properties survive JSON round-trip
  el.props.setBool("dofEnabled", true, "4_camera", "b");
  el.props.setFloat("dofFocusDistance", 540.0f, 80.0f, 4000.0f, "4_camera");
  el.props.setFloat("dofMaxBlur", 0.85f, 0.0f, 1.0f, "4_camera");
  auto fe = createDefaultDisplacementFieldEntry("RadialWave");
  fe.findChild("measureStrength")->value = std::string("SoundKeys1 95.0 0.0");
  el.props.getOrAdd("displacementFields").children.push_back({"field_0", std::move(fe)});

  const std::string json = iota::preset_io::serializeProjectToJsonString(proj);
  std::string err;
  const auto loaded = iota::preset_io::parseProjectJsonString(json, &err);
  REQUIRE_MESSAGE(loaded.has_value(), err);
  const auto& lel = loaded->compositions[0].elements[0];
  CHECK(lel.props.getBool("dofEnabled") == true);
  CHECK(lel.props.getFloat("dofFocusDistance") == doctest::Approx(540.0f));
  CHECK(lel.props.getString("meshAsset") == "local:pyramid.obj");
  const auto* lf = lel.props.find("displacementFields");
  REQUIRE(lf != nullptr);
  REQUIRE(lf->children.size() == 1);
  CHECK(std::get<std::string>(lf->children[0].entry.findChild("measureStrength")->value) == "SoundKeys1 95.0 0.0");
}

TEST_CASE("ParticleForm distributions are deterministic, geometrically valid, and cache-reused") {
  using namespace iota::engine;

  SUBCASE("Grid 2D and 3D layout and cache reuse") {
    ParticleFormLayoutConfig cfg;
    cfg.distribution = ParticleFormDistribution::Grid;
    cfg.gridX = 16;
    cfg.gridY = 2;
    cfg.gridZ = 8;
    cfg.sizeX = 400.0f;
    cfg.sizeY = 100.0f;
    cfg.sizeZ = 200.0f;
    cfg.spacing = 1.0f;
    cfg.randomness = 0.0f;

    ParticleFormCache cache;
    CHECK(cache.rebuildIfNeeded(cfg) == true);
    CHECK(cache.particleCount() == 16u * 2u * 8u);
    CHECK(cache.rebuildCount() == 1u);

    // Calling again with identical layout config must NOT rebuild.
    CHECK(cache.rebuildIfNeeded(cfg) == false);
    CHECK(cache.rebuildCount() == 1u);

    // Determinism across separate cache instances.
    ParticleFormCache cache2;
    CHECK(cache2.rebuildIfNeeded(cfg) == true);
    REQUIRE(cache.instances().size() == cache2.instances().size());
    CHECK(std::memcmp(cache.instances().data(),
                      cache2.instances().data(),
                      cache.instances().size() * sizeof(iota::rhi::QuadInstance)) == 0);

    // Changing spacing triggers a rebuild and scales extents.
    cfg.spacing = 1.5f;
    CHECK(cache.rebuildIfNeeded(cfg) == true);
    CHECK(cache.rebuildCount() == 2u);
    float maxAbsX = 0.0f;
    for (const auto& inst : cache.instances()) {
      maxAbsX = std::max(maxAbsX, std::abs(inst.cx));
    }
    CHECK(maxAbsX == doctest::Approx(300.0f));
  }

  SUBCASE("Sphere surface geometry") {
    ParticleFormLayoutConfig cfg;
    cfg.distribution = ParticleFormDistribution::Sphere;
    cfg.particleCount = 1024;
    cfg.sizeX = 400.0f;
    cfg.sizeY = 400.0f;
    cfg.sizeZ = 400.0f;
    cfg.spacing = 1.0f;
    cfg.randomness = 0.0f;

    ParticleFormCache cache;
    cache.rebuildIfNeeded(cfg);
    CHECK(cache.particleCount() == 1024u);
    for (const auto& inst : cache.instances()) {
      const float r = std::sqrt(inst.cx * inst.cx + inst.cy * inst.cy + inst.halfW * inst.halfW);
      CHECK(r == doctest::Approx(200.0f).epsilon(0.005));
    }
  }

  SUBCASE("Box volume vs surface-only") {
    ParticleFormLayoutConfig cfg;
    cfg.distribution = ParticleFormDistribution::Box;
    cfg.particleCount = 512;
    cfg.sizeX = 200.0f;
    cfg.sizeY = 200.0f;
    cfg.sizeZ = 200.0f;
    cfg.randomness = 0.0f;
    cfg.boxSurfaceOnly = true;

    ParticleFormCache surfCache;
    surfCache.rebuildIfNeeded(cfg);
    CHECK(surfCache.particleCount() == 512u);
    for (const auto& inst : surfCache.instances()) {
      const float m = std::max({std::abs(inst.cx), std::abs(inst.cy), std::abs(inst.halfW)});
      CHECK(m == doctest::Approx(100.0f).epsilon(0.01));
    }

    cfg.boxSurfaceOnly = false;
    ParticleFormCache volCache;
    volCache.rebuildIfNeeded(cfg);
    CHECK(volCache.particleCount() == 512u);
    int interiorCount = 0;
    for (const auto& inst : volCache.instances()) {
      const float m = std::max({std::abs(inst.cx), std::abs(inst.cy), std::abs(inst.halfW)});
      if (m < 95.0f) ++interiorCount;
    }
    CHECK(interiorCount > 100);
  }

  SUBCASE("Torus surface geometry and seed randomness") {
    ParticleFormLayoutConfig cfg;
    cfg.distribution = ParticleFormDistribution::Torus;
    cfg.particleCount = 2048;
    cfg.sizeX = 400.0f;
    cfg.sizeY = 400.0f;
    cfg.sizeZ = 400.0f;
    cfg.torusMinorRadius = 0.35f;
    cfg.randomness = 0.0f;

    ParticleFormCache cache;
    cache.rebuildIfNeeded(cfg);
    CHECK(cache.particleCount() == 2048u);
    float maxY = 0.0f;
    for (const auto& inst : cache.instances()) {
      maxY = std::max(maxY, std::abs(inst.cy));
    }
    // sizeY controls vertical torus extent ([-0.5*sizeY, +0.5*sizeY]).
    CHECK(maxY <= 200.5f);
    CHECK(maxY >= 190.0f);

    // Randomness + different seed changes positions deterministically.
    cfg.randomness = 0.5f;
    cfg.seed = 100;
    ParticleFormCache seedA;
    seedA.rebuildIfNeeded(cfg);
    cfg.seed = 200;
    ParticleFormCache seedB;
    seedB.rebuildIfNeeded(cfg);
    CHECK(std::memcmp(seedA.instances().data(),
                      seedB.instances().data(),
                      seedA.instances().size() * sizeof(iota::rhi::QuadInstance)) != 0);
  }
}

TEST_CASE("Headless OpenGL 4.5 ParticleForm renders all 4 distributions, GPU displacement, and HDR/SDR") {
  if (!glfwInit()) {
    FAIL("glfwInit failed");
    return;
  }

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

  GLFWwindow* win = glfwCreateWindow(320, 180, "iota_particle_form_test", nullptr, nullptr);
  if (!win) {
    glfwTerminate();
    FAIL("Failed to create OpenGL 4.5 hidden test window");
    return;
  }
  glfwMakeContextCurrent(win);

  iota::rhi::Gl45RenderDevice device;
  std::string err;
  REQUIRE_MESSAGE(device.initialize(&err), err);

  iota::engine::SceneRenderer renderer;
  REQUIRE_MESSAGE(renderer.initialize(&device, &err), err);

  iota::audio::AudioEngine audio;

  const char* dists[4] = {"Grid", "Sphere", "Box", "Torus"};
  std::vector<std::vector<uint8_t>> distFrames(4);

  for (int i = 0; i < 4; ++i) {
    auto proj = makeParticleFormTestProject(dists[i], true);
    renderer.resetSimulation();
    iota::engine::RenderFrameStats stats;
    iota::engine::FrameTiming timing{1.0f / 60.0f, 0.5, 0.5, true, 0.0f, true, 60.0f, ""};
    const auto rt = renderer.renderFrame(proj, audio, timing, 320, 180, {}, &stats);
    REQUIRE(rt);
    CHECK(stats.lastError.empty());
    CHECK(stats.activeParticles > 0u);
    CHECK(stats.drawCalls > 0);

    int rw = 0, rh = 0;
    REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, distFrames[i], true));
    CHECK(rw == 320);
    CHECK(rh == 180);
    CHECK(rgbLumaSum(distFrames[i]) > 1000u);
  }

  // Every pair of distributions must be visually distinct.
  for (int i = 0; i < 4; ++i) {
    for (int j = i + 1; j < 4; ++j) {
      CHECK(meanAbsDiff(distFrames[i], distFrames[j]) > 1.0);
    }
  }

  // Animated GPU displacement changes pixels over time when displaceStrength > 0.
  {
    auto proj = makeParticleFormTestProject("Grid", true);
    auto& props = proj.compositions[0].elements[0].props;
    props.setFloat("displaceStrength", 75.0f, 0.0f, 500.0f, "3_displace");
    props.setFloat("animSpeed", 1.0f, 0.0f, 5.0f, "3_displace");

    std::vector<uint8_t> frameT0, frameT2;
    int rw = 0, rh = 0;
    iota::engine::RenderFrameStats stats;
    iota::engine::FrameTiming t0{1.0f / 60.0f, 0.0, 0.0, true, 0.0f, true, 60.0f, ""};
    REQUIRE(renderer.renderFrame(proj, audio, t0, 320, 180, {}, &stats));
    REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, frameT0, true));

    iota::engine::FrameTiming t2{1.0f / 60.0f, 2.0, 2.0, true, 0.0f, true, 60.0f, ""};
    REQUIRE(renderer.renderFrame(proj, audio, t2, 320, 180, {}, &stats));
    REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, frameT2, true));

    CHECK(meanAbsDiff(frameT0, frameT2) > 1.0);
  }

  // SDR path also renders cleanly.
  {
    auto projSdr = makeParticleFormTestProject("Sphere", false);
    iota::engine::RenderFrameStats stats;
    iota::engine::FrameTiming timing{1.0f / 60.0f, 1.0, 1.0, true, 0.0f, true, 60.0f, ""};
    REQUIRE(renderer.renderFrame(projSdr, audio, timing, 320, 180, {}, &stats));
    std::vector<uint8_t> rgba;
    int rw = 0, rh = 0;
    REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, rgba, true));
    CHECK(rgbLumaSum(rgba) > 1000u);
  }

  // Phase 2: Audio modulation (Beat + SoundKeys) & deterministic offline export verification.
  {
    iota::audio::AudioEngine synthAudio;
    synthAudio.loadTrack(iota::audio::createSyntheticSineTrack(90.0f, 3.0, 44100, 0.9f, "Bass"));

    auto makeAudioProj = [&](bool enableMod) {
      iota::model::Project p;
      auto comp = iota::model::createDefaultComposition(0);
      comp.elements.push_back(iota::model::createDefaultElement(iota::model::ElementType::AudioProvider));
      comp.elements.push_back(iota::model::createDefaultElement(iota::model::ElementType::SoundKeys));
      auto pf = iota::model::createDefaultElement(iota::model::ElementType::ParticleForm);
      pf.props.setString("distribution", "Sphere", "sel Grid Sphere Box Torus", "1_form");
      pf.props.setFloat("displaceStrength", 10.0f, 0.0f, 500.0f, "3_displace");
      if (enableMod) {
        pf.props.setMVar("measureDisplaceStrength", iota::model::MVariableFloat{{{"Beat", 140.0f, 0.0f}}}, "mvarf -250.0 250.0", "5_audio");
        pf.props.setMVar("measureParticleSize", iota::model::MVariableFloat{{{"Beat", 6.0f, 0.0f}}}, "mvarf -20.0 40.0", "5_audio");
        pf.props.setMVar("measureParticleColor", iota::model::MVariableFloat{{{"Beat", 1.0f, 0.0f}}}, "mvarf 0.0 1.0", "5_audio");
        pf.props.setMVar("measureCameraOrbit", iota::model::MVariableFloat{{{"Beat", 35.0f, 15.0f}}}, "mvarf2 -180.0 180.0", "5_audio");
      }
      comp.elements.push_back(std::move(pf));
      p.compositions.push_back(std::move(comp));
      return p;
    };

    auto renderAt = [&](const iota::model::Project& p, std::vector<uint8_t>& outRgba) {
      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      for (int f = 0; f < 10; ++f) {
        const double t = static_cast<double>(f) / 60.0;
        REQUIRE(renderer.renderFrame(p, synthAudio, {1.0f / 60.0f, t, t, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      }
      int rw = 0, rh = 0;
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, outRgba, true));
    };

    std::vector<uint8_t> noModFrame, modFrameA, modFrameB;
    renderAt(makeAudioProj(false), noModFrame);
    renderAt(makeAudioProj(true), modFrameA);
    renderAt(makeAudioProj(true), modFrameB);
    CHECK(meanAbsDiff(noModFrame, modFrameA) > 2.0);
    // Deterministic offline export: identical inputs produce bit-identical pixels
    CHECK(modFrameA == modFrameB);
  }

  // Phase 2: All 3 displacement field types, enable toggle, and sequential ordering verification.
  {
    auto renderWithFields = [&](const std::vector<std::pair<std::string, bool>>& fieldSpecs,
                                std::vector<uint8_t>& outRgba) {
      auto proj = makeParticleFormTestProject("Grid", true);
      auto& props = proj.compositions[0].elements[0].props;
      props.setFloat("displaceStrength", 0.0f, 0.0f, 500.0f, "3_displace");
      auto& fields = props.getOrAdd("displacementFields");
      fields.children.clear();
      for (size_t i = 0; i < fieldSpecs.size(); ++i) {
        auto fe = iota::model::createDefaultDisplacementFieldEntry(fieldSpecs[i].first);
        fe.findChild("enabled")->value = fieldSpecs[i].second;
        if (fieldSpecs[i].first == "Noise") {
          fe.findChild("strength")->value = 75.0;
        } else if (fieldSpecs[i].first == "RadialWave") {
          fe.findChild("amplitude")->value = 85.0;
        } else if (fieldSpecs[i].first == "Attractor") {
          fe.findChild("strength")->value = 180.0;
          fe.findChild("radius")->value = 420.0;
        }
        fields.children.push_back({"field_" + std::to_string(i), std::move(fe)});
      }
      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 1.0, 1.0, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      int rw = 0, rh = 0;
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, outRgba, true));
    };

    std::vector<uint8_t> baseFrame, disabledFrame, noiseFrame, waveFrame, attrFrame, orderAB, orderBA;
    renderWithFields({}, baseFrame);
    renderWithFields({{"RadialWave", false}}, disabledFrame);
    renderWithFields({{"Noise", true}}, noiseFrame);
    renderWithFields({{"RadialWave", true}}, waveFrame);
    renderWithFields({{"Attractor", true}}, attrFrame);
    renderWithFields({{"RadialWave", true}, {"Noise", true}}, orderAB);
    renderWithFields({{"Noise", true}, {"RadialWave", true}}, orderBA);

    CHECK(disabledFrame == baseFrame);
    CHECK(meanAbsDiff(baseFrame, noiseFrame) > 1.5);
    CHECK(meanAbsDiff(baseFrame, waveFrame) > 1.5);
    CHECK(meanAbsDiff(baseFrame, attrFrame) > 1.5);
    CHECK(meanAbsDiff(noiseFrame, waveFrame) > 1.5);
    CHECK(meanAbsDiff(waveFrame, attrFrame) > 1.5);
    CHECK(meanAbsDiff(noiseFrame, attrFrame) > 1.5);
    // Sequential field ordering produces distinct geometry
    CHECK(meanAbsDiff(orderAB, orderBA) > 0.25);
  }

  // Phase 2 Performance Benchmark vs Phase 1 Baseline at 1920x1080 HDR.
  {
    iota::audio::AudioEngine synthAudio;
    synthAudio.loadTrack(iota::audio::createSyntheticSineTrack(90.0f, 3.0, 44100, 0.8f, "BenchBass"));

    struct BenchCase {
      const char* label;
      bool audioMod;
      std::vector<std::string> fields;
    };
    const BenchCase kCases[] = {
        {"Phase1_Baseline", false, {}},
        {"AudioMod_Only", true, {}},
        {"Field_Noise", false, {"Noise"}},
        {"Field_RadialWave", false, {"RadialWave"}},
        {"Field_Attractor", false, {"Attractor"}},
        {"MultiField_All3+Audio", true, {"Noise", "RadialWave", "Attractor"}},
    };
    constexpr int kCounts[3] = {10000, 50000, 100000};
    constexpr int kBenchFrames = 20;

    for (int count : kCounts) {
      for (const auto& bc : kCases) {
        iota::model::Project proj;
        auto comp = iota::model::createDefaultComposition(0);
        comp.props.setBool("hdrEnabled", true, "0_general", "b");
        if (bc.audioMod) {
          comp.elements.push_back(iota::model::createDefaultElement(iota::model::ElementType::AudioProvider));
          comp.elements.push_back(iota::model::createDefaultElement(iota::model::ElementType::SoundKeys));
        }
        auto el = iota::model::createDefaultElement(iota::model::ElementType::ParticleForm);
        el.props.setString("distribution", "Sphere", "sel Grid Sphere Box Torus", "1_form");
        el.props.setInt("particleCount", count, 16, 100000, "1_form");
        el.props.setFloat("particleSize", 3.5f, 0.5f, 80.0f, "2_particle");
        el.props.setFloat("displaceStrength", 48.0f, 0.0f, 500.0f, "3_displace");
        el.props.setFloat("animSpeed", 0.75f, 0.0f, 5.0f, "3_displace");
        if (bc.audioMod) {
          el.props.setMVar("measureDisplaceStrength", iota::model::MVariableFloat{{{"Beat", 40.0f, 0.0f}}}, "mvarf -250.0 250.0", "5_audio");
          el.props.setMVar("measureParticleSize", iota::model::MVariableFloat{{{"SoundKeys1", 2.0f, 0.0f}}}, "mvarf -20.0 40.0", "5_audio");
          el.props.setMVar("measureParticleColor", iota::model::MVariableFloat{{{"Beat", 0.8f, 0.0f}}}, "mvarf 0.0 1.0", "5_audio");
          el.props.setMVar("measureParticleOpacity", iota::model::MVariableFloat{{{"SoundKeys2", 0.15f, 0.0f}}}, "mvarf -1.0 1.0", "5_audio");
          el.props.setMVar("measureNoiseScale", iota::model::MVariableFloat{{{"SoundKeys3", 0.002f, 0.0f}}}, "mvarf -0.04 0.04", "5_audio");
          el.props.setMVar("measureCameraOrbit", iota::model::MVariableFloat{{{"Beat", 8.0f, 4.0f}}}, "mvarf2 -180.0 180.0", "5_audio");
        }
        auto& fields = el.props.getOrAdd("displacementFields");
        for (size_t fi = 0; fi < bc.fields.size(); ++fi) {
          fields.children.push_back({"field_" + std::to_string(fi),
                                     iota::model::createDefaultDisplacementFieldEntry(bc.fields[fi])});
        }
        comp.elements.push_back(std::move(el));
        proj.compositions.push_back(std::move(comp));

        renderer.resetSimulation();
        iota::engine::RenderFrameStats stats;
        REQUIRE(renderer.renderFrame(proj, synthAudio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, true, 60.0f, ""}, 1920, 1080, {}, &stats));
        glFinish();
        CHECK(stats.activeParticles == static_cast<uint32_t>(count));

        double cpuSumMs = 0.0;
        double totalSumMs = 0.0;
        for (int f = 1; f <= kBenchFrames; ++f) {
          const double t = static_cast<double>(f) / 60.0;
          const auto t0 = std::chrono::steady_clock::now();
          REQUIRE(renderer.renderFrame(proj, synthAudio, {1.0f / 60.0f, t, t, true, 0.0f, true, 60.0f, ""}, 1920, 1080, {}, &stats));
          const auto tCpu = std::chrono::steady_clock::now();
          glFinish();
          const auto tEnd = std::chrono::steady_clock::now();
          cpuSumMs += std::chrono::duration<double, std::milli>(tCpu - t0).count();
          totalSumMs += std::chrono::duration<double, std::milli>(tEnd - t0).count();
        }
        const double cpuAvg = cpuSumMs / static_cast<double>(kBenchFrames);
        const double totalAvg = totalSumMs / static_cast<double>(kBenchFrames);
        const double gpuWaitAvg = std::max(0.0, totalAvg - cpuAvg);
        std::cout << "[PF2 Bench 1080p] N=" << count
                  << " case=" << bc.label
                  << " cpuMs=" << cpuAvg
                  << " gpuSyncMs=" << gpuWaitAvg
                  << " totalMs=" << totalAvg
                  << " draws=" << stats.drawCalls << "\n";
      }
    }
  }

  // Phase 3A: Source Layer Map (Image + Composition Silhouette + Opacity/Size/Color + Self-Ref Safety).
  {
    auto renderLayerMap = [&](const std::string& dist,
                              bool enabled,
                              const std::string& uri,
                              float colorMix,
                              const std::string& opCh,
                              const std::string& szCh,
                              bool szInvert,
                              std::vector<uint8_t>& outRgba) {
      auto proj = makeParticleFormTestProject(dist, true);
      auto& props = proj.compositions[0].elements[0].props;
      props.setInt("gridX", 64, 1, 512, "1_form");
      props.setInt("gridY", 36, 1, 512, "1_form");
      props.setFloat("sizeX", 640.0f, 10.0f, 2000.0f, "1_form");
      props.setFloat("sizeY", 360.0f, 10.0f, 2000.0f, "1_form");
      props.setFloat("displaceStrength", 0.0f, 0.0f, 500.0f, "3_displace");
      props.setFloat("cameraOrbitYaw", 0.0f, -360.0f, 360.0f, "4_camera");
      props.setFloat("cameraOrbitPitch", 0.0f, -89.0f, 89.0f, "4_camera");
      props.setBool("sourceMapEnabled", enabled, "6_sourceMap", "b");
      props.setString("sourceMapImage", uri, "img internalres:placeholderart5", "6_sourceMap");
      props.setFloat("sourceColorMix", colorMix, 0.0f, 1.0f, "6_sourceMap");
      props.setString("sourceOpacityChannel", opCh, "sel None Alpha Luminance LumaTimesAlpha", "6_sourceMap");
      props.setString("sourceSizeChannel", szCh, "sel None Luminance Alpha LumaTimesAlpha", "6_sourceMap");
      props.setBool("sourceSizeInvert", szInvert, "6_sourceMap", "b");

      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.5, 0.5, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      int rw = 0, rh = 0;
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, outRgba, true));
    };

    std::vector<uint8_t> noMap, colorMap, opMap, szMap, szInvMap, missingMap;
    renderLayerMap("ImagePlane", false, "", 1.0f, "None", "None", false, noMap);
    renderLayerMap("ImagePlane", true, "internalres:placeholderart5", 1.0f, "None", "None", false, colorMap);
    renderLayerMap("ImagePlane", true, "internalres:placeholderart5", 0.0f, "Luminance", "None", false, opMap);
    renderLayerMap("ImagePlane", true, "internalres:placeholderart5", 0.0f, "None", "Luminance", false, szMap);
    renderLayerMap("ImagePlane", true, "internalres:placeholderart5", 0.0f, "None", "Luminance", true, szInvMap);
    renderLayerMap("ImagePlane", true, "local:nonexistent_asset.png", 1.0f, "Alpha", "None", false, missingMap);

    CHECK(rgbLumaSum(colorMap) > 1000u);
    CHECK(meanAbsDiff(noMap, colorMap) > 2.0);
    CHECK(meanAbsDiff(noMap, opMap) > 1.0);
    CHECK(meanAbsDiff(szMap, szInvMap) > 1.0);
    // Missing asset fails gracefully without crashing
    CHECK(missingMap.size() == 320u * 180u * 4u);

    // Composition Source (Sub-comp with Shape/Text silhouette -> ImagePlane ParticleForm)
    {
      iota::model::Project compProj;
      auto comp0 = iota::model::createDefaultComposition(0);
      auto comp1 = iota::model::createDefaultComposition(1);
      comp1.id = "pf_src_comp";
      auto star = iota::model::createDefaultElement(iota::model::ElementType::Shape);
      star.props.setVec2("scale", {0.45f, 0.45f}, 0.0f, 4.0f, "0_general");
      comp1.elements.push_back(std::move(star));

      auto pf = iota::model::createDefaultElement(iota::model::ElementType::ParticleForm);
      pf.props.setString("distribution", "ImagePlane", "sel Grid Sphere Box Torus ImagePlane", "1_form");
      pf.props.setInt("gridX", 80, 1, 512, "1_form");
      pf.props.setInt("gridY", 45, 1, 512, "1_form");
      pf.props.setFloat("sizeX", 640.0f, 10.0f, 2000.0f, "1_form");
      pf.props.setFloat("sizeY", 360.0f, 10.0f, 2000.0f, "1_form");
      pf.props.setFloat("displaceStrength", 0.0f, 0.0f, 500.0f, "3_displace");
      pf.props.setFloat("cameraOrbitYaw", 0.0f, -360.0f, 360.0f, "4_camera");
      pf.props.setFloat("cameraOrbitPitch", 0.0f, -89.0f, 89.0f, "4_camera");
      pf.props.setBool("sourceMapEnabled", true, "6_sourceMap", "b");
      pf.props.setString("sourceMapImage", "comp:pf_src_comp", "img internalres:placeholderart5", "6_sourceMap");
      pf.props.setFloat("sourceVisibilityThreshold", 0.2f, 0.0f, 1.0f, "6_sourceMap");
      comp0.elements.push_back(std::move(pf));

      compProj.compositions.push_back(std::move(comp0));
      compProj.compositions.push_back(std::move(comp1));

      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      REQUIRE(renderer.renderFrame(compProj, audio, {1.0f / 60.0f, 0.5, 0.5, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      CHECK(stats.compositionsRendered == 2);
      std::vector<uint8_t> rgbaA, rgbaB;
      int rw = 0, rh = 0;
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, rgbaA, true));
      // Corner pixel (0,0) must be background-only (culled), center pixel must be much brighter
      const int cornerLuma = rgbaA[0] + rgbaA[1] + rgbaA[2];
      const size_t centerOff = (90u * 320u + 160u) * 4u;
      const int centerLuma = rgbaA[centerOff] + rgbaA[centerOff + 1] + rgbaA[centerOff + 2];
      CHECK(cornerLuma < 45);
      CHECK(centerLuma > cornerLuma + 100);

      // Deterministic offline export produces bit-identical output
      renderer.resetSimulation();
      REQUIRE(renderer.renderFrame(compProj, audio, {1.0f / 60.0f, 0.5, 0.5, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, rgbaB, true));
      CHECK(rgbaA == rgbaB);
    }
  }

  // Phase 3A Performance Benchmarks vs Phase 2 Baseline at 1920x1080 HDR.
  {
    struct SrcBenchCase {
      const char* label;
      const char* dist;
      bool srcEnabled;
      const char* opCh;
      const char* szCh;
      float depthDisp;
    };
    const SrcBenchCase kSrcCases[] = {
        {"SrcMap_Disabled", "Sphere", false, "None", "None", 0.0f},
        {"SrcMap_ColorOnly", "Sphere", true, "None", "None", 0.0f},
        {"SrcMap_Color+Opacity+Size", "Sphere", true, "Luminance", "Luminance", 0.0f},
        {"ImagePlane_Silhouette+Relief", "ImagePlane", true, "LumaTimesAlpha", "Luminance", 65.0f},
    };
    struct GridDims {
      int count;
      int gx;
      int gy;
    };
    const GridDims kTiers[3] = {
        {10000, 125, 80},
        {50000, 250, 200},
        {100000, 400, 250},
    };
    constexpr int kBenchFrames = 20;

    for (const auto& tier : kTiers) {
      for (const auto& sc : kSrcCases) {
        auto proj = makeParticleFormTestProject(sc.dist, true);
        auto& props = proj.compositions[0].elements[0].props;
        props.setInt("particleCount", tier.count, 16, 100000, "1_form");
        props.setInt("gridX", tier.gx, 1, 512, "1_form");
        props.setInt("gridY", tier.gy, 1, 512, "1_form");
        props.setFloat("sizeX", 640.0f, 10.0f, 2000.0f, "1_form");
        props.setFloat("sizeY", 360.0f, 10.0f, 2000.0f, "1_form");
        props.setFloat("particleSize", 3.5f, 0.5f, 80.0f, "2_particle");
        props.setFloat("displaceStrength", 48.0f, 0.0f, 500.0f, "3_displace");
        props.setBool("sourceMapEnabled", sc.srcEnabled, "6_sourceMap", "b");
        props.setString("sourceMapImage", "internalres:placeholderart5", "img internalres:placeholderart5", "6_sourceMap");
        props.setString("sourceOpacityChannel", sc.opCh, "sel None Alpha Luminance LumaTimesAlpha", "6_sourceMap");
        props.setString("sourceSizeChannel", sc.szCh, "sel None Luminance Alpha LumaTimesAlpha", "6_sourceMap");
        props.setFloat("sourceDepthDisplacement", sc.depthDisp, -400.0f, 400.0f, "6_sourceMap");

        renderer.resetSimulation();
        iota::engine::RenderFrameStats stats;
        REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, true, 60.0f, ""}, 1920, 1080, {}, &stats));
        glFinish();
        CHECK(stats.activeParticles == static_cast<uint32_t>(tier.count));

        double cpuSumMs = 0.0;
        double totalSumMs = 0.0;
        for (int f = 1; f <= kBenchFrames; ++f) {
          const double t = static_cast<double>(f) / 60.0;
          const auto t0 = std::chrono::steady_clock::now();
          REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, t, t, true, 0.0f, true, 60.0f, ""}, 1920, 1080, {}, &stats));
          const auto tCpu = std::chrono::steady_clock::now();
          glFinish();
          const auto tEnd = std::chrono::steady_clock::now();
          cpuSumMs += std::chrono::duration<double, std::milli>(tCpu - t0).count();
          totalSumMs += std::chrono::duration<double, std::milli>(tEnd - t0).count();
        }
        const double cpuAvg = cpuSumMs / static_cast<double>(kBenchFrames);
        const double totalAvg = totalSumMs / static_cast<double>(kBenchFrames);
        const double gpuWaitAvg = std::max(0.0, totalAvg - cpuAvg);
        std::cout << "[PF3A Bench 1080p] N=" << tier.count
                  << " case=" << sc.label
                  << " cpuMs=" << cpuAvg
                  << " gpuSyncMs=" << gpuWaitAvg
                  << " totalMs=" << totalAvg
                  << " draws=" << stats.drawCalls << "\n";
      }
    }
  }

  // Phase 3B/4: Camera DoF Bokeh, Per-Field measureStrength Audio, and .obj Mesh Rendering.
  {
    // 1) Camera Depth-of-Field bokeh difference check
    auto renderDof = [&](bool dofOn, std::vector<uint8_t>& outRgba) {
      auto proj = makeParticleFormTestProject("Sphere", true);
      auto& props = proj.compositions[0].elements[0].props;
      props.setInt("particleCount", 4096, 16, 100000, "1_form");
      props.setString("particleShape", "BokehRing", "sel GlowSphere Sphere Star BokehRing", "2_particle");
      props.setFloat("particleSize", 5.0f, 0.5f, 80.0f, "2_particle");
      props.setBool("dofEnabled", dofOn, "4_camera", "b");
      props.setFloat("dofFocusDistance", 520.0f, 80.0f, 4000.0f, "4_camera");
      props.setFloat("dofFocusRange", 160.0f, 10.0f, 2000.0f, "4_camera");
      props.setFloat("dofMaxBlur", 0.85f, 0.0f, 1.0f, "4_camera");
      props.setFloat("dofBokehExpand", 1.8f, 0.0f, 3.0f, "4_camera");
      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      REQUIRE(renderer.renderFrame(proj, audio, {1.0f / 60.0f, 0.5, 0.5, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      int rw = 0, rh = 0;
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, outRgba, true));
    };
    std::vector<uint8_t> dofOffFrame, dofOnFrame;
    renderDof(false, dofOffFrame);
    renderDof(true, dofOnFrame);
    CHECK(meanAbsDiff(dofOffFrame, dofOnFrame) > 1.5);

    // 2) Per-field measureStrength MVar audio pulsing
    iota::audio::AudioEngine bassAudio;
    bassAudio.loadTrack(iota::audio::createSyntheticSineTrack(90.0f, 3.0, 44100, 0.9f, "Bass"));
    auto renderFieldAudio = [&](const std::string& mvarStr, std::vector<uint8_t>& outRgba) {
      iota::model::Project p;
      auto comp = iota::model::createDefaultComposition(0);
      comp.elements.push_back(iota::model::createDefaultElement(iota::model::ElementType::AudioProvider));
      auto pf = iota::model::createDefaultElement(iota::model::ElementType::ParticleForm);
      pf.props.setFloat("displaceStrength", 0.0f, 0.0f, 500.0f, "3_displace");
      auto fe = iota::model::createDefaultDisplacementFieldEntry("RadialWave");
      fe.findChild("amplitude")->value = 0.0;
      fe.findChild("measureStrength")->value = mvarStr;
      pf.props.getOrAdd("displacementFields").children.push_back({"field_0", std::move(fe)});
      comp.elements.push_back(std::move(pf));
      p.compositions.push_back(std::move(comp));
      renderer.resetSimulation();
      iota::engine::RenderFrameStats stats;
      for (int f = 0; f < 10; ++f) {
        const double t = static_cast<double>(f) / 60.0;
        REQUIRE(renderer.renderFrame(p, bassAudio, {1.0f / 60.0f, t, t, true, 0.0f, true, 60.0f, ""}, 320, 180, {}, &stats));
      }
      int rw = 0, rh = 0;
      REQUIRE(device.readRenderTargetRgba(renderer.finalRenderTarget(), rw, rh, outRgba, true));
    };
    std::vector<uint8_t> fieldSilent, fieldBeat;
    renderFieldAudio("Nothing 0.0 0.0", fieldSilent);
    renderFieldAudio("Beat 120.0 0.0", fieldBeat);
    CHECK(meanAbsDiff(fieldSilent, fieldBeat) > 1.5);

    // 3) .obj Mesh distribution rendering + 1080p HDR benchmark at 10K/50K/100K
    const std::string octaObj =
        "v 0 1 0\nv 1 0 0\nv 0 0 1\nv -1 0 0\nv 0 0 -1\nv 0 -1 0\n"
        "f 1 2 3\nf 1 3 4\nf 1 4 5\nf 1 5 2\nf 6 3 2\nf 6 4 3\nf 6 5 4\nf 6 2 5\n";
    auto meshProj = makeParticleFormTestProject("Mesh", true);
    meshProj.localAssets["octa.obj"] = std::vector<uint8_t>(octaObj.begin(), octaObj.end());
    meshProj.compositions[0].elements[0].props.setString("meshAsset", "local:octa.obj", "asset", "1_form");

    for (int count : {10000, 50000, 100000}) {
      for (bool dofOn : {false, true}) {
        auto& props = meshProj.compositions[0].elements[0].props;
        props.setInt("particleCount", count, 16, 100000, "1_form");
        props.setFloat("particleSize", 3.5f, 0.5f, 80.0f, "2_particle");
        props.setBool("dofEnabled", dofOn, "4_camera", "b");
        props.setFloat("dofFocusDistance", 620.0f, 80.0f, 4000.0f, "4_camera");
        props.setFloat("dofFocusRange", 200.0f, 10.0f, 2000.0f, "4_camera");

        renderer.resetSimulation();
        iota::engine::RenderFrameStats stats;
        REQUIRE(renderer.renderFrame(meshProj, audio, {1.0f / 60.0f, 0.0, 0.0, true, 0.0f, true, 60.0f, ""}, 1920, 1080, {}, &stats));
        glFinish();
        CHECK(stats.activeParticles == static_cast<uint32_t>(count));

        double cpuSumMs = 0.0, totalSumMs = 0.0;
        constexpr int kFrames = 20;
        for (int f = 1; f <= kFrames; ++f) {
          const double t = static_cast<double>(f) / 60.0;
          const auto t0 = std::chrono::steady_clock::now();
          REQUIRE(renderer.renderFrame(meshProj, audio, {1.0f / 60.0f, t, t, true, 0.0f, true, 60.0f, ""}, 1920, 1080, {}, &stats));
          const auto tCpu = std::chrono::steady_clock::now();
          glFinish();
          const auto tEnd = std::chrono::steady_clock::now();
          cpuSumMs += std::chrono::duration<double, std::milli>(tCpu - t0).count();
          totalSumMs += std::chrono::duration<double, std::milli>(tEnd - t0).count();
        }
        const double cpuAvg = cpuSumMs / kFrames;
        const double totalAvg = totalSumMs / kFrames;
        std::cout << "[PF4 Bench 1080p] N=" << count
                  << " case=" << (dofOn ? "Mesh+DoF" : "Mesh_NoDoF")
                  << " cpuMs=" << cpuAvg
                  << " gpuSyncMs=" << std::max(0.0, totalAvg - cpuAvg)
                  << " totalMs=" << totalAvg
                  << " draws=" << stats.drawCalls << "\n";
      }
    }
  }

  renderer.shutdown();
  device.shutdown();
  glfwDestroyWindow(win);
  glfwTerminate();
}
