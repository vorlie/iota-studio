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

#include "iota/core/http_client.hpp"
#include "iota/core/update_checker.hpp"
#include "iota/core/utf8_path.hpp"
#include "iota/preset_io/project_manager.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

TEST_CASE("UpdateChecker SemVer parsing, comparison, and HTTPS URL safety") {
  using namespace iota::core;

  SUBCASE("Built-in IOTA_STUDIO_VERSION parses cleanly") {
    const auto v = parseSemVer(IOTA_STUDIO_VERSION);
    REQUIRE(v.has_value());
    CHECK(v->major >= 1);
  }

  SUBCASE("parseSemVer accepts standard and v-prefixed versions") {
    const auto v1 = parseSemVer("1.3.1");
    REQUIRE(v1.has_value());
    CHECK(v1->major == 1);
    CHECK(v1->minor == 3);
    CHECK(v1->patch == 1);
    CHECK(v1->prerelease.empty());

    const auto v2 = parseSemVer("  v2.10.4-rc.1+build42 \n");
    REQUIRE(v2.has_value());
    CHECK(v2->major == 2);
    CHECK(v2->minor == 10);
    CHECK(v2->patch == 4);
    CHECK(v2->prerelease == "rc.1");

    const auto v3 = parseSemVer("V1.4");
    REQUIRE(v3.has_value());
    CHECK(v3->major == 1);
    CHECK(v3->minor == 4);
    CHECK(v3->patch == 0);

    CHECK_FALSE(parseSemVer("").has_value());
    CHECK_FALSE(parseSemVer("v").has_value());
    CHECK_FALSE(parseSemVer("1").has_value());
    CHECK_FALSE(parseSemVer("1.2.3.4").has_value());
    CHECK_FALSE(parseSemVer("1.2.").has_value());
    CHECK_FALSE(parseSemVer("1.2.x").has_value());
    CHECK_FALSE(parseSemVer("1.2.3-").has_value());
  }

  SUBCASE("SemVer precedence and isNewerVersion") {
    CHECK(isNewerVersion("1.3.1", "1.3.2"));
    CHECK(isNewerVersion("1.3.1", "v1.4.0"));
    CHECK(isNewerVersion("1.3.1", "2.0.0"));
    CHECK(isNewerVersion("1.3.1-rc.1", "1.3.1"));
    CHECK(isNewerVersion("1.3.1-alpha.2", "1.3.1-alpha.10"));
    CHECK(isNewerVersion("1.3.1-1", "1.3.1-beta"));

    CHECK(isNewerVersion("1.3.1", "1.3.2-rc.1"));
    CHECK_FALSE(isNewerVersion("1.3.1", "1.3.1"));
    CHECK_FALSE(isNewerVersion("1.3.1", "v1.3.0"));
    CHECK_FALSE(isNewerVersion("1.3.1", "1.3.1-rc.1"));
    CHECK_FALSE(isNewerVersion("1.3.1", "invalid"));
  }

  SUBCASE("isSafeHttpsUrl validates HTTPS URLs strictly") {
    CHECK(isSafeHttpsUrl("https://github.com/vorlie/iota-studio/releases/tag/v1.3.2"));
    CHECK(isSafeHttpsUrl("https://github.com/vorlie/iota-studio/releases/download/v1.3.2/iota_studio.exe"));

    CHECK_FALSE(isSafeHttpsUrl("http://github.com/vorlie/iota-studio/releases"));
    CHECK_FALSE(isSafeHttpsUrl("file:///C:/Windows/System32/cmd.exe"));
    CHECK_FALSE(isSafeHttpsUrl("javascript:alert(1)"));
    CHECK_FALSE(isSafeHttpsUrl("https://"));
    CHECK_FALSE(isSafeHttpsUrl("https://example.com/bad path"));
    CHECK_FALSE(isSafeHttpsUrl("https://example.com/bad\"quote"));
    CHECK_FALSE(isSafeHttpsUrl("https://example.com/\ncrlf"));
  }
}

TEST_CASE("parseGitHubReleaseJson extracts release metadata, assets, and update status") {
  using namespace iota::core;

  const char* kNewerPayload = R"({
    "tag_name": "v1.4.0",
    "name": "Iota Studio v1.4.0",
    "html_url": "https://github.com/vorlie/iota-studio/releases/tag/v1.4.0",
    "published_at": "2026-12-01T10:15:30Z",
    "prerelease": false,
    "draft": false,
    "body": "## What's New\n- Improved update workflow",
    "assets": [
      {
        "name": "source-archive.zip",
        "size": 102400,
        "browser_download_url": "https://github.com/vorlie/iota-studio/releases/download/v1.4.0/source-archive.zip"
      },
      {
        "name": "iota_studio.exe",
        "size": 2512000,
        "browser_download_url": "https://github.com/vorlie/iota-studio/releases/download/v1.4.0/iota_studio.exe"
      }
    ]
  })";

  SUBCASE("Detects newer release and selects platform-appropriate asset") {
    std::string err;
    const auto rel = parseGitHubReleaseJson(
        kNewerPayload, "1.3.1", UpdateChecker::kReleasesPageUrl, &err);
    REQUIRE_MESSAGE(rel.has_value(), err);
    CHECK(rel->updateAvailable);
    CHECK(rel->tagName == "v1.4.0");
    CHECK(rel->version == "1.4.0");
    CHECK(rel->title == "Iota Studio v1.4.0");
    CHECK(rel->htmlUrl == "https://github.com/vorlie/iota-studio/releases/tag/v1.4.0");
    CHECK(rel->publishedAt == "2026-12-01T10:15:30Z");
    CHECK(rel->releaseNotes.find("Improved update workflow") != std::string::npos);
#ifdef _WIN32
    CHECK(rel->assetName == "iota_studio.exe");
    CHECK(rel->assetSizeBytes == 2512000u);
    CHECK(rel->assetDownloadUrl ==
          "https://github.com/vorlie/iota-studio/releases/download/v1.4.0/iota_studio.exe");
#else
    CHECK(rel->assetName == "source-archive.zip");
    CHECK(rel->assetSizeBytes == 102400u);
#endif
  }

  SUBCASE("Up-to-date and older versions do not trigger updateAvailable") {
    const auto equalRel = parseGitHubReleaseJson(kNewerPayload, "1.4.0");
    REQUIRE(equalRel.has_value());
    CHECK_FALSE(equalRel->updateAvailable);

    const auto newerLocal = parseGitHubReleaseJson(kNewerPayload, "1.5.0");
    REQUIRE(newerLocal.has_value());
    CHECK_FALSE(newerLocal->updateAvailable);
  }

  SUBCASE("Draft, prerelease, and unsafe URLs are handled safely") {
    const char* kDraftOrUnsafe = R"json({
      "tag_name": "v2.0.0",
      "name": "Preview 2.0",
      "html_url": "javascript:evil()",
      "prerelease": true,
      "draft": false,
      "body": "Preview",
      "assets": [
        {
          "name": "bad.exe",
          "size": 123,
          "browser_download_url": "http://insecure.example/bad.exe"
        }
      ]
    })json";
    const auto rel = parseGitHubReleaseJson(kDraftOrUnsafe, "1.3.1");
    REQUIRE(rel.has_value());
    CHECK_FALSE(rel->updateAvailable);  // prerelease excluded
    CHECK(rel->htmlUrl == UpdateChecker::kReleasesPageUrl);
    CHECK(rel->assetDownloadUrl.empty());
  }

  SUBCASE("Malformed JSON or missing tag_name returns nullopt with error message") {
    std::string err;
    CHECK_FALSE(parseGitHubReleaseJson("{broken json", "1.3.1", UpdateChecker::kReleasesPageUrl, &err).has_value());
    CHECK_FALSE(err.empty());

    err.clear();
    CHECK_FALSE(parseGitHubReleaseJson(R"({"name":"no tag"})", "1.3.1", UpdateChecker::kReleasesPageUrl, &err).has_value());
    CHECK_FALSE(err.empty());
  }

  SUBCASE("Selects standard or MCP release asset based on preferMcpAsset and platform") {
    const char* kMultiAssetPayload = R"({
      "tag_name": "v1.7.0",
      "name": "Iota Studio v1.7.0",
      "html_url": "https://github.com/vorlie/iota-studio/releases/tag/v1.7.0",
      "published_at": "2026-11-24T18:00:00Z",
      "prerelease": false,
      "draft": false,
      "body": "Release 1.7.0",
      "assets": [
        {
          "name": "IotaStudio-MCP-Setup-1.7.0.exe",
          "size": 3600000,
          "browser_download_url": "https://github.com/vorlie/iota-studio/releases/download/v1.7.0/IotaStudio-MCP-Setup-1.7.0.exe"
        },
        {
          "name": "IotaStudio-Setup-1.7.0.exe",
          "size": 3500000,
          "browser_download_url": "https://github.com/vorlie/iota-studio/releases/download/v1.7.0/IotaStudio-Setup-1.7.0.exe"
        },
        {
          "name": "IotaStudio-MCP-1.7.0-x86_64.AppImage",
          "size": 4100000,
          "browser_download_url": "https://github.com/vorlie/iota-studio/releases/download/v1.7.0/IotaStudio-MCP-1.7.0-x86_64.AppImage"
        },
        {
          "name": "IotaStudio-1.7.0-x86_64.AppImage",
          "size": 4000000,
          "browser_download_url": "https://github.com/vorlie/iota-studio/releases/download/v1.7.0/IotaStudio-1.7.0-x86_64.AppImage"
        }
      ]
    })";

    const auto stdRel = parseGitHubReleaseJson(
        kMultiAssetPayload, "1.6.0", UpdateChecker::kReleasesPageUrl, nullptr, false);
    REQUIRE(stdRel.has_value());
    const auto mcpRel = parseGitHubReleaseJson(
        kMultiAssetPayload, "1.6.0", UpdateChecker::kReleasesPageUrl, nullptr, true);
    REQUIRE(mcpRel.has_value());

#ifdef _WIN32
    CHECK(stdRel->assetName == "IotaStudio-Setup-1.7.0.exe");
    CHECK(mcpRel->assetName == "IotaStudio-MCP-Setup-1.7.0.exe");
#else
    CHECK(stdRel->assetName == "IotaStudio-1.7.0-x86_64.AppImage");
    CHECK(mcpRel->assetName == "IotaStudio-MCP-1.7.0-x86_64.AppImage");
#endif

    // Fallback when MCP build sees a release containing only standard assets
    const auto fallbackRel = parseGitHubReleaseJson(
        kNewerPayload, "1.3.1", UpdateChecker::kReleasesPageUrl, nullptr, true);
    REQUIRE(fallbackRel.has_value());
#ifdef _WIN32
    CHECK(fallbackRel->assetName == "iota_studio.exe");
#else
    CHECK(fallbackRel->assetName == "source-archive.zip");
#endif
  }
}

TEST_CASE("sha256Hex, parseCommunityCatalogJson, and community template checksum verification") {
  using namespace iota::core;
  using namespace iota::preset_io;

  SUBCASE("sha256Hex matches standard NIST test vectors") {
    CHECK(sha256Hex({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::string abc = "abc";
    CHECK(sha256Hex({reinterpret_cast<const uint8_t*>(abc.data()), abc.size()}) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string longVec = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha256Hex({reinterpret_cast<const uint8_t*>(longVec.data()), longVec.size()}) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  }

  SUBCASE("parseCommunityCatalogJson validates HTTPS URLs and rejects invalid payloads") {
    const char* kCatalog = R"({
      "schemaVersion": 1,
      "templates": [
        {
          "id": "beyond-sdr",
          "title": "Beyond SDR",
          "summary": "Shader showcase",
          "author": {"name": "Charlie", "url": "https://github.com/vorlie"},
          "license": "GPL-3.0-or-later",
          "category": "Shader Showcase",
          "tags": ["shaders", "bloom"],
          "minVersion": "1.16.0",
          "featured": true,
          "width": 1920,
          "height": 1080,
          "fps": 60,
          "compositionCount": 8,
          "elementCount": 44,
          "hasCustomShaders": true,
          "previewUrl": "https://vorlie.github.io/iota-studio-templates/templates/beyond-sdr/preview.webp",
          "archiveUrl": "https://vorlie.github.io/iota-studio-templates/templates/beyond-sdr/template.iota",
          "archiveSize": 149296,
          "archiveSha256": "3695C1A4314EA4283C3BBD631F58C2CED13B71B6FE492C8843F8AED525233B11"
        },
        {
          "id": "bad-http",
          "title": "Insecure HTTP",
          "archiveUrl": "http://example.com/bad.iota"
        }
      ]
    })";

    std::string err;
    const auto parsed = parseCommunityCatalogJson(kCatalog, &err);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 1);
    CHECK((*parsed)[0].id == "beyond-sdr");
    CHECK((*parsed)[0].authorName == "Charlie");
    CHECK((*parsed)[0].hasCustomShaders == true);
    CHECK((*parsed)[0].archiveSha256 == "3695c1a4314ea4283c3bbd631f58c2ced13b71b6fe492c8843f8aed525233b11");
    CHECK(parseCommunityCatalogJson("{bad json", &err) == std::nullopt);
    CHECK(!err.empty());
    CHECK(!defaultCommunityTemplatesCacheDir().empty());
  }

  SUBCASE("loadProjectFromCommunityTemplateMemory enforces SHA-256 verification on real .iota bytes") {
    const std::filesystem::path samplePath =
        iota::core::pathFromUtf8(IOTA_SOURCE_DIR) / "assets" / "templates" / "beyond_sdr.iota";
    std::ifstream ifs(samplePath, std::ios::binary | std::ios::ate);
    REQUIRE(ifs.is_open());
    const auto sz = ifs.tellg();
    REQUIRE(sz > 0);
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    REQUIRE(ifs.read(reinterpret_cast<char*>(bytes.data()), sz).good());

    CommunityTemplateInfo info;
    info.id = "beyond-sdr";
    info.title = "Beyond SDR";
    info.archiveUrl = "https://vorlie.github.io/iota-studio-templates/templates/beyond-sdr/template.iota";
    info.archiveSha256 = sha256Hex(bytes);

    std::string err;
    const auto okProj = loadProjectFromCommunityTemplateMemory(bytes, info, "", 0, 0, 0, &err);
    REQUIRE(okProj.has_value());
    CHECK(okProj->compositions.size() == 8);

    info.archiveSha256 = "0000000000000000000000000000000000000000000000000000000000000000";
    const auto badProj = loadProjectFromCommunityTemplateMemory(bytes, info, "", 0, 0, 0, &err);
    CHECK(!badProj.has_value());
    CHECK(err.find("checksum mismatch") != std::string::npos);
  }
}
