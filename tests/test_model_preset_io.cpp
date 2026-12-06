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
#include "iota/core/procedural_assets.hpp"
#include "iota/core/types.hpp"
#include "iota/core/utf8_path.hpp"
#include "iota/core/zip_archive.hpp"
#include "iota/engine/shader_params.hpp"
#include "iota/model/command_stack.hpp"
#include "iota/model/hierarchy_ops.hpp"
#include "iota/model/keyframes.hpp"
#include "iota/model/measured_var.hpp"
#include "iota/model/scene.hpp"
#include "iota/preset_io/preset_io.hpp"
#include "iota/preset_io/project_manager.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

TEST_CASE("Color and vector codecs round-trip cleanly") {
  using namespace iota::core;

  const ColorRgba c{0x12, 0x34, 0x56, 0x80};
  const int32_t argb = c.toArgbInt32();
  CHECK(argb == static_cast<int32_t>(0x80123456));
  const auto decoded = ColorRgba::fromArgbInt32(argb);
  CHECK(decoded.r == c.r);
  CHECK(decoded.g == c.g);
  CHECK(decoded.b == c.b);
  CHECK(decoded.a == c.a);

  const ColorHslaNorm h{0.625f, 0.75f, 0.45f, 0.9f};
  const auto rgba = h.toRgba();
  const auto back = ColorHslaNorm::fromRgba(rgba);
  CHECK(back.h == doctest::Approx(h.h).epsilon(0.02));
  CHECK(back.s == doctest::Approx(h.s).epsilon(0.02));
  CHECK(back.l == doctest::Approx(h.l).epsilon(0.02));
  CHECK(back.a == doctest::Approx(h.a).epsilon(0.02));

  const auto v = parseF2("0.250000 -0.750000");
  REQUIRE(v.has_value());
  CHECK(v->x == doctest::Approx(0.25f));
  CHECK(v->y == doctest::Approx(-0.75f));
}

TEST_CASE("Procedural internal resources cover core built-in URIs") {
  for (const char* uri : {"internalres:white",
                          "internalres:black",
                          "internalres:transparent",
                          "internalres:particle_blur01",
                          "internalres:particle_circle_blur4",
                          "internalres:vignette80",
                          "internalres:rainbow128",
                          "internalres:lens_flare",
                          "internalres:placeholderart5",
                          "internalres:anim128_g_m10_15"}) {
    auto img = iota::core::generateInternalResource(uri);
    REQUIRE_MESSAGE(img.has_value(), uri);
    CHECK(img->width > 0);
    CHECK(img->height > 0);
    CHECK(img->pixels.size() == static_cast<size_t>(img->width * img->height * 4));
  }
}

TEST_CASE("MeasuredVar parsing handles multi-slot strings and legacy child fallback") {
  using namespace iota::model;

  const auto parsed = parseMVarString("BeatCamShakeMore 0.5 0.5;Constant -0.001 -0.002");
  REQUIRE(parsed.slots.size() == 2);
  CHECK(parsed.slots[0].measureWhat == "BeatCamShakeMore");
  CHECK(parsed.slots[0].a == doctest::Approx(0.5f));
  CHECK(parsed.slots[1].measureWhat == "Constant");
  CHECK(parsed.slots[1].b == doctest::Approx(-0.002f));

  const auto formatted = formatMVarString(parsed);
  const auto reparsed = parseMVarString(formatted);
  REQUIRE(reparsed.slots.size() == 2);
  CHECK(reparsed.slots[1].b == doctest::Approx(-0.002f));
}

TEST_CASE("CommandStack undo and redo preserve Project state") {
  using namespace iota::model;
  Project proj = createStarterProject();
  CommandStack stack;
  stack.clear(proj);

  const size_t origComps = proj.compositions.size();
  proj.compositions.push_back(createDefaultComposition(1));
  stack.pushSnapshot("Add Comp", proj);
  CHECK(proj.compositions.size() == origComps + 1);
  CHECK(stack.canUndo());

  const Project* undone = stack.undo();
  REQUIRE(undone != nullptr);
  CHECK(undone->compositions.size() == origComps);
  CHECK(stack.canRedo());

  const Project* redone = stack.redo();
  REQUIRE(redone != nullptr);
  CHECK(redone->compositions.size() == origComps + 1);
}

TEST_CASE("VIZ archive round-trip preserves scene and localAssets") {
  using namespace iota::model;
  Project proj = createStarterProject();
  proj.localAssets["custom_logo.png"] = {0x89, 0x50, 0x4E, 0x47, 1, 2, 3, 4};

  const auto tempPath = std::filesystem::temp_directory_path() / "iota_test_roundtrip.viz";
  std::string err;
  REQUIRE_MESSAGE(iota::preset_io::saveProjectAsViz(proj, tempPath, &err), err);

  auto reloaded = iota::preset_io::loadProjectFromFile(tempPath, &err);
  std::filesystem::remove(tempPath);

  REQUIRE_MESSAGE(reloaded.has_value(), err);
  CHECK(reloaded->compositions.size() == proj.compositions.size());
  CHECK(reloaded->compositions[0].elements.size() == proj.compositions[0].elements.size());
  REQUIRE(reloaded->localAssets.contains("custom_logo.png"));
  CHECK(reloaded->localAssets.at("custom_logo.png") == proj.localAssets.at("custom_logo.png"));
}

TEST_CASE("All 18 built-in APK presets parse and round-trip cleanly") {
  const char* dirEnv = std::getenv("IOTA_TEST_PRESETS_DIR");
  if (dirEnv == nullptr) {
    MESSAGE("Skipping 18 APK preset test because IOTA_TEST_PRESETS_DIR is not set.");
    return;
  }

  const std::filesystem::path dir(dirEnv);
  REQUIRE(std::filesystem::exists(dir));

  for (int i = 0; i < 18; ++i) {
    const auto path = dir / ("visualizer_" + std::to_string(i) + ".json");
    INFO("Preset: " << path.string());
    REQUIRE(std::filesystem::exists(path));

    std::string err;
    auto proj = iota::preset_io::loadProjectFromFile(path, &err);
    REQUIRE_MESSAGE(proj.has_value(), err);
    CHECK(proj->version == "10");
    CHECK(proj->templateId == i);
    REQUIRE(!proj->compositions.empty());
    CHECK(!proj->compositions[0].elements.empty());

    // Round-trip serialize -> re-parse
    const std::string jsonOut = iota::preset_io::serializeProjectToJsonString(*proj, false);
    auto reparsed = iota::preset_io::parseProjectJsonString(jsonOut, &err);
    REQUIRE_MESSAGE(reparsed.has_value(), err);
    CHECK(reparsed->compositions.size() == proj->compositions.size());
    for (size_t c = 0; c < proj->compositions.size(); ++c) {
      CHECK(reparsed->compositions[c].elements.size() == proj->compositions[c].elements.size());
    }
  }
}

TEST_CASE("Built-in asset enumeration, project asset helpers, and metadata round-trip") {
  using namespace iota::model;

  const auto& internals = iota::core::listInternalResources();
  CHECK(internals.size() == 15);
  CHECK(std::find(internals.begin(), internals.end(), "internalres:lens_flare") != internals.end());

  Project proj = createStarterProject();
  proj.metadata.name = "Neon Horizon";
  proj.metadata.notes = "Club intro visualizer";
  proj.metadata.audioPath = "C:/music/track.mp3";
  proj.metadata.previewWidth = 1920;
  proj.metadata.previewHeight = 1080;
  proj.metadata.targetFps = 144;
  proj.metadata.customFolders = {"Textures", "Masks"};
  proj.metadata.assetFolders["bg.png"] = "Textures";
  proj.metadata.audioAssets["track.mp3"] = "C:/music/track.mp3";
  proj.localAssets["bg.png"] = {1, 2, 3, 4};
  proj.localAssets["unused_overlay.png"] = {5, 6, 7};

  Element img = createDefaultElement(ElementType::Image);
  CHECK(assignAssetToElement(img, "local:bg.png", false));
  CHECK(assignAssetToElement(img, "internalres:vignette80", true));
  proj.compositions[0].elements.push_back(std::move(img));

  CHECK(countAssetReferences(proj, "local:bg.png") == 1);
  CHECK(countAssetReferences(proj, "local:unused_overlay.png") == 0);
  CHECK(countAssetReferences(proj, "internalres:vignette80") == 1);

  CHECK_FALSE(renameLocalAsset(proj, "missing.png", "foo.png"));
  CHECK_FALSE(renameLocalAsset(proj, "bg.png", "unused_overlay.png"));
  CHECK(renameLocalAsset(proj, "bg.png", "hero_bg.png"));
  CHECK(countAssetReferences(proj, "local:bg.png") == 0);
  CHECK(countAssetReferences(proj, "local:hero_bg.png") == 1);
  CHECK(proj.metadata.assetFolders.at("hero_bg.png") == "Textures");

  CHECK(removeUnusedLocalAssets(proj) == 1);
  CHECK(proj.localAssets.size() == 1);
  CHECK(proj.localAssets.contains("hero_bg.png"));

  const auto tempIota = std::filesystem::temp_directory_path() / "iota_meta_test.iota";
  std::string err;
  REQUIRE_MESSAGE(iota::preset_io::saveProjectAutoFormat(proj, tempIota, &err), err);
  auto reloaded = iota::preset_io::loadProjectFromFile(tempIota, &err);
  std::filesystem::remove(tempIota);
  REQUIRE_MESSAGE(reloaded.has_value(), err);
  CHECK(reloaded->metadata.name == "Neon Horizon");
  CHECK(reloaded->metadata.notes == "Club intro visualizer");
  CHECK(reloaded->metadata.previewWidth == 1920);
  CHECK(reloaded->metadata.previewHeight == 1080);
  CHECK(reloaded->metadata.targetFps == 144);
  CHECK(reloaded->metadata.customFolders == std::vector<std::string>{"Textures", "Masks"});
  CHECK(reloaded->metadata.assetFolders.at("hero_bg.png") == "Textures");
  CHECK(reloaded->metadata.audioAssets.at("track.mp3") == "C:/music/track.mp3");
}

TEST_CASE("ProjectLibrary registry persistence, dedup, prune, and starter templates") {
  using namespace iota::preset_io;

  const auto& tpls = projectTemplates();
  REQUIRE(tpls.size() == 4);
  for (const auto& info : tpls) {
    auto proj = createProjectFromTemplate(info.kind, info.title, 1080, 1920, 60);
    CHECK(proj.metadata.name == info.title);
    CHECK(proj.metadata.previewWidth == 1080);
    CHECK(proj.metadata.previewHeight == 1920);
    CHECK(!proj.compositions.empty());
  }

  const auto tmpDir = std::filesystem::temp_directory_path();
  const auto existingA = tmpDir / "iota_lib_a.iota";
  const auto missingB = tmpDir / "iota_lib_missing_b.iota";
  {
    std::ofstream out(existingA, std::ios::binary);
    out << "stub";
  }
  std::filesystem::remove(missingB);

  ProjectLibrary lib;
  CHECK_FALSE(lib.suppressVizImportNotice());
  lib.setSuppressVizImportNotice(true);
  lib.recordOpened({"Project B", missingB.string(), "2026-01-01 10:00:00", 1, 0});
  lib.recordOpened({"Project A", existingA.string(), "2026-01-02 10:00:00", 2, 3});
  lib.recordOpened({"Project A Renamed", existingA.string(), "", 2, 4});
  REQUIRE(lib.entries().size() == 2);
  CHECK(lib.entries()[0].name == "Project A Renamed");

  const auto regPath = tmpDir / "iota_test_registry.json";
  REQUIRE(lib.save(regPath));

  ProjectLibrary reloaded;
  REQUIRE(reloaded.load(regPath));
  CHECK(reloaded.suppressVizImportNotice());
  CHECK(reloaded.entries().size() == 2);
  CHECK(reloaded.pruneMissing() == 1);
  CHECK(reloaded.entries().size() == 1);
  CHECK(reloaded.removeEntry(existingA.string()));
  CHECK(reloaded.entries().empty());

  std::filesystem::remove(existingA);
  std::filesystem::remove(regPath);
}

TEST_CASE("UTF-8 sanitization, Unicode paths, non-UTF-8 ZIP/JSON, and Unicode audio decode") {
  using namespace iota::core;
  using namespace iota::preset_io;

  struct TempFileCleanup {
    std::vector<std::filesystem::path> paths;
    ~TempFileCleanup() {
      std::error_code ec;
      for (const auto& p : paths) {
        std::filesystem::remove(p, ec);
      }
    }
  } cleanup;

  // 1. UTF-8 validation, BOM stripping, and safe codepoint truncation
  const std::string validUtf8 = "za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87_\xE9\x9F\xB3\xE6\xA5\xBD_\xF0\x9F\x8E\xB5";
  CHECK(sanitizeUtf8(validUtf8) == validUtf8);

  const std::string invalidBytes = "A\xB3\xEA\xFF\xFE\xC0\xAF\xED\xA0\x80Z";
  const std::string sanitized = sanitizeUtf8(invalidBytes);
  CHECK(sanitizeUtf8(sanitized) == sanitized);
  CHECK(sanitized.front() == 'A');
  CHECK(sanitized.back() == 'Z');
  CHECK(sanitized.find("\xEF\xBF\xBD") != std::string::npos);

  CHECK(stripUtf8Bom("\xEF\xBB\xBF{\"k\":1}") == "{\"k\":1}");
  CHECK(stripUtf8Bom("{\"k\":1}") == "{\"k\":1}");

  const std::string trunc = truncateUtf8("A\xE9\x9F\xB3\xE6\xA5\xBD\xF0\x9F\x8E\xB5Z", 3, "..");
  CHECK(trunc == "A\xE9\x9F\xB3\xE6\xA5\xBD..");
  CHECK(sanitizeUtf8(trunc) == trunc);

  CHECK(baseNameFromSlashPath("dir/sub\\t\x88o_\xFF.png") == "t\xEF\xBF\xBDo_\xEF\xBF\xBD.png");

  // 2. Wide/UTF-8 Unicode filesystem path conversion round-trips cleanly
  const std::filesystem::path tmpDir = std::filesystem::temp_directory_path();
  const std::filesystem::path unicodeIota = tmpDir / pathFromUtf8("iota_" + validUtf8 + ".iota");
  const std::filesystem::path unicodeJson = tmpDir / pathFromUtf8("iota_" + validUtf8 + ".json");
  const std::filesystem::path unicodeMissing =
      tmpDir / pathFromUtf8("iota_missing_\xE9\x9F\xB3\xE6\xA5\xBD_\xF0\x9F\x8E\xB5.iota");
  const std::filesystem::path unicodeReg =
      tmpDir / pathFromUtf8("iota_reg_\xC5\x82\xC5\xBC_\xE9\x9F\xB3\xE6\xA5\xBD.json");
  const std::filesystem::path unicodeWav = tmpDir / pathFromUtf8("iota_" + validUtf8 + ".wav");
  cleanup.paths = {unicodeIota, unicodeJson, unicodeReg, unicodeWav};

  const std::string u8Iota = pathToUtf8(unicodeIota);
  CHECK(sanitizeUtf8(u8Iota) == u8Iota);
  CHECK(pathFromUtf8(u8Iota) == unicodeIota);
  CHECK(pathExtensionUtf8(unicodeIota) == ".iota");
  CHECK(pathFilenameUtf8(unicodeIota).find(".iota") != std::string::npos);
  CHECK(pathStemUtf8(unicodeIota) == "iota_" + validUtf8);

  // 3. Saving and loading .iota & .json at Unicode paths, even with raw non-UTF-8 strings in memory
  auto proj = iota::model::createStarterProject();
  proj.metadata.name = "Project " + validUtf8;
  proj.metadata.notes = std::string("Notes \xB3\xEA\xFF ") + validUtf8;
  if (!proj.compositions.empty() && !proj.compositions[0].elements.empty()) {
    proj.compositions[0].elements[0].displayName = std::string("Layer \x80\xFF");
  }

  std::string err;
  const std::string dumped = serializeProjectToJsonString(proj, 2);
  CHECK_FALSE(dumped.empty());
  CHECK(sanitizeUtf8(dumped) == dumped);

  REQUIRE_MESSAGE(saveProjectAutoFormat(proj, unicodeIota, &err), err);
  REQUIRE_MESSAGE(saveProjectAutoFormat(proj, unicodeJson, &err), err);
  CHECK(pathExistsNoThrow(unicodeIota));
  CHECK(pathExistsNoThrow(unicodeJson));

  auto reloadedIota = loadProjectFromFile(unicodeIota, &err);
  REQUIRE_MESSAGE(reloadedIota.has_value(), err);
  CHECK(reloadedIota->metadata.name == "Project " + validUtf8);

  auto reloadedJson = loadProjectFromFile(unicodeJson, &err);
  REQUIRE_MESSAGE(reloadedJson.has_value(), err);
  CHECK(reloadedJson->metadata.name == "Project " + validUtf8);

  // 4. ZIP archive containing UTF-8 BOM + invalid raw bytes in scene.json & non-UTF-8 asset name
  const std::string bomAndInvalidJson =
      "\xEF\xBB\xBF"
      "{"
      "\"ver\":\"10\","
      "\"template\":0,"
      "\"compositions\":[{\"v\":\"Composition\",\"objType\":\"Composition\",\"_name\":\"Comp\",\"elements\":[]}],"
      "\"_desktopExt\":{\"projectMeta\":{\"name\":\"Raw\xFFName\"}}"
      "}";
  std::vector<ZipEntryData> zipEntries;
  zipEntries.push_back({"scene.json", std::vector<uint8_t>(bomAndInvalidJson.begin(), bomAndInvalidJson.end())});
  zipEntries.push_back({"assets/t\x88o_\xFF.png", std::vector<uint8_t>{0x89, 0x50, 0x4E, 0x47}});

  std::vector<uint8_t> zipBytes;
  REQUIRE_MESSAGE(writeZipToMemory(zipEntries, zipBytes, &err), err);
  auto zipLoaded = loadProjectFromMemory(zipBytes, &err);
  REQUIRE_MESSAGE(zipLoaded.has_value(), err);
  CHECK(zipLoaded->localAssets.contains("t\xEF\xBF\xBDo_\xEF\xBF\xBD.png"));
  const std::string reSerialized = serializeProjectToJsonString(*zipLoaded, -1);
  CHECK_FALSE(reSerialized.empty());

  // 5. ProjectLibrary with Unicode paths and pruneMissing
  ProjectLibrary lib;
  lib.recordOpened({"", pathToUtf8(unicodeMissing), "", 1, 0});
  lib.recordOpened({"", u8Iota, "", 1, 0});
  REQUIRE(lib.entries().size() == 2);
  CHECK(lib.entries()[0].name == "iota_" + validUtf8);
  REQUIRE(lib.save(unicodeReg));

  ProjectLibrary libReloaded;
  REQUIRE(libReloaded.load(unicodeReg));
  CHECK(libReloaded.entries().size() == 2);
  CHECK(libReloaded.pruneMissing() == 1);
  REQUIRE(libReloaded.entries().size() == 1);
  CHECK(libReloaded.removeEntry(u8Iota));
  CHECK(libReloaded.entries().empty());

  // 6. Audio decode from Unicode filename WAV (minimal 44-byte RIFF header + stereo PCM16 frames)
  {
    constexpr uint32_t kSampleRate = 44100;
    constexpr uint16_t kChannels = 2;
    constexpr uint16_t kBitsPerSample = 16;
    constexpr uint32_t kNumFrames = 1024;
    constexpr uint32_t kDataBytes = kNumFrames * kChannels * (kBitsPerSample / 8);
    constexpr uint32_t kRiffChunkSize = 36 + kDataBytes;
    constexpr uint32_t kByteRate = kSampleRate * kChannels * (kBitsPerSample / 8);
    constexpr uint16_t kBlockAlign = kChannels * (kBitsPerSample / 8);

    std::ofstream wavOut(unicodeWav, std::ios::binary | std::ios::trunc);
    REQUIRE(wavOut.is_open());
    auto writeU32 = [&](uint32_t v) { wavOut.write(reinterpret_cast<const char*>(&v), 4); };
    auto writeU16 = [&](uint16_t v) { wavOut.write(reinterpret_cast<const char*>(&v), 2); };
    wavOut.write("RIFF", 4);
    writeU32(kRiffChunkSize);
    wavOut.write("WAVE", 4);
    wavOut.write("fmt ", 4);
    writeU32(16);
    writeU16(1);
    writeU16(kChannels);
    writeU32(kSampleRate);
    writeU32(kByteRate);
    writeU16(kBlockAlign);
    writeU16(kBitsPerSample);
    wavOut.write("data", 4);
    writeU32(kDataBytes);
    for (uint32_t f = 0; f < kNumFrames; ++f) {
      const float phase = 2.0f * 3.14159265f * 440.0f * static_cast<float>(f) / static_cast<float>(kSampleRate);
      const int16_t s = static_cast<int16_t>(std::sin(phase) * 12000.0f);
      wavOut.write(reinterpret_cast<const char*>(&s), 2);
      wavOut.write(reinterpret_cast<const char*>(&s), 2);
    }
    REQUIRE(wavOut.good());
  }

  auto decodedTrack = iota::audio::decodeAudioFile(unicodeWav, 44100, &err);
  REQUIRE_MESSAGE(decodedTrack.has_value(), err);
  CHECK(decodedTrack->monoPcm.size() >= 512);
  CHECK(pathFromUtf8(decodedTrack->filePath) == unicodeWav);
  CHECK(sanitizeUtf8(decodedTrack->title) == decodedTrack->title);
}

TEST_CASE("Cross-platform serialization, path traversal guards, and audio portability") {
  using namespace iota::core;
  using namespace iota::model;
  using namespace iota::preset_io;

  // 1. Locale-independent float formatting always emits '.' and round-trips cleanly.
  CHECK(formatF2(Vec2{1.25f, -0.5f}) == "1.250000 -0.500000");
  CHECK(formatHsla4f(ColorHslaNorm{0.5f, 0.25f, 0.75f, 1.0f}) ==
        "0.500000 0.250000 0.750000 1.000000");
  const MVariableFloat mv = parseMVarString("Beat 0.125 0.875");
  const std::string mvFmt = formatMVarString(mv);
  CHECK(mvFmt == "Beat 0.125000 0.875000");
  CHECK(mvFmt.find(',') == std::string::npos);

  PropertyBag bag;
  bag.setFloat("scale", 0.5f, 0.25f, 2.5f, "1_appearance");
  bag.setVec2("pos", Vec2{0.1f, 0.9f}, -1.5f, 1.5f, "0_general");
  CHECK(bag.find("scale")->typeTag == "f 0.25 2.50");
  CHECK(bag.find("pos")->typeTag == "f2 -1.50 1.50");

  // 2. renameLocalAsset rejects traversal / separator filenames.
  Project proj = createStarterProject();
  proj.localAssets["logo.png"] = {1, 2, 3};
  CHECK_FALSE(renameLocalAsset(proj, "logo.png", "."));
  CHECK_FALSE(renameLocalAsset(proj, "logo.png", ".."));
  CHECK_FALSE(renameLocalAsset(proj, "logo.png", "../evil.png"));
  CHECK_FALSE(renameLocalAsset(proj, "logo.png", "sub/logo.png"));
  CHECK_FALSE(renameLocalAsset(proj, "logo.png", "sub\\logo.png"));
  CHECK(renameLocalAsset(proj, "logo.png", "brand_logo.png"));
  CHECK(proj.localAssets.contains("brand_logo.png"));

  // 3. Directory rejection in readZipFromFile / loadProjectFromFile and uppercase SCENE.JSON loading.
  const std::filesystem::path tmpDir =
      std::filesystem::temp_directory_path() / "iota_p2_portability_tests";
  std::error_code ec;
  std::filesystem::remove_all(tmpDir, ec);
  std::filesystem::create_directories(tmpDir / "audio", ec);

  std::string err;
  CHECK_FALSE(readZipFromFile(tmpDir, &err).has_value());
  CHECK_FALSE(loadProjectFromFile(tmpDir, &err).has_value());

  const std::string minimalSceneJson =
      R"({"ver":"10","template":0,"compositions":[{"v":"Composition","objType":"Composition","_name":"Comp","elements":[]}]})";
  std::vector<uint8_t> upperZip;
  REQUIRE_MESSAGE(writeZipToMemory(
                      {{"SCENE.JSON", std::vector<uint8_t>(minimalSceneJson.begin(), minimalSceneJson.end())}},
                      upperZip,
                      &err),
                  err);
  const auto loadedUpper = loadProjectFromMemory(upperZip, &err);
  REQUIRE_MESSAGE(loadedUpper.has_value(), err);
  CHECK(loadedUpper->compositions.size() == 1);

  // 4. Cross-OS external audio path saving and fallback resolution.
  const std::filesystem::path projFile = tmpDir / "demo.iota";
  const std::filesystem::path nestedAudio = tmpDir / "audio" / "track.wav";
  const std::filesystem::path siblingAudio = tmpDir / "win_song.mp3";
  {
    std::ofstream f1(nestedAudio, std::ios::binary);
    f1 << "RIFF";
    std::ofstream f2(siblingAudio, std::ios::binary);
    f2 << "ID3";
  }

  CHECK(makePortableAudioPath(pathToUtf8(nestedAudio), projFile) == "audio/track.wav");
  const auto resolvedRel = resolvePortableAudioPath("audio/track.wav", projFile);
  REQUIRE(resolvedRel.has_value());
  CHECK(std::filesystem::weakly_canonical(*resolvedRel) == std::filesystem::weakly_canonical(nestedAudio));

  const auto resolvedWinRel = resolvePortableAudioPath("audio\\track.wav", projFile);
  REQUIRE(resolvedWinRel.has_value());
  CHECK(std::filesystem::weakly_canonical(*resolvedWinRel) == std::filesystem::weakly_canonical(nestedAudio));

  const auto resolvedSibling =
      resolvePortableAudioPath("C:\\Users\\Alice\\Music\\win_song.mp3", projFile);
  REQUIRE(resolvedSibling.has_value());
  CHECK(std::filesystem::weakly_canonical(*resolvedSibling) == std::filesystem::weakly_canonical(siblingAudio));

  std::filesystem::remove_all(tmpDir, ec);
}

TEST_CASE("Bundled project templates manifest and archives load cleanly") {
  using namespace iota::core;
  using namespace iota::preset_io;

  const std::filesystem::path templatesDir =
      std::filesystem::path(IOTA_SOURCE_DIR) / "assets" / "templates";
  const auto catalog = loadBundledTemplateManifest(templatesDir, true);
  REQUIRE(catalog.size() >= 2);

  bool sawBeyond = false;
  bool sawBlaze = false;
  for (const auto& tpl : catalog) {
    if (tpl.id == "beyond_sdr") sawBeyond = true;
    if (tpl.id == "blaze_halo") sawBlaze = true;

    std::string err;
    auto proj = loadProjectFromBundledTemplate(tpl, {}, 0, 0, 0, &err);
    REQUIRE_MESSAGE(proj.has_value(), tpl.id << ": " << err);
    CHECK_FALSE(proj->compositions.empty());
    CHECK(proj->metadata.audioPath.empty());
    CHECK(proj->metadata.audioAssets.empty());
    CHECK(iota::model::removeUnusedLocalAssets(*proj) == 0);

    std::ifstream in(tpl.archivePath, std::ios::binary | std::ios::ate);
    REQUIRE(in.is_open());
    const auto sz = in.tellg();
    REQUIRE(sz > 0);
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    in.seekg(0, std::ios::beg);
    REQUIRE(in.read(reinterpret_cast<char*>(bytes.data()), sz).good());

    auto memProj = loadProjectFromBundledTemplateMemory(bytes, tpl, "Custom Remix", 1280, 720, 30, &err);
    REQUIRE_MESSAGE(memProj.has_value(), err);
    CHECK(memProj->metadata.name == "Custom Remix");
    CHECK(memProj->metadata.previewWidth == 1280);
    CHECK(memProj->metadata.previewHeight == 720);
    CHECK(memProj->metadata.targetFps == 30);
    CHECK(memProj->compositions.size() == proj->compositions.size());
    CHECK(memProj->localAssets.size() == proj->localAssets.size());
  }

  CHECK(sawBeyond);
  CHECK(sawBlaze);
}

TEST_CASE("SharedBytes copy-on-write preserves buffer identity across CommandStack snapshots") {
  using namespace iota::model;

  Project proj = createStarterProject();
  proj.localAssets["hero.png"] = std::vector<uint8_t>(256, 0xAB);
  const void* originalPtr = proj.localAssets.at("hero.png").sharedId();
  REQUIRE(originalPtr != nullptr);

  CommandStack stack(16);
  stack.clear(proj);

  // Non-asset edit must share the exact underlying asset allocation
  proj.metadata.name = "Renamed";
  stack.pushSnapshot("Rename", proj);
  CHECK(proj.localAssets.at("hero.png").sharedId() == originalPtr);

  const Project* prevSnap = stack.undo();
  REQUIRE(prevSnap != nullptr);
  CHECK(prevSnap->metadata.name != "Renamed");
  CHECK(prevSnap->localAssets.at("hero.png").sharedId() == originalPtr);
  CHECK(localAssetsEqual(proj.localAssets, prevSnap->localAssets));

  const Project* redoSnap = stack.redo();
  REQUIRE(redoSnap != nullptr);
  CHECK(redoSnap->metadata.name == "Renamed");
  CHECK(redoSnap->localAssets.at("hero.png").sharedId() == originalPtr);
  CHECK(localAssetsEqual(proj.localAssets, redoSnap->localAssets));

  // Replacing an asset produces a new buffer without mutating earlier snapshots
  proj.localAssets["hero.png"] = std::vector<uint8_t>(128, 0xCD);
  stack.pushSnapshot("Replace Asset", proj);
  const void* newPtr = proj.localAssets.at("hero.png").sharedId();
  REQUIRE(newPtr != nullptr);
  CHECK(newPtr != originalPtr);

  const Project* beforeReplace = stack.undo();
  REQUIRE(beforeReplace != nullptr);
  CHECK(beforeReplace->localAssets.at("hero.png").sharedId() == originalPtr);
  CHECK(beforeReplace->localAssets.at("hero.png").size() == 256);
  CHECK_FALSE(localAssetsEqual(proj.localAssets, beforeReplace->localAssets));
}

TEST_CASE("ZIP archive stores pre-compressed media uncompressed while compressing text assets") {
  using namespace iota::core;

  // Compressible payload so deflate actually triggers method 8 when compression is enabled
  std::vector<uint8_t> textBytes(2048, static_cast<uint8_t>('A'));
  std::vector<uint8_t> pngBytes(2048, static_cast<uint8_t>('P'));
  std::vector<uint8_t> mp4Bytes(2048, static_cast<uint8_t>('M'));

  std::vector<ZipEntryView> views = {
      {"scene.json", textBytes},
      {"shader.glsl", textBytes},
      {"photo.png", pngBytes},
      {"intro.MP4", mp4Bytes},
  };

  std::vector<uint8_t> zipBytes;
  std::string err;
  REQUIRE_MESSAGE(writeZipToMemory(views, zipBytes, &err), err);

  // Parse ZIP Central Directory headers (PK\x01\x02) via EOCD (PK\x05\x06)
  // to verify compression method and compressed sizes per entry.
  auto readU16 = [&](size_t off) -> uint16_t {
    return static_cast<uint16_t>(zipBytes[off]) |
           (static_cast<uint16_t>(zipBytes[off + 1]) << 8);
  };
  auto readU32 = [&](size_t off) -> uint32_t {
    return static_cast<uint32_t>(zipBytes[off]) |
           (static_cast<uint32_t>(zipBytes[off + 1]) << 8) |
           (static_cast<uint32_t>(zipBytes[off + 2]) << 16) |
           (static_cast<uint32_t>(zipBytes[off + 3]) << 24);
  };

  size_t eocdPos = std::string::npos;
  REQUIRE(zipBytes.size() >= 22);
  for (size_t i = zipBytes.size() - 22;; --i) {
    if (zipBytes[i] == 0x50 && zipBytes[i + 1] == 0x4B &&
        zipBytes[i + 2] == 0x05 && zipBytes[i + 3] == 0x06) {
      eocdPos = i;
      break;
    }
    if (i == 0) break;
  }
  REQUIRE(eocdPos != std::string::npos);

  const uint16_t totalEntries = readU16(eocdPos + 10);
  const uint32_t cdOffset = readU32(eocdPos + 16);
  REQUIRE(totalEntries == 4);

  struct CdInfo {
    uint16_t method = 0;
    uint32_t compSize = 0;
    uint32_t uncompSize = 0;
  };
  std::map<std::string, CdInfo> infos;
  size_t pos = cdOffset;
  for (uint16_t idx = 0; idx < totalEntries; ++idx) {
    REQUIRE(pos + 46 <= eocdPos);
    REQUIRE(zipBytes[pos] == 0x50);
    REQUIRE(zipBytes[pos + 1] == 0x4B);
    REQUIRE(zipBytes[pos + 2] == 0x01);
    REQUIRE(zipBytes[pos + 3] == 0x02);
    const uint16_t method = readU16(pos + 10);
    const uint32_t compSize = readU32(pos + 20);
    const uint32_t uncompSize = readU32(pos + 24);
    const uint16_t nameLen = readU16(pos + 28);
    const uint16_t extraLen = readU16(pos + 30);
    const uint16_t commentLen = readU16(pos + 32);
    REQUIRE(pos + 46 + nameLen + extraLen + commentLen <= eocdPos);
    std::string entryName(reinterpret_cast<const char*>(zipBytes.data() + pos + 46), nameLen);
    infos[entryName] = {method, compSize, uncompSize};
    pos += 46 + nameLen + extraLen + commentLen;
  }

  REQUIRE(infos.size() == 4);
  CHECK(infos.at("scene.json").method == 8);
  CHECK(infos.at("scene.json").compSize < infos.at("scene.json").uncompSize);
  CHECK(infos.at("shader.glsl").method == 8);
  CHECK(infos.at("shader.glsl").compSize < infos.at("shader.glsl").uncompSize);
  CHECK(infos.at("photo.png").method == 0);
  CHECK(infos.at("photo.png").compSize == infos.at("photo.png").uncompSize);
  CHECK(infos.at("intro.MP4").method == 0);
  CHECK(infos.at("intro.MP4").compSize == infos.at("intro.MP4").uncompSize);

  auto reloaded = readZipFromMemory(zipBytes, &err);
  REQUIRE_MESSAGE(reloaded.has_value(), err);
  REQUIRE(reloaded->size() == 4);
  CHECK((*reloaded)[0].bytes == textBytes);
  CHECK((*reloaded)[2].bytes == pngBytes);
  CHECK((*reloaded)[3].bytes == mp4Bytes);
}

TEST_CASE("Typed keyframes evaluate all value types, easing curves, and overshoot cubic bezier") {
  using namespace iota::model;
  using namespace iota::core;

  SUBCASE("Float easings and overshoot CubicBezier") {
    KeyframeTrack lin{0, 0, "blurRadius", {{0.0, 0.0f}, {2.0, 100.0f}}, KeyframeValueType::Float};
    CHECK(std::get<float>(evaluateKeyframeTrack(lin, -1.0)) == doctest::Approx(0.0f));
    CHECK(std::get<float>(evaluateKeyframeTrack(lin, 1.0)) == doctest::Approx(50.0f));
    CHECK(std::get<float>(evaluateKeyframeTrack(lin, 3.0)) == doctest::Approx(100.0f));

    KeyframeTrack hold = lin;
    hold.keyframes[0].easing = KeyframeEasing::Hold;
    CHECK(std::get<float>(evaluateKeyframeTrack(hold, 1.99)) == doctest::Approx(0.0f));
    CHECK(std::get<float>(evaluateKeyframeTrack(hold, 2.0)) == doctest::Approx(100.0f));

    KeyframeTrack easeIn = lin;
    easeIn.keyframes[0].easing = KeyframeEasing::EaseIn;
    CHECK(std::get<float>(evaluateKeyframeTrack(easeIn, 1.0)) < 50.0f);

    KeyframeTrack easeOut = lin;
    easeOut.keyframes[0].easing = KeyframeEasing::EaseOut;
    CHECK(std::get<float>(evaluateKeyframeTrack(easeOut, 1.0)) > 50.0f);

    KeyframeTrack easeIO = lin;
    easeIO.keyframes[0].easing = KeyframeEasing::EaseInOut;
    CHECK(std::get<float>(evaluateKeyframeTrack(easeIO, 1.0)) == doctest::Approx(50.0f).epsilon(0.01));

    // Overshoot bezier: cp1y = -0.6, cp2y = 1.6
    Keyframe k0{0.0, 0.0f, KeyframeEasing::CubicBezier, 0.4f, -0.6f, 0.2f, 1.6f};
    Keyframe k1{1.0, 100.0f, KeyframeEasing::Linear};
    KeyframeTrack bez{0, 0, "blurRadius", {k0, k1}, KeyframeValueType::Float};
    CHECK(std::get<float>(evaluateKeyframeTrack(bez, 0.08)) < 0.0f);
    CHECK(std::get<float>(evaluateKeyframeTrack(bez, 0.65)) > 100.0f);
  }

  SUBCASE("Int, Vec2, ColorRgba, ColorHsla, Bool, and String evaluation") {
    KeyframeTrack intTr{0, 0, "barCount", {{0.0, int64_t{10}}, {1.0, int64_t{20}}}, KeyframeValueType::Int};
    CHECK(std::get<int64_t>(evaluateKeyframeTrack(intTr, 0.5)) == 15);

    KeyframeTrack vecTr{0, 0, "scale", {{0.0, Vec2{1.0f, 2.0f}}, {1.0, Vec2{3.0f, 6.0f}}}, KeyframeValueType::Vec2};
    const auto vMid = std::get<Vec2>(evaluateKeyframeTrack(vecTr, 0.25));
    CHECK(vMid.x == doctest::Approx(1.5f));
    CHECK(vMid.y == doctest::Approx(3.0f));

    KeyframeTrack rgbaTr{0, 0, "colorFrom",
                         {{0.0, ColorRgba{0, 100, 200, 0}}, {1.0, ColorRgba{200, 200, 100, 250}}},
                         KeyframeValueType::ColorRgba};
    const auto cMid = std::get<ColorRgba>(evaluateKeyframeTrack(rgbaTr, 0.5));
    CHECK(cMid.r == 100);
    CHECK(cMid.g == 150);
    CHECK(cMid.b == 150);
    CHECK(cMid.a == 125);

    KeyframeTrack hslaTr{0, 0, "Color",
                         {{0.0, ColorHslaNorm{0.2f, 0.0f, 0.2f, 1.0f}},
                          {1.0, ColorHslaNorm{0.6f, 1.0f, 0.8f, 0.0f}}},
                         KeyframeValueType::ColorHsla};
    const auto hMid = std::get<ColorHslaNorm>(evaluateKeyframeTrack(hslaTr, 0.5));
    CHECK(hMid.h == doctest::Approx(0.4f));
    CHECK(hMid.s == doctest::Approx(0.5f));
    CHECK(hMid.l == doctest::Approx(0.5f));
    CHECK(hMid.a == doctest::Approx(0.5f));

    KeyframeTrack boolTr{0, 0, "visible", {{0.0, true}, {1.0, false}}, KeyframeValueType::Bool};
    CHECK(std::get<bool>(evaluateKeyframeTrack(boolTr, 0.9)) == true);
    CHECK(std::get<bool>(evaluateKeyframeTrack(boolTr, 1.0)) == false);

    KeyframeTrack strTr{0, 0, "text", {{0.0, std::string("A")}, {1.0, std::string("B")}}, KeyframeValueType::String};
    CHECK(std::get<std::string>(evaluateKeyframeTrack(strTr, 0.99)) == "A");
    CHECK(std::get<std::string>(evaluateKeyframeTrack(strTr, 1.0)) == "B");
  }

  SUBCASE("PropertyBag apply (dot-paths + MVar slots) and upsert/remove helpers") {
    auto img = createDefaultElement(ElementType::Image);
    auto split = createDefaultElement(ElementType::RgbSplitEffect);
    CHECK(inferKeyframeValueType(img.props, "scale") == KeyframeValueType::Vec2);
    CHECK(inferKeyframeValueType(img.props, "scale.x") == KeyframeValueType::Float);
    CHECK(inferKeyframeValueType(img.props, "saturation") == KeyframeValueType::Float);
    CHECK(inferKeyframeValueType(split.props, "splitAmount") == KeyframeValueType::Vec2);
    CHECK(inferKeyframeValueType(split.props, "splitAmount.x") == KeyframeValueType::Float);
    CHECK(inferKeyframeValueType(img.props, "Color") == KeyframeValueType::ColorHsla);
    CHECK(inferKeyframeValueType(img.props, "visible") == KeyframeValueType::Bool);

    CHECK(applyKeyframeValueToPropertyBag(img.props, "scale.x", 2.5f));
    CHECK(img.props.getVec2("scale").x == doctest::Approx(2.5f));

    CHECK(applyKeyframeValueToPropertyBag(split.props, "splitAmount", Vec2{0.25f, 0.75f}));
    const auto mv = parseMVarString(split.props.getString("splitAmount"));
    REQUIRE(!mv.slots.empty());
    CHECK(mv.slots[0].a == doctest::Approx(0.25f));
    CHECK(mv.slots[0].b == doctest::Approx(0.75f));

    std::vector<KeyframeTrack> tracks;
    upsertKeyframe(tracks, 0, 1, "scale", KeyframeValueType::Vec2,
                   Keyframe{1.0, Vec2{2.0f, 2.0f}, KeyframeEasing::EaseOut});
    upsertKeyframe(tracks, 0, 1, "scale", KeyframeValueType::Vec2,
                   Keyframe{0.0, Vec2{1.0f, 1.0f}, KeyframeEasing::EaseIn});
    const auto* tr = findKeyframeTrack(tracks, 0, 1, "SCALE");
    REQUIRE(tr != nullptr);
    REQUIRE(tr->keyframes.size() == 2);
    CHECK(tr->keyframes[0].timeSec == doctest::Approx(0.0));
    CHECK(removeKeyframeAtTime(tracks, 0, 1, "scale", 0.01, 0.02));
    CHECK(tracks.size() == 1);
    CHECK(removeKeyframeAtTime(tracks, 0, 1, "scale", 1.0, 0.02));
    CHECK(tracks.empty());
  }
}

TEST_CASE("Preset IO round-trips legacy v1 and typed/eased v2 keyframe tracks") {
  using namespace iota::model;
  using namespace iota::core;

  // 1. Legacy v1 JSON track without valType or easing
  Project base = createStarterProject();
  base.compositions[0].elements.push_back(createDefaultElement(ElementType::BlurEffect));
  std::string err;
  std::string v1Json = iota::preset_io::serializeProjectToJsonString(base);
  REQUIRE(!v1Json.empty());

  const size_t objTypePos = v1Json.rfind("\"objType\": \"Root\"");
  REQUIRE(objTypePos != std::string::npos);
  v1Json.replace(objTypePos, std::string("\"objType\": \"Root\"").size(),
                 "\"objType\": \"Root\",\n  \"_desktopExt\": {\"keyframeTracks\": [{\"comp\": 0, \"elem\": 1, \"prop\": \"blurRadius\", "
                 "\"keys\": [{\"t\": 0.5, \"v\": 12.5}]}]}");

  auto loadedV1 = iota::preset_io::parseProjectJsonString(v1Json, &err);
  REQUIRE_MESSAGE(loadedV1.has_value(), err);
  REQUIRE(loadedV1->desktopTracks.size() == 1);
  CHECK(loadedV1->desktopTracks[0].valueType == KeyframeValueType::Float);
  REQUIRE(loadedV1->desktopTracks[0].keyframes.size() == 1);
  CHECK(loadedV1->desktopTracks[0].keyframes[0].easing == KeyframeEasing::Linear);
  CHECK(std::get<float>(loadedV1->desktopTracks[0].keyframes[0].value) == doctest::Approx(12.5f));

  // 2. Typed v2 tracks round-trip (Vec2 bezier, ColorHsla, Bool, Composition -1)
  Project typed = createStarterProject();
  typed.desktopTracks = {
      {0, -1, "exposureEv",
       {{0.0, -1.5f, KeyframeEasing::EaseInOut}, {2.0, 1.0f, KeyframeEasing::Hold}},
       KeyframeValueType::Float},
      {0, 0, "scale",
       {{0.0, Vec2{1.0f, 1.0f}, KeyframeEasing::CubicBezier, 0.2f, -0.4f, 0.2f, 1.4f},
        {1.0, Vec2{2.0f, 3.0f}, KeyframeEasing::Linear}},
       KeyframeValueType::Vec2},
      {0, 0, "Color",
       {{0.0, ColorHslaNorm{0.1f, 0.8f, 0.5f, 1.0f}, KeyframeEasing::EaseOut}},
       KeyframeValueType::ColorHsla},
      {0, 0, "visible",
       {{0.0, true, KeyframeEasing::Hold}, {1.5, false, KeyframeEasing::Hold}},
       KeyframeValueType::Bool},
  };

  const std::string savedV2 = iota::preset_io::serializeProjectToJsonString(typed);
  REQUIRE(!savedV2.empty());
  auto reloadedV2 = iota::preset_io::parseProjectJsonString(savedV2, &err);
  REQUIRE_MESSAGE(reloadedV2.has_value(), err);
  REQUIRE(reloadedV2->desktopTracks.size() == 4);

  CHECK(reloadedV2->desktopTracks[0].elementIndex == -1);
  CHECK(reloadedV2->desktopTracks[0].keyframes[0].easing == KeyframeEasing::EaseInOut);

  CHECK(reloadedV2->desktopTracks[1].valueType == KeyframeValueType::Vec2);
  CHECK(reloadedV2->desktopTracks[1].keyframes[0].easing == KeyframeEasing::CubicBezier);
  CHECK(reloadedV2->desktopTracks[1].keyframes[0].cp1y == doctest::Approx(-0.4f));
  CHECK(reloadedV2->desktopTracks[1].keyframes[0].cp2y == doctest::Approx(1.4f));
  CHECK(std::get<Vec2>(reloadedV2->desktopTracks[1].keyframes[1].value).y == doctest::Approx(3.0f));

  CHECK(reloadedV2->desktopTracks[2].valueType == KeyframeValueType::ColorHsla);
  CHECK(std::get<ColorHslaNorm>(reloadedV2->desktopTracks[2].keyframes[0].value).s == doctest::Approx(0.8f));

  CHECK(reloadedV2->desktopTracks[3].valueType == KeyframeValueType::Bool);
  CHECK(std::get<bool>(reloadedV2->desktopTracks[3].keyframes[1].value) == false);
}

TEST_CASE("Hierarchy operations preserve elementIndex == -1 composition keyframe tracks") {
  using namespace iota::model;
  using namespace iota::core;

  Project proj = createStarterProject();
  proj.compositions[0].elements.push_back(createDefaultElement(ElementType::Image));
  proj.compositions[0].elements.push_back(createDefaultElement(ElementType::Text));
  proj.desktopTracks.push_back({0, -1, "exposureEv", {{0.0, 0.5f}}, KeyframeValueType::Float});
  proj.desktopTracks.push_back({0, 1, "scale", {{0.0, Vec2{1.0f, 1.0f}}}, KeyframeValueType::Vec2});

  const auto moved = moveElements(proj, {ElementRef{0, 1}}, 0, 0);
  REQUIRE(moved.size() == 1);
  CHECK(findKeyframeTrack(proj.desktopTracks, 0, -1, "exposureEv") != nullptr);
  CHECK(findKeyframeTrack(proj.desktopTracks, 0, 0, "scale") != nullptr);

  (void)deleteElements(proj, {ElementRef{0, 1}});
  CHECK(findKeyframeTrack(proj.desktopTracks, 0, -1, "exposureEv") != nullptr);
  CHECK(findKeyframeTrack(proj.desktopTracks, 0, 0, "scale") != nullptr);
}

TEST_CASE("CustomShader @param annotations parse and sync to Element properties") {
  using namespace iota::engine;
  using namespace iota::model;

  const std::string glsl = R"(
    // @param u_gain float 1.25 0.0 5.0 "Master Gain"
    // @param u_offset vec2 0.2 -0.3 -2.0 2.0 "Offset"
    // @param u_tint color #FF112233 "Tint Color"
    // @param u_steps int 4 1 16 "Steps"
    // @param u_invert bool true "Invert"
    uniform float u_gain;
    void main() { gl_FragColor = vec4(1.0); }
  )";

  const auto params = parseShaderParamAnnotations(glsl);
  REQUIRE(params.size() == 5);
  CHECK(params[0].name == "u_gain");
  CHECK(params[0].type == ShaderParamType::Float);
  CHECK(params[0].label == "Master Gain");
  CHECK(params[0].defVal[0] == doctest::Approx(1.25f));
  CHECK(params[0].hasBounds);
  CHECK(params[1].type == ShaderParamType::Vec2);
  CHECK(params[2].type == ShaderParamType::Color);
  CHECK(params[3].type == ShaderParamType::Int);
  CHECK(params[4].type == ShaderParamType::Bool);

  auto cs = createDefaultElement(ElementType::CustomShader);
  CHECK(syncShaderParamsToElementProps(cs, params));
  CHECK(cs.props.getFloat("u_gain") == doctest::Approx(1.25f));
  CHECK(cs.props.getVec2("u_offset").y == doctest::Approx(-0.3f));
  CHECK(cs.props.getInt("u_steps") == 4);
  CHECK(cs.props.getBool("u_invert") == true);

  // Re-syncing must preserve user-modified values
  cs.props.setFloat("u_gain", 3.5f, 0.0f, 5.0f, "2_shaderParams");
  CHECK_FALSE(syncShaderParamsToElementProps(cs, params));
  CHECK(cs.props.getFloat("u_gain") == doctest::Approx(3.5f));
}

TEST_CASE("AE/Premiere keyframe helpers: FPS tolerance, easing preservation, shift, reverse, separate/combine, nav") {
  using namespace iota::model;
  using namespace iota::core;

  // 1. Tolerance at 60fps & 120fps must be strictly less than one frame
  const double tol60 = keyframeTimeToleranceForFps(60.0);
  const double tol120 = keyframeTimeToleranceForFps(120.0);
  CHECK(tol60 < 1.0 / 60.0);
  CHECK(tol120 < 1.0 / 120.0);

  // 2. upsertKeyframePreservingEasing keeps easing & bezier handles when updating existing key
  std::vector<KeyframeTrack> tracks;
  Keyframe kf0{1.0, 0.25f, KeyframeEasing::CubicBezier, 0.12f, 0.85f, 0.44f, 0.98f};
  upsertKeyframe(tracks, 0, 1, "opacity", KeyframeValueType::Float, kf0);
  REQUIRE(upsertKeyframePreservingEasing(
      tracks, 0, 1, "opacity", KeyframeValueType::Float, 1.0 + 0.25 * tol60, 0.90f, tol60));
  const auto* tr = findKeyframeTrack(tracks, 0, 1, "opacity");
  REQUIRE(tr != nullptr);
  REQUIRE(tr->keyframes.size() == 1);
  CHECK(std::get<float>(tr->keyframes[0].value) == doctest::Approx(0.90f));
  CHECK(tr->keyframes[0].easing == KeyframeEasing::CubicBezier);
  CHECK(tr->keyframes[0].cp1x == doctest::Approx(0.12f));
  CHECK(tr->keyframes[0].cp2y == doctest::Approx(0.98f));

  // Stepping 1 frame creates a distinct second keyframe rather than overwriting
  REQUIRE(upsertKeyframePreservingEasing(
      tracks, 0, 1, "opacity", KeyframeValueType::Float, 1.0 + 1.0 / 60.0, 0.50f, tol60));
  REQUIRE(tr->keyframes.size() == 2);

  // 3. Prev / Next keyframe navigation (per-property and per-comp)
  auto prevT = findPrevKeyframeTime(tracks, 0, 1, "opacity", 1.0 + 1.0 / 60.0, tol60 * 0.5);
  REQUIRE(prevT.has_value());
  CHECK(*prevT == doctest::Approx(1.0));
  auto nextT = findNextKeyframeTime(tracks, 0, -2, {}, 0.5, tol60 * 0.5);
  REQUIRE(nextT.has_value());
  CHECK(*nextT == doctest::Approx(1.0));

  // 4. shiftLayerKeyframes moves only target layer and clamps at 0
  upsertKeyframe(tracks, 0, 2, "rotation", KeyframeValueType::Float, {3.0, 45.0f});
  CHECK(shiftLayerKeyframes(tracks, 0, 1, -1.5));
  CHECK(findKeyframeTrack(tracks, 0, 1, "opacity")->keyframes[0].timeSec == doctest::Approx(0.0));
  CHECK(findKeyframeTrack(tracks, 0, 2, "rotation")->keyframes[0].timeSec == doctest::Approx(3.0));

  // 5. reverseKeyframesInPlace swaps values & mirrors segment easing
  KeyframeTrack revTr;
  revTr.valueType = KeyframeValueType::Float;
  revTr.keyframes = {
      {1.0, 10.0f, KeyframeEasing::EaseIn, 0.42f, 0.0f, 1.0f, 1.0f},
      {2.0, 50.0f, KeyframeEasing::CubicBezier, 0.20f, 0.10f, 0.80f, 0.90f},
      {4.0, 90.0f, KeyframeEasing::Linear, 0.25f, 0.1f, 0.25f, 1.0f},
  };
  REQUIRE(reverseKeyframesInPlace(revTr, {0, 1, 2}));
  CHECK(revTr.keyframes[0].timeSec == doctest::Approx(1.0));
  CHECK(revTr.keyframes[1].timeSec == doctest::Approx(2.0));
  CHECK(revTr.keyframes[2].timeSec == doctest::Approx(4.0));
  CHECK(std::get<float>(revTr.keyframes[0].value) == doctest::Approx(90.0f));
  CHECK(std::get<float>(revTr.keyframes[1].value) == doctest::Approx(50.0f));
  CHECK(std::get<float>(revTr.keyframes[2].value) == doctest::Approx(10.0f));
  // Segment 0 reversed from old segment 1 (CubicBezier 0.20, 0.10, 0.80, 0.90) -> (0.20, 0.10, 0.80, 0.90)
  CHECK(revTr.keyframes[0].easing == KeyframeEasing::CubicBezier);
  CHECK(revTr.keyframes[0].cp1x == doctest::Approx(0.20f));
  CHECK(revTr.keyframes[0].cp2x == doctest::Approx(0.80f));
  // Segment 1 reversed from old segment 0 (EaseIn) -> EaseOut
  CHECK(revTr.keyframes[1].easing == KeyframeEasing::EaseOut);

  // 6. separateVec2TrackDimensions & combineVec2TrackDimensions round-trip
  PropertyBag bag;
  bag.setVec2("position", {0.5f, 0.5f}, -1.0f, 1.0f, "0_general");
  upsertKeyframe(tracks, 0, 3, "position", KeyframeValueType::Vec2,
                 {0.0, Vec2{0.1f, 0.2f}, KeyframeEasing::EaseInOut});
  upsertKeyframe(tracks, 0, 3, "position", KeyframeValueType::Vec2,
                 {2.0, Vec2{0.9f, 0.4f}, KeyframeEasing::Linear});
  REQUIRE(separateVec2TrackDimensions(tracks, bag, 0, 3, "position"));
  CHECK(findKeyframeTrack(tracks, 0, 3, "position") == nullptr);
  const auto* trX = findKeyframeTrack(tracks, 0, 3, "position.x");
  const auto* trY = findKeyframeTrack(tracks, 0, 3, "position.y");
  REQUIRE(trX != nullptr);
  REQUIRE(trY != nullptr);
  CHECK(std::get<float>(trX->keyframes[1].value) == doctest::Approx(0.9f));
  CHECK(std::get<float>(trY->keyframes[0].value) == doctest::Approx(0.2f));
  CHECK(trX->keyframes[0].easing == KeyframeEasing::EaseInOut);

  // Add an independent Y-only keyframe at t=1.0s then recombine
  upsertKeyframe(tracks, 0, 3, "position.y", KeyframeValueType::Float, {1.0, 0.7f});
  REQUIRE(combineVec2TrackDimensions(tracks, bag, 0, 3, "position"));
  CHECK(findKeyframeTrack(tracks, 0, 3, "position.x") == nullptr);
  CHECK(findKeyframeTrack(tracks, 0, 3, "position.y") == nullptr);
  const auto* recomb = findKeyframeTrack(tracks, 0, 3, "position");
  REQUIRE(recomb != nullptr);
  REQUIRE(recomb->keyframes.size() == 3);
  CHECK(std::get<Vec2>(recomb->keyframes[1].value).x == doctest::Approx(0.5f));  // EaseInOut(0.5)=0.5 -> (0.1+0.9)*0.5
  CHECK(std::get<Vec2>(recomb->keyframes[1].value).y == doctest::Approx(0.7f));
  CHECK(recomb->keyframes[0].easing == KeyframeEasing::EaseInOut);
}

TEST_CASE("Phase 2 per-keyframe tangent model, speed evaluation, Auto-Bezier, overshoot, and .iota round-trip") {
  using namespace iota::model;
  using namespace iota::core;

  // 1. applyKeyframeEasingPreset (F9 Easy Ease) produces 0 speed at endpoints and peak speed in center
  KeyframeTrack easeTr;
  easeTr.propertyPath = "opacity";
  easeTr.valueType = KeyframeValueType::Float;
  easeTr.keyframes = {{0.0, 0.0f}, {2.0, 1.0f}};
  applyKeyframeEasingPreset(easeTr, 0, KeyframeEasing::EaseInOut);
  applyKeyframeEasingPreset(easeTr, 1, KeyframeEasing::EaseInOut);
  CHECK(easeTr.keyframes[0].hasTangents);
  CHECK(easeTr.keyframes[1].hasTangents);
  CHECK(evaluateKeyframeTrackSpeed(easeTr, 0.0001) == doctest::Approx(0.0f).epsilon(0.01f));
  CHECK(evaluateKeyframeTrackSpeed(easeTr, 1.9999) == doctest::Approx(0.0f).epsilon(0.01f));
  CHECK(std::get<float>(evaluateKeyframeTrack(easeTr, 1.0)) == doctest::Approx(0.5f).epsilon(0.01f));
  CHECK(evaluateKeyframeTrackSpeed(easeTr, 1.0) > 0.6f);

  // 2. Zero-delta overshoot (v0 == v1 == 1.0 with outSpeed=+2, inSpeed=-2) arches cleanly > 1.0
  KeyframeTrack overTr;
  overTr.propertyPath = "scale";
  overTr.valueType = KeyframeValueType::Float;
  Keyframe kA{0.0, 1.0f, KeyframeEasing::CubicBezier};
  kA.hasTangents = true;
  kA.outInfluence = 0.35f;
  kA.outSpeed = 2.0f;
  Keyframe kB{2.0, 1.0f, KeyframeEasing::CubicBezier};
  kB.hasTangents = true;
  kB.inInfluence = 0.35f;
  kB.inSpeed = -2.0f;
  overTr.keyframes = {kA, kB};
  const float midVal = std::get<float>(evaluateKeyframeTrack(overTr, 1.0));
  CHECK(std::isfinite(midVal));
  CHECK(midVal > 1.3f);

  // 3. recomputeAutoTangents: smooth slope on monotone key, clamped 0.0 on local peak
  KeyframeTrack autoTr;
  autoTr.propertyPath = "rotation";
  autoTr.valueType = KeyframeValueType::Float;
  autoTr.keyframes = {
      {0.0, 0.0f, KeyframeEasing::CubicBezier},
      {1.0, 10.0f, KeyframeEasing::CubicBezier},
      {2.0, 30.0f, KeyframeEasing::CubicBezier},
      {3.0, 20.0f, KeyframeEasing::CubicBezier},
  };
  for (auto& kf : autoTr.keyframes) {
    kf.hasTangents = true;
    kf.tangentMode = KeyframeTangentMode::Auto;
  }
  recomputeAutoTangents(autoTr);
  CHECK(autoTr.keyframes[0].outSpeed == doctest::Approx(0.0f));
  // Interior monotone key (t=1): (30 - 0) / (2 - 0) = 15 u/s
  CHECK(autoTr.keyframes[1].inSpeed == doctest::Approx(15.0f));
  CHECK(autoTr.keyframes[1].outSpeed == doctest::Approx(15.0f));
  // Local extremum peak (t=2, v=30 between 10 and 20): clamped to 0.0
  CHECK(autoTr.keyframes[2].inSpeed == doctest::Approx(0.0f));
  CHECK(autoTr.keyframes[2].outSpeed == doctest::Approx(0.0f));

  // 4. Vec2 speed-space evaluation with tangents
  KeyframeTrack v2Tr;
  v2Tr.propertyPath = "position";
  v2Tr.valueType = KeyframeValueType::Vec2;
  v2Tr.keyframes = {{0.0, Vec2{0.0f, 0.0f}}, {2.0, Vec2{3.0f, 4.0f}}};  // distance = 5.0
  applyKeyframeEasingPreset(v2Tr, 0, KeyframeEasing::EaseInOut);
  applyKeyframeEasingPreset(v2Tr, 1, KeyframeEasing::EaseInOut);
  const auto midPos = std::get<Vec2>(evaluateKeyframeTrack(v2Tr, 1.0));
  CHECK(midPos.x == doctest::Approx(1.5f).epsilon(0.02f));
  CHECK(midPos.y == doctest::Approx(2.0f).epsilon(0.02f));
  CHECK(evaluateKeyframeTrackSpeed(v2Tr, 1.0) > 3.0f);

  // 5. reverseKeyframesInPlace mirrors tangent speeds and swaps influences
  KeyframeTrack revT;
  revT.valueType = KeyframeValueType::Float;
  Keyframe rk0{0.0, 10.0f, KeyframeEasing::CubicBezier};
  rk0.hasTangents = true;
  rk0.tangentMode = KeyframeTangentMode::Broken;
  rk0.inInfluence = 0.2f;
  rk0.outInfluence = 0.6f;
  rk0.inSpeed = 1.0f;
  rk0.outSpeed = 4.0f;
  Keyframe rk1{2.0, 50.0f, KeyframeEasing::CubicBezier};
  rk1.hasTangents = true;
  rk1.tangentMode = KeyframeTangentMode::Continuous;
  rk1.inInfluence = 0.4f;
  rk1.outInfluence = 0.5f;
  rk1.inSpeed = -2.0f;
  rk1.outSpeed = -2.0f;
  revT.keyframes = {rk0, rk1};
  REQUIRE(reverseKeyframesInPlace(revT, {0, 1}));
  CHECK(std::get<float>(revT.keyframes[0].value) == doctest::Approx(50.0f));
  CHECK(revT.keyframes[0].inInfluence == doctest::Approx(0.5f));
  CHECK(revT.keyframes[0].outInfluence == doctest::Approx(0.4f));
  CHECK(revT.keyframes[0].inSpeed == doctest::Approx(2.0f));
  CHECK(revT.keyframes[0].outSpeed == doctest::Approx(2.0f));
  CHECK(revT.keyframes[1].inInfluence == doctest::Approx(0.6f));
  CHECK(revT.keyframes[1].outInfluence == doctest::Approx(0.2f));
  CHECK(revT.keyframes[1].inSpeed == doctest::Approx(-4.0f));
  CHECK(revT.keyframes[1].outSpeed == doctest::Approx(-1.0f));

  // 6. .iota JSON round-trip preserves explicit tangents while legacy tracks remain hasTangents=false
  Project proj = createStarterProject();
  proj.compositions[0].elements.push_back(createDefaultElement(ElementType::Image));
  proj.desktopTracks.push_back({0, 0, "opacity", {kA, kB}, KeyframeValueType::Float});
  proj.desktopTracks.push_back(
      {0, 0, "rotation", {{0.0, 0.0f, KeyframeEasing::EaseOut}, {1.0, 90.0f}}, KeyframeValueType::Float});

  std::string err;
  const std::string saved = iota::preset_io::serializeProjectToJsonString(proj);
  auto reloaded = iota::preset_io::parseProjectJsonString(saved, &err);
  REQUIRE(reloaded.has_value());
  REQUIRE(reloaded->desktopTracks.size() == 2);
  const auto& rOp = reloaded->desktopTracks[0];
  REQUIRE(rOp.keyframes.size() == 2);
  CHECK(rOp.keyframes[0].hasTangents == true);
  CHECK(rOp.keyframes[0].outInfluence == doctest::Approx(0.35f));
  CHECK(rOp.keyframes[0].outSpeed == doctest::Approx(2.0f));
  CHECK(rOp.keyframes[1].inSpeed == doctest::Approx(-2.0f));
  // Legacy track without "tan" stays hasTangents=false
  CHECK(reloaded->desktopTracks[1].keyframes[0].hasTangents == false);
  CHECK(reloaded->desktopTracks[1].keyframes[0].easing == KeyframeEasing::EaseOut);
}

TEST_CASE("PresetIO: Work Area and Timeline Markers round-trip") {
  using namespace iota::model;
  Project proj = createStarterProject();
  proj.metadata.workAreaStartSec = 4.1;
  proj.metadata.workAreaEndSec = 18.5;
  proj.metadata.workAreaLoop = false;
  proj.metadata.markers = {
      {12.0, "Drop", 1},
      {4.1, "Intro End", 2},
  };

  std::string err;
  const std::string saved = iota::preset_io::serializeProjectToJsonString(proj, 2);
  auto reloaded = iota::preset_io::parseProjectJsonString(saved, &err);
  REQUIRE_MESSAGE(reloaded.has_value(), err);
  CHECK(reloaded->metadata.workAreaStartSec == doctest::Approx(4.1));
  CHECK(reloaded->metadata.workAreaEndSec == doctest::Approx(18.5));
  CHECK(reloaded->metadata.workAreaLoop == false);
  REQUIRE(reloaded->metadata.markers.size() == 2);
  // Markers are sorted by time on load
  CHECK(reloaded->metadata.markers[0].timeSec == doctest::Approx(4.1));
  CHECK(reloaded->metadata.markers[0].label == "Intro End");
  CHECK(reloaded->metadata.markers[0].colorIndex == 2);
  CHECK(reloaded->metadata.markers[1].timeSec == doctest::Approx(12.0));
  CHECK(reloaded->metadata.markers[1].label == "Drop");
  CHECK(reloaded->metadata.markers[1].colorIndex == 1);
}

TEST_CASE("Multi-Composition: stable IDs, per-comp settings, cycle detection, safe delete, and legacy migration") {
  using namespace iota::model;

  // 1. Legacy project JSON without _id migrates cleanly
  const std::string legacyJson = R"json({
    "ver": "10",
    "template": 0,
    "compositions": [
      {"v": "Composition", "objType": "Composition", "_name": "Main", "elements": []},
      {"v": "Composition", "objType": "Composition", "_name": "Sub", "elements": []}
    ]
  })json";
  std::string err;
  auto migrated = iota::preset_io::parseProjectJsonString(legacyJson, &err);
  REQUIRE_MESSAGE(migrated.has_value(), err);
  REQUIRE(migrated->compositions.size() == 2);
  CHECK(migrated->compositions[0].id == "comp_0");
  CHECK(migrated->compositions[1].id == "comp_1");
  CHECK(migrated->metadata.mainCompositionId == "comp_0");

  // 2. Stable IDs survive rename, reorder, and duplicate; per-comp dims/fps round-trip
  Project proj = createStarterProject();
  const int c1 = addComposition(proj, "Inner");
  const int c2 = addComposition(proj, "Outer");
  proj.compositions[static_cast<size_t>(c1)].width = 640;
  proj.compositions[static_cast<size_t>(c1)].height = 360;
  proj.compositions[static_cast<size_t>(c1)].fps = 24;
  const std::string id1 = proj.compositions[static_cast<size_t>(c1)].id;
  const std::string id2 = proj.compositions[static_cast<size_t>(c2)].id;
  CHECK(id1 != id2);

  // Nest c1 inside c2 via stable comp:<id> URI
  Element nestedLayer = createDefaultElement(ElementType::Image);
  nestedLayer.props.setString("customImage", formatCompIdUri(id1), "img", "1_image");
  proj.compositions[static_cast<size_t>(c2)].elements.push_back(std::move(nestedLayer));

  CHECK(countCompositionReferences(proj, id1) == 1);
  CHECK(findReferencingCompositions(proj, id1) == std::vector<int>{c2});
  CHECK(wouldCreateCompositionCycle(proj, c1, c2));   // nesting c2 inside c1 would cycle
  CHECK_FALSE(wouldCreateCompositionCycle(proj, 0, c2));

  // Rename & reorder must not break stable reference
  REQUIRE(renameComposition(proj, c1, "Renamed Inner"));
  REQUIRE(moveComposition(proj, c1, c2));
  const int newIdx1 = findCompositionIndexById(proj, id1);
  const int newIdx2 = findCompositionIndexById(proj, id2);
  REQUIRE(newIdx1 >= 0);
  REQUIRE(newIdx2 >= 0);
  CHECK(resolveCompositionRefIndex(proj, proj.compositions[static_cast<size_t>(newIdx2)].elements[0].props.getString("customImage")) == newIdx1);

  // Duplicate produces fresh unique ID
  const int dupIdx = duplicateComposition(proj, newIdx1);
  REQUIRE(dupIdx >= 0);
  CHECK(proj.compositions[static_cast<size_t>(dupIdx)].id != id1);

  // Round-trip serialization preserves _id, _width, _height, _fps, mainCompositionId
  proj.metadata.mainCompositionId = id2;
  const std::string saved = iota::preset_io::serializeProjectToJsonString(proj, 2);
  auto reloaded = iota::preset_io::parseProjectJsonString(saved, &err);
  REQUIRE_MESSAGE(reloaded.has_value(), err);
  CHECK(reloaded->metadata.mainCompositionId == id2);
  const int rIdx1 = findCompositionIndexById(*reloaded, id1);
  REQUIRE(rIdx1 >= 0);
  CHECK(reloaded->compositions[static_cast<size_t>(rIdx1)].width == 640);
  CHECK(reloaded->compositions[static_cast<size_t>(rIdx1)].height == 360);
  CHECK(reloaded->compositions[static_cast<size_t>(rIdx1)].fps == 24);

  // Safe delete clears incoming stable references and updates mainCompositionId
  REQUIRE(deleteCompositionById(*reloaded, id1));
  CHECK(findCompositionIndexById(*reloaded, id1) < 0);
  const int rIdx2 = findCompositionIndexById(*reloaded, id2);
  REQUIRE(rIdx2 >= 0);
  CHECK(reloaded->compositions[static_cast<size_t>(rIdx2)].elements[0].props.getString("customImage").empty());
  REQUIRE(deleteCompositionById(*reloaded, id2));
  CHECK(reloaded->metadata.mainCompositionId != id2);
  CHECK(findCompositionIndexById(*reloaded, reloaded->metadata.mainCompositionId) >= 0);
}
