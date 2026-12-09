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

#include "editor_app.hpp"

#include "inspector_panel.hpp"
#include "sound_keys_panel.hpp"

#include "platform_desktop.hpp"

#include "iota/core/utf8_path.hpp"
#include "iota/engine/builtin_shader_library.hpp"
#include "iota/engine/shader_params.hpp"
#include "iota/engine/video_decoder.hpp"
#include "iota/preset_io/preset_io.hpp"
#ifdef __EMSCRIPTEN__
#include "iota/rhi/webgl2_device.hpp"
#include <emscripten.h>
#else
#include "iota/rhi/gl45_device.hpp"
#endif

#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <unordered_set>
#include <vector>

namespace iota::studio {

namespace {

#ifdef IOTA_ENABLE_MCP
constexpr bool kPreferMcpReleaseAsset = true;
#else
constexpr bool kPreferMcpReleaseAsset = false;
#endif

void convertExternalVideoPathsToPortable(iota::model::Project& proj,
                                         const std::filesystem::path& projectPath) {
  for (auto& comp : proj.compositions) {
    for (auto& el : comp.elements) {
      if (el.type != iota::model::ElementType::Video) continue;
      if (auto* ep = el.props.find("videoPath")) {
        if (const auto* sv = std::get_if<std::string>(&ep->value)) {
          if (!sv->empty() && sv->rfind("local:", 0) != 0) {
            ep->value = iota::core::makePortableMediaPath(*sv, projectPath);
          }
        }
      }
    }
  }
}

std::vector<uint8_t> readAllBytes(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f.is_open()) return {};
  const auto sz = f.tellg();
  if (sz <= 0) return {};
  std::vector<uint8_t> out(static_cast<size_t>(sz));
  f.seekg(0, std::ios::beg);
  f.read(reinterpret_cast<char*>(out.data()), sz);
  return out;
}

bool supportsAdaptiveSwapInterval() noexcept {
#ifdef __EMSCRIPTEN__
  return false;
#else
  return glfwExtensionSupported("WGL_EXT_swap_control_tear") == GLFW_TRUE ||
         glfwExtensionSupported("GLX_EXT_swap_control_tear") == GLFW_TRUE ||
         glfwExtensionSupported("EGL_EXT_swap_control_tear") == GLFW_TRUE;
#endif
}

}  // namespace

EditorApp::EditorApp() = default;

EditorApp::~EditorApp() {
  shutdown();
}

bool EditorApp::initialize(bool headlessSmokeTest) {
  isSmokeTest_ = headlessSmokeTest;
  if (!glfwInit()) {
    std::cerr << "Failed to initialize GLFW\n";
    return false;
  }

#ifdef __EMSCRIPTEN__
  glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
  int initW = 1280;
  int initH = 720;
  platform::queryWebCanvasSize(initW, initH);
  window_ = glfwCreateWindow(initW, initH, "Iota Studio", nullptr, nullptr);
#else
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_VISIBLE, headlessSmokeTest ? GLFW_FALSE : GLFW_TRUE);
  platform::applyWindowHintsBeforeCreate();

  window_ = glfwCreateWindow(headlessSmokeTest ? 320 : 1600,
                             headlessSmokeTest ? 240 : 940,
                             "Iota Studio",
                             nullptr,
                             nullptr);
#endif
  if (!window_) {
    std::cerr << "Failed to create GLFW OpenGL window\n";
    glfwTerminate();
    return false;
  }

  glfwMakeContextCurrent(window_);
#ifdef GLFW_PLATFORM_WAYLAND
  isWaylandPlatform_ = (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND);
#endif
  if (!headlessSmokeTest && isWaylandPlatform_) {
    waylandPacer_.attach(window_);
  }
  applySwapIntervalForCurrentMode();

  if (!headlessSmokeTest) {
    platform::applyWindowIcon(window_, appIconBig_, appIconSmall_);
  }

  std::string err;
#ifdef __EMSCRIPTEN__
  auto webDev = std::make_unique<iota::rhi::WebGl2RenderDevice>();
  if (!webDev->initialize(&err)) {
    std::cerr << "WebGL2 device init failed: " << err << "\n";
    return false;
  }
  device_ = std::move(webDev);
#else
  auto glDev = std::make_unique<iota::rhi::Gl45RenderDevice>();
  if (!glDev->initialize(&err)) {
    std::cerr << "GL45 device init failed: " << err << "\n";
    return false;
  }
  device_ = std::move(glDev);
#endif
  if (!renderer_.initialize(device_.get(), &err)) {
    std::cerr << "SceneRenderer init failed: " << err << "\n";
    return false;
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  layoutIniPath_ = headlessSmokeTest ? std::string{} : platform::defaultLayoutIniPath();
  io.IniFilename = headlessSmokeTest ? nullptr : layoutIniPath_.c_str();

  applyStudioTheme();

  platform::loadPlatformImGuiFonts(io, codeFont_);

  if (!ImGui_ImplGlfw_InitForOpenGL(window_, true) ||
#ifdef __EMSCRIPTEN__
      !ImGui_ImplOpenGL3_Init("#version 300 es")
#else
      !ImGui_ImplOpenGL3_Init("#version 450")
#endif
  ) {
    std::cerr << "Failed to initialize Dear ImGui GLFW/OpenGL3 backends\n";
    return false;
  }
#ifdef __EMSCRIPTEN__
  ImGui_ImplGlfw_InstallEmscriptenCallbacks(window_, "#canvas");
#endif
  imguiInitialized_ = true;

  if (!headlessSmokeTest) {
    const float rawScale = ImGui_ImplGlfw_GetContentScaleForWindow(window_);
    if (rawScale > 0.0f) {
      applyUiDpiScale(rawScale);
    }
  }

  project_ = iota::model::createStarterProject();
  if (!project_.compositions.empty() && project_.compositions[0].elements.size() > 4) {
    setSingleSelection(0, 4);  // Circular Spectrum default selection
  } else {
    setSingleSelection(0, -1);
  }
  undoStack_.clear(project_);
  loadBundledTemplateCatalog();
  if (!isSmokeTest_) {
    projectLibrary_.load(iota::preset_io::ProjectLibrary::defaultRegistryPath());
    if (!projectLibrary_.welcomeShown() || projectLibrary_.showWelcomeOnStartup()) {
      showWelcomePanel_ = true;
      welcomePanelState_.focusRequested = true;
      if (!projectLibrary_.welcomeShown()) {
        projectLibrary_.setWelcomeShown(true);
        projectLibrary_.save(iota::preset_io::ProjectLibrary::defaultRegistryPath());
      }
    }
    lastUserActivityWallSec_ = glfwGetTime();
#ifndef __EMSCRIPTEN__
    discordPresence_.setExpanded(projectLibrary_.discordExpandedPresence());
    discordPresence_.setEnabled(projectLibrary_.discordRichPresenceEnabled());
    updateChecker_.startCheckAsync(IOTA_STUDIO_VERSION,
                                   iota::core::UpdateChecker::kDefaultRepoOwner,
                                   iota::core::UpdateChecker::kDefaultRepoName,
                                   false,
                                   kPreferMcpReleaseAsset);
#endif
  }
#ifdef __EMSCRIPTEN__
  platform::setWebDropHandlers(
      [this](std::filesystem::path dropped) { handleDroppedOrPickedFile(dropped); },
      [this](platform::DecodedAudioPayload payload) {
        loadDecodedAudioTrack(std::move(payload));
      },
      [this](std::string errMsg) { statusBanner_ = "Drop error: " + errMsg; });
#endif
  updateWindowTitle();

  actionLoadBuiltinTestTone(110.0f);
  lastWallTimeSec_ = glfwGetTime();
  return true;
}

void EditorApp::shutdown() {
  if (asyncAlive_) {
    asyncAlive_->store(false, std::memory_order_release);
  }
  discordPresence_.shutdown();
#ifdef IOTA_ENABLE_MCP
  mcpBridgeHost_.stop();
#endif
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  exportSession_.cancel();
  encoderProbe_.cancel();
#endif
  updateChecker_.cancel();
  renderer_.shutdown();
  device_.reset();

  if (imguiInitialized_) {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    imguiInitialized_ = false;
  }
  waylandPacer_.detach();
  if (window_) {
    glfwDestroyWindow(window_);
    window_ = nullptr;
    glfwTerminate();
  }
  platform::destroyWindowIcons(appIconBig_, appIconSmall_);
}

void EditorApp::applySwapIntervalForCurrentMode() noexcept {
#ifdef __EMSCRIPTEN__
  return;
#else
  if (!window_) {
    return;
  }
  if (isSmokeTest_ || isWaylandPlatform_) {
    // Avoid blocking indefinitely in eglSwapBuffers() when a Wayland surface is occluded or on another workspace.
    glfwSwapInterval(0);
    if (vsyncMode_ == VSyncMode::Off) {
      waylandPacer_.cancelPendingFrame();
    }
    return;
  }
  switch (vsyncMode_) {
    case VSyncMode::Off:
      glfwSwapInterval(0);
      break;
    case VSyncMode::Adaptive:
      glfwSwapInterval(supportsAdaptiveSwapInterval() ? -1 : 1);
      break;
    case VSyncMode::On:
    default:
      glfwSwapInterval(1);
      break;
  }
#endif
}

int EditorApp::currentTargetFps() const noexcept {
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  return exportCfg_.fps;
#else
  return targetFpsSetting_;
#endif
}

int EditorApp::currentMonitorRefreshRateHz() const noexcept {
  GLFWmonitor* mon = window_ ? glfwGetWindowMonitor(window_) : nullptr;
  if (!mon) {
    mon = glfwGetPrimaryMonitor();
  }
  if (mon) {
    if (const GLFWvidmode* mode = glfwGetVideoMode(mon); mode != nullptr && mode->refreshRate > 0) {
      return std::clamp(mode->refreshRate, 30, 360);
    }
  }
  return 60;
}

void EditorApp::applyUiDpiScale(float scale) {
  const float clamped = std::clamp(scale, 1.0f, 3.0f);
  ImGuiStyle& style = ImGui::GetStyle();
  style = ImGuiStyle();
  applyStudioTheme();
  style.ScaleAllSizes(clamped);
  style.FontScaleDpi = clamped;
  uiDpiScale_ = clamped;
}

void EditorApp::applyStudioTheme() {
  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding = 4.0f;
  style.FrameRounding = 3.0f;
  style.GrabRounding = 3.0f;
  style.TabRounding = 3.0f;
  style.ScrollbarRounding = 4.0f;
  style.FramePadding = ImVec2(6.0f, 4.0f);
  style.ItemSpacing = ImVec2(7.0f, 5.0f);

  auto* c = style.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.085f, 0.095f, 0.115f, 1.0f);
  c[ImGuiCol_Header] = ImVec4(0.16f, 0.24f, 0.34f, 0.85f);
  c[ImGuiCol_HeaderHovered] = ImVec4(0.22f, 0.36f, 0.50f, 0.90f);
  c[ImGuiCol_Button] = ImVec4(0.16f, 0.25f, 0.36f, 1.0f);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.39f, 0.56f, 1.0f);
  c[ImGuiCol_CheckMark] = ImVec4(0.25f, 0.82f, 0.98f, 1.0f);
  c[ImGuiCol_SliderGrab] = ImVec4(0.22f, 0.72f, 0.92f, 1.0f);
  c[ImGuiCol_TabActive] = ImVec4(0.18f, 0.30f, 0.44f, 1.0f);
  c[ImGuiCol_TitleBgActive] = ImVec4(0.11f, 0.14f, 0.19f, 1.0f);
}

void EditorApp::setupDefaultDockLayout(unsigned int dockspaceId, bool forceReset) {
  dockLayoutBuilt_ = true;
  if (!forceReset && !layoutIniPath_.empty() &&
      iota::core::pathExistsNoThrow(iota::core::pathFromUtf8(layoutIniPath_))) {
    return;
  }

  ImGui::DockBuilderRemoveNode(dockspaceId);
  ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->WorkSize);

  // After Effects-style layout: Project (Left), Viewport (Center), Inspector (Right), Timeline (Bottom)
  ImGuiID dockMain = dockspaceId;
  ImGuiID dockRight = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.26f, nullptr, &dockMain);
  ImGuiID dockBottom = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down, 0.35f, nullptr, &dockMain);
  ImGuiID dockLeft = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left, 0.22f, nullptr, &dockMain);

  ImGui::DockBuilderDockWindow("Project", dockLeft);
  ImGui::DockBuilderDockWindow("Inspector", dockRight);
  ImGui::DockBuilderDockWindow("Shader Editor", dockRight);
  ImGui::DockBuilderDockWindow("Documentation", dockRight);
  ImGui::DockBuilderDockWindow("Timeline", dockBottom);
  ImGui::DockBuilderDockWindow("Sound Keys", dockBottom);
  ImGui::DockBuilderDockWindow("Viewport", dockMain);
  ImGui::DockBuilderFinish(dockspaceId);
}

#ifdef __EMSCRIPTEN__
void EditorApp::emscriptenMainLoop(void* arg) {
  static_cast<EditorApp*>(arg)->tickFrame();
}
#endif

int EditorApp::run() {
#ifdef __EMSCRIPTEN__
  emscripten_set_main_loop_arg(&EditorApp::emscriptenMainLoop, this, 0, 1);
  return 0;
#else
  while (!glfwWindowShouldClose(window_)) {
    tickFrame();
  }
  return 0;
#endif
}

void EditorApp::tickFrame() {
  platform::pollPlatformEvents();

  int fbW = 0, fbH = 0;
  glfwGetFramebufferSize(window_, &fbW, &fbH);
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  const bool exportingNow = exportSession_.isActive();
#else
  const bool exportingNow = false;
#endif
#ifndef __EMSCRIPTEN__
  const bool isMinimized = (glfwGetWindowAttrib(window_, GLFW_ICONIFIED) != 0) || fbW <= 0 || fbH <= 0;
  if (isMinimized && !exportingNow) {
    glfwWaitEventsTimeout(0.05);
    handleShortcuts();
    lastWallTimeSec_ = glfwGetTime();
#ifdef IOTA_ENABLE_MCP
    pollMcpLiveBridge();
#endif
    updateDiscordPresence(lastWallTimeSec_, true);
    return;
  }

  if (waylandPacer_.isActive() && waylandPacer_.isWaitingForCompositor() &&
      vsyncMode_ != VSyncMode::Off && !exportingNow) {
    waylandPacer_.waitForFrameOrTimeout(50);
    if (waylandPacer_.isWaitingForCompositor()) {
      lastWallTimeSec_ = glfwGetTime();
#ifdef IOTA_ENABLE_MCP
      pollMcpLiveBridge();
#endif
      updateDiscordPresence(lastWallTimeSec_, true);
      return;
    }
  }
#else
  (void)exportingNow;
#endif

  glfwPollEvents();
  const double frameStartWallSec = glfwGetTime();
  handleShortcuts();

  const double now = frameStartWallSec;
  const float rawDt = static_cast<float>(now - lastWallTimeSec_);
  lastWallTimeSec_ = now;
  lastFrameDtSec_ = std::clamp(rawDt, 0.0005f, 1.0f);
  const float dt = std::clamp(rawDt, 1.0f / 240.0f, 0.1f);
  totalTimeSec_ += dt;
  if (audio_.isPlaying()) {
    playAccumTimeSec_ += dt;
  }

#ifdef IOTA_ENABLE_VIDEO_EXPORT
  // Progress active offline video export in bounded time slices so GPU encoders run fast and UI stays responsive
  if (exportSession_.isActive()) {
    std::string err;
    const double sliceStart = glfwGetTime();
    int stepped = 0;
    while (exportSession_.isActive() && !exportSession_.isDone() && stepped < 12) {
      if (!exportSession_.stepFrame(*device_, renderer_, project_, audio_, &err)) {
        exportSession_.cancel();
        statusBanner_ = "Export error: " + err;
        exportModalError_ = err;
        break;
      }
      ++stepped;
      if (glfwGetTime() - sliceStart >= 0.025) {
        break;
      }
    }
    if (exportSession_.isActive() && exportSession_.isDone()) {
      std::string finErr;
      if (exportSession_.finish(&finErr)) {
        const std::string doneMsg = "Export finished (" + exportSession_.activeEncoderDisplayName() +
                                    "): " + iota::core::pathToUtf8(exportCfg_.outputPath);
        statusBanner_ = doneMsg;
        exportModalSuccess_ = doneMsg;
        exportModalError_.clear();
      } else {
        statusBanner_ = "Export finish error: " + finErr;
        exportModalError_ = finErr;
      }
    }
  } else
#endif
  {
#ifdef IOTA_ENABLE_MCP
    pollMcpLiveBridge();
#endif
    int vpCompIdx = iota::model::resolveMainCompositionIndex(project_);
    if (!project_.compositions.empty()) {
      if (viewportCompLocked_) {
        const int pinnedIdx = iota::model::findCompositionIndexById(project_, viewportCompId_);
        if (pinnedIdx >= 0) {
          vpCompIdx = pinnedIdx;
        } else {
          viewportCompLocked_ = false;
          vpCompIdx = std::clamp(timelineState_.activeCompIdx, 0, static_cast<int>(project_.compositions.size()) - 1);
          viewportCompId_ = project_.compositions[static_cast<size_t>(vpCompIdx)].id;
        }
      } else {
        vpCompIdx = std::clamp(timelineState_.activeCompIdx, 0, static_cast<int>(project_.compositions.size()) - 1);
        viewportCompId_ = project_.compositions[static_cast<size_t>(vpCompIdx)].id;
      }
    }
    const int vpNatW = iota::model::effectiveCompositionWidth(project_, vpCompIdx);
    const int vpNatH = iota::model::effectiveCompositionHeight(project_, vpCompIdx);

    float previewScale = 1.0f;
    if (previewScaleMode_ == PreviewScaleMode::Scale75) {
      previewScale = 0.75f;
    } else if (previewScaleMode_ == PreviewScaleMode::Scale50) {
      previewScale = 0.50f;
    } else if (previewScaleMode_ == PreviewScaleMode::AutoFitViewport &&
               lastViewportAvailW_ > 8.0f && lastViewportAvailH_ > 8.0f) {
      const float fitScale = std::min(lastViewportAvailW_ / static_cast<float>(std::max(1, vpNatW)),
                                      lastViewportAvailH_ / static_cast<float>(std::max(1, vpNatH)));
      previewScale = std::clamp(fitScale, 0.25f, 1.0f);
    }
    lastLiveRenderW_ = std::max(64, (static_cast<int>(std::lround(static_cast<float>(vpNatW) * previewScale)) + 1) & ~1);
    lastLiveRenderH_ = std::max(64, (static_cast<int>(std::lround(static_cast<float>(vpNatH) * previewScale)) + 1) & ~1);

    // Loop playback inside active Work Area (AE B/N region)
    if (audio_.isPlaying() && project_.metadata.workAreaLoop &&
        (project_.metadata.workAreaStartSec >= 0.0 || project_.metadata.workAreaEndSec >= 0.0)) {
      const double waStart = std::max(0.0, project_.metadata.workAreaStartSec);
      const double waEnd = (project_.metadata.workAreaEndSec >= 0.0)
                               ? project_.metadata.workAreaEndSec
                               : audio_.durationSeconds();
      if (waEnd > waStart + 0.05 && audio_.currentTimeSeconds() >= waEnd) {
        audio_.seekSeconds(waStart);
        renderer_.resetSimulation();
      }
    }

    iota::engine::FrameTiming timing;
    timing.dt = dt;
    timing.totalTimeSec = totalTimeSec_;
    timing.playAccumTimeSec = playAccumTimeSec_;
    timing.isExporting = false;
    timing.visOffsetMs = visOffsetMs_;
    timing.fxaaEnabled = fxaaEnabled_;
    timing.fpsStat = ImGui::GetIO().Framerate;
    timing.targetCompositionId = viewportCompId_;
    renderer_.renderFrame(project_, audio_, timing, lastLiveRenderW_, lastLiveRenderH_, {}, &frameStats_);
  }

  if (!isSmokeTest_) {
    const float rawScale = ImGui_ImplGlfw_GetContentScaleForWindow(window_);
    if (rawScale > 0.0f) {
      const float clamped = std::clamp(rawScale, 1.0f, 3.0f);
      if (std::abs(clamped - uiDpiScale_) > 0.05f) {
        applyUiDpiScale(clamped);
      }
    }
  }

  const double uiCpuStartWallSec = glfwGetTime();
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  ImGui::NewFrame();

  const ImGuiID dockId = ImGui::DockSpaceOverViewport(
      0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
  if (!dockLayoutBuilt_ || requestResetDockLayout_) {
    setupDefaultDockLayout(dockId, requestResetDockLayout_);
    requestResetDockLayout_ = false;
  }

  drawMenuBar();
  drawViewportPanel();
  drawAssetBrowserPanel();
  drawInspectorPanel();
  drawShaderEditorPanel();
  drawDocsPanel();
  drawWelcomePanel();
  drawAudioTimelinePanel();
  drawSoundKeysPanel();
  drawProjectManagerModal();
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  drawExportModal();
#endif
  drawUpdateModal();
  drawVizImportNoticeModal();

#ifndef __EMSCRIPTEN__
  {
    const ImGuiIO& io = ImGui::GetIO();
    const bool focused = (glfwGetWindowAttrib(window_, GLFW_FOCUSED) != 0);
    bool hasMouseBtn = false;
    for (int i = 0; i < ImGuiMouseButton_COUNT; ++i) {
      if (io.MouseDown[i]) {
        hasMouseBtn = true;
        break;
      }
    }
    const bool mouseMoved = (std::abs(io.MouseDelta.x) > 1.0f || std::abs(io.MouseDelta.y) > 1.0f);
    const bool wheelMoved = (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f);
    const bool keyOrText = (io.InputQueueCharacters.Size > 0 || io.KeyCtrl || io.KeyAlt || io.KeyShift);
    if (focused && (hasMouseBtn || mouseMoved || wheelMoved || keyOrText || ImGui::IsAnyItemActive())) {
      lastUserActivityWallSec_ = now;
    }
  }
  updateDiscordPresence(now, false);
#endif

  ImGui::Render();
  lastUiCpuMs_ = static_cast<float>(std::max(0.0, (glfwGetTime() - uiCpuStartWallSec) * 1000.0));

  glfwGetFramebufferSize(window_, &fbW, &fbH);
#ifndef __EMSCRIPTEN__
  const bool useWaylandVblank =
      waylandPacer_.isActive() && vsyncMode_ != VSyncMode::Off && !exportingNow;
#else
  const bool useWaylandVblank = false;
#endif
  if (fbW > 0 && fbH > 0) {
    device_->bindRenderTarget({}, fbW, fbH);
    device_->clear(0.05f, 0.055f, 0.07f, 1.0f);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (useWaylandVblank) {
      waylandPacer_.armBeforeSwap();
    }
    glfwSwapBuffers(window_);
  }

#ifndef __EMSCRIPTEN__
  if (useWaylandVblank) {
    waylandPacer_.waitForFrameOrTimeout(50);
  } else if (isWaylandPlatform_ && vsyncMode_ != VSyncMode::Off && !exportingNow) {
    const double targetFrameSec = 1.0 / static_cast<double>(currentMonitorRefreshRateHz());
    for (;;) {
      const double remaining = targetFrameSec - (glfwGetTime() - frameStartWallSec);
      if (remaining <= 0.001) {
        break;
      }
      const double sliceSec = std::min(remaining, 0.008);
      std::this_thread::sleep_for(
          std::chrono::microseconds(static_cast<int64_t>(sliceSec * 1000000.0)));
      glfwPollEvents();
    }
  }
#endif
}

int EditorApp::runSmokeTest() {
  for (int i = 0; i < 5; ++i) {
    iota::engine::FrameTiming timing;
    timing.dt = 1.0f / 60.0f;
    timing.totalTimeSec = static_cast<double>(i + 1) * (1.0 / 60.0);
    timing.playAccumTimeSec = timing.totalTimeSec;
    timing.isExporting = true;
    timing.fxaaEnabled = true;

    const auto rt = renderer_.renderFrame(project_, audio_, timing, 640, 360, {}, &frameStats_);
    if (!rt) {
      std::cerr << "[smoke-test] SceneRenderer returned null target on frame " << i << "\n";
      return 2;
    }
  }

  std::vector<uint8_t> pixels;
  int rw = 0, rh = 0;
  if (!device_->readRenderTargetRgba(renderer_.finalRenderTarget(), rw, rh, pixels, true) ||
      rw != 640 || rh != 360 || pixels.size() != static_cast<size_t>(640 * 360 * 4)) {
    std::cerr << "[smoke-test] Pixel readback mismatch\n";
    return 3;
  }

  // Verify non-empty rendered output
  uint64_t colorSum = 0;
  for (size_t i = 0; i < pixels.size(); i += 4) {
    colorSum += pixels[i] + pixels[i + 1] + pixels[i + 2];
  }
  if (colorSum == 0) {
    std::cerr << "[smoke-test] Rendered output was completely black\n";
    return 4;
  }

  const double uiCpuStartWallSec = glfwGetTime();
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  ImGui::NewFrame();
  const ImGuiID dockId = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
  setupDefaultDockLayout(dockId);
  drawMenuBar();
  drawViewportPanel();
  drawAssetBrowserPanel();
  drawInspectorPanel();
  drawAudioTimelinePanel();
  drawSoundKeysPanel();
  ImGui::Render();
  lastUiCpuMs_ = static_cast<float>(std::max(0.0, (glfwGetTime() - uiCpuStartWallSec) * 1000.0));
  device_->bindRenderTarget({}, 320, 240);
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

  std::cout << "[smoke-test] OK draws=" << frameStats_.drawCalls
            << " comps=" << frameStats_.compositionsRendered
            << " beat=" << frameStats_.beat << "\n";
  return 0;
}

void EditorApp::handleShortcuts() {
  ImGuiIO& io = ImGui::GetIO();
  if (io.WantTextInput || shaderEditor_.isFocused()) return;

  if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S)) {
    saveProjectAsDialog("iota");
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
    saveCurrentProject();
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O)) {
    actionOpenPreset();
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_N)) {
    openProjectManagerModal_ = true;
  } else if (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Y) || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z)))) {
    actionRedo();
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)) {
    actionUndo();
  } else if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_C)) {
    actionPrecomposeSelection();
  } else if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_D)) {
    actionSplitSelectedLayers();
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C)) {
    if (timelineState_.windowFocused && !timelineState_.selectedKeys.empty()) {
      actionCopyTimelineKeyframes();
    } else {
      actionCopySelection();
    }
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_X)) {
    if (timelineState_.windowFocused && !timelineState_.selectedKeys.empty()) {
      actionCopyTimelineKeyframes();
      actionDeleteTimelineKeyframes();
    } else {
      actionCutSelection();
    }
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V)) {
    if (timelineState_.windowFocused && !timelineState_.keyframeClipboard.items.empty()) {
      actionPasteTimelineKeyframes();
    } else {
      actionPasteClipboard();
    }
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D)) {
    actionDuplicateSelection();
  } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A) &&
             (timelineState_.windowFocused || hierarchyState_.windowFocused)) {
    if (selectedCompIdx_ >= 0 && selectedCompIdx_ < static_cast<int>(project_.compositions.size())) {
      const int n = static_cast<int>(project_.compositions[static_cast<size_t>(selectedCompIdx_)].elements.size());
      std::vector<iota::model::ElementRef> allRefs;
      allRefs.reserve(static_cast<size_t>(n));
      for (int ei = 0; ei < n; ++ei) {
        allRefs.push_back({selectedCompIdx_, ei});
      }
      hierarchyState_.setSelection(allRefs, selectedCompIdx_);
      syncSelectionFromHierarchy();
    }
  } else if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
    actionNudgeSelection(+1, true);
  } else if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
    actionNudgeSelection(-1, true);
  } else if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
    actionNudgeSelection(+1, false);
  } else if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
    actionNudgeSelection(-1, false);
  } else if (ImGui::IsKeyPressed(ImGuiKey_Delete) ||
             (timelineState_.windowFocused && !timelineState_.selectedKeys.empty() &&
              ImGui::IsKeyPressed(ImGuiKey_Backspace))) {
    if (timelineState_.windowFocused && !timelineState_.selectedKeys.empty()) {
      actionDeleteTimelineKeyframes();
    } else {
      actionDeleteSelection();
    }
  } else if (ImGui::IsKeyPressed(ImGuiKey_F1)) {
    showDocsPanel_ = !showDocsPanel_;
    if (showDocsPanel_) {
      docsPanelState_.focusRequested = true;
    }
  } else if (ImGui::IsKeyPressed(ImGuiKey_F2)) {
    if (timelineState_.windowFocused &&
        timelineState_.activeCompIdx == selectedCompIdx_ &&
        selectedElemIdx_ >= 0 &&
        selectedCompIdx_ >= 0 &&
        selectedCompIdx_ < static_cast<int>(project_.compositions.size()) &&
        selectedElemIdx_ < static_cast<int>(project_.compositions[static_cast<size_t>(selectedCompIdx_)].elements.size())) {
      timelineState_.renamingLayer = true;
      timelineState_.renameElemIdx = selectedElemIdx_;
      timelineState_.renameFocusPending = true;
      std::snprintf(timelineState_.renameBuf, sizeof(timelineState_.renameBuf), "%s",
                    project_.compositions[static_cast<size_t>(selectedCompIdx_)]
                        .elements[static_cast<size_t>(selectedElemIdx_)]
                        .displayName.c_str());
    } else {
      hierarchyState_.beginRenameCurrent(project_);
    }
  } else if (ImGui::IsKeyPressed(ImGuiKey_F3)) {
    perfOverlay_.cycleMode();
  } else if (ImGui::IsKeyPressed(ImGuiKey_F4)) {
    timelineState_.showModesColumn = !timelineState_.showModesColumn;
    statusBanner_ = timelineState_.showModesColumn ? "Timeline: Blend Modes" : "Timeline: Layer Switches";
  } else if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_K)) {
    if (!timelineState_.selectedKeys.empty()) {
      timelineState_.graphEditor.openVelocityModal = true;
    }
  } else if (ImGui::IsKeyPressed(ImGuiKey_F9)) {
    if (io.KeyCtrl && io.KeyShift) {
      actionApplyEasyEase(iota::model::KeyframeEasing::EaseOut);
    } else if (io.KeyShift) {
      actionApplyEasyEase(iota::model::KeyframeEasing::EaseIn);
    } else if (!io.KeyCtrl && !io.KeyAlt) {
      actionApplyEasyEase(iota::model::KeyframeEasing::EaseInOut);
    }
  } else if (ImGui::IsKeyPressed(ImGuiKey_Space)) {
    if (audio_.isPlaying()) audio_.pause();
    else audio_.play();
  } else if (!io.KeyCtrl && !io.KeySuper) {
    const int step = io.KeyShift ? 10 : 1;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_PageUp)) {
      actionStepFrames(-step);
    } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_PageDown)) {
      actionStepFrames(+step);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_J)) {
      actionJumpToAdjacentKeyframe(false);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_K)) {
      actionJumpToAdjacentKeyframe(true);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_P)) {
      actionRevealLayerProperty("position", io.KeyShift);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_S)) {
      actionRevealLayerProperty("scale", io.KeyShift);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_R)) {
      actionRevealLayerProperty("rotation", io.KeyShift);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_T)) {
      actionRevealLayerProperty("opacity", io.KeyShift);
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_U)) {
      actionToggleRevealAnimated();
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_B)) {
      const double nowSec = std::max(0.0, audio_.currentTimeSeconds());
      const double dur = std::max(10.0, audio_.durationSeconds());
      const double curEnd = (project_.metadata.workAreaEndSec >= 0.0) ? project_.metadata.workAreaEndSec : dur;
      project_.metadata.workAreaStartSec = std::clamp(nowSec, 0.0, std::max(0.0, curEnd - 0.1));
      if (project_.metadata.workAreaEndSec < 0.0) project_.metadata.workAreaEndSec = dur;
      pushUndoState("Set Work Area Start");
      statusBanner_ = "Work Area Start set";
    } else if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_N)) {
      const double nowSec = std::max(0.1, audio_.currentTimeSeconds());
      const double curStart = (project_.metadata.workAreaStartSec >= 0.0) ? project_.metadata.workAreaStartSec : 0.0;
      if (project_.metadata.workAreaStartSec < 0.0) project_.metadata.workAreaStartSec = 0.0;
      project_.metadata.workAreaEndSec = std::max(curStart + 0.1, nowSec);
      pushUndoState("Set Work Area End");
      statusBanner_ = "Work Area End set";
    } else if (!io.KeyAlt && (ImGui::IsKeyPressed(ImGuiKey_M) || ImGui::IsKeyPressed(ImGuiKey_KeypadMultiply))) {
      iota::model::TimelineMarker mk;
      mk.timeSec = std::max(0.0, audio_.currentTimeSeconds());
      mk.label = "Marker " + std::to_string(project_.metadata.markers.size() + 1);
      project_.metadata.markers.push_back(std::move(mk));
      std::sort(project_.metadata.markers.begin(), project_.metadata.markers.end(),
                [](const auto& a, const auto& b) { return a.timeSec < b.timeSec; });
      pushUndoState("Add Timeline Marker");
      statusBanner_ = "Added Timeline Marker";
    } else if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) {
      actionTrimOrAlignLayer(false, !io.KeyAlt);
    } else if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) {
      actionTrimOrAlignLayer(true, !io.KeyAlt);
    }
  }
}

void EditorApp::syncSelectionFromHierarchy() {
  hierarchyState_.clampToProject(project_);
  selectedCompIdx_ = hierarchyState_.primaryCompIdx;
  selectedElemIdx_ = hierarchyState_.primaryElemIdx;
}

void EditorApp::setSingleSelection(int compIdx, int elemIdx) {
  if (elemIdx >= 0) {
    hierarchyState_.selectSingleElement(compIdx, elemIdx);
  } else {
    hierarchyState_.selectComposition(compIdx);
  }
  syncSelectionFromHierarchy();
}

void EditorApp::clampSelectionToProject() {
  syncSelectionFromHierarchy();
}

bool EditorApp::hasHierarchyClipboard(bool forceRefresh) const {
  if (hierarchyClipboard_.kind != iota::model::HierarchyClipboard::Kind::Empty) {
    return true;
  }
  if (!imguiInitialized_) {
    return false;
  }
  const double now = ImGui::GetTime();
  if (forceRefresh || (now - lastClipboardProbeTime_) >= 0.75 || now < lastClipboardProbeTime_) {
    lastClipboardProbeTime_ = now;
    cachedSystemClipboardValid_ = false;
    if (const char* txt = ImGui::GetClipboardText(); txt != nullptr && *txt != '\0') {
      cachedSystemClipboardValid_ = iota::preset_io::parseHierarchyClipboardFromJson(txt).has_value();
    }
  }
  return cachedSystemClipboardValid_;
}

void EditorApp::actionUndo() {
  if (const auto* snap = undoStack_.undo()) {
    const bool assetsChanged = !iota::model::localAssetsEqual(project_.localAssets, snap->localAssets);
    project_ = *snap;
    if (assetsChanged) {
      renderer_.invalidateLocalAssets();
    }
    clampSelectionToProject();
    projectDirty_ = true;
    updateWindowTitle();
    statusBanner_ = "Undo";
  }
}

void EditorApp::actionRedo() {
  if (const auto* snap = undoStack_.redo()) {
    const bool assetsChanged = !iota::model::localAssetsEqual(project_.localAssets, snap->localAssets);
    project_ = *snap;
    if (assetsChanged) {
      renderer_.invalidateLocalAssets();
    }
    clampSelectionToProject();
    projectDirty_ = true;
    updateWindowTitle();
    statusBanner_ = "Redo";
  }
}

void EditorApp::actionCopySelection() {
  iota::model::HierarchyClipboard clip;
  std::string banner;
  if (!hierarchyState_.selectedElements.empty()) {
    clip = iota::model::copyElements(project_, hierarchyState_.selectedElements);
    if (clip.kind != iota::model::HierarchyClipboard::Kind::Empty) {
      banner = "Copied " + std::to_string(clip.elements.size()) + " layer(s)";
    }
  } else if (selectedCompIdx_ >= 0 && selectedCompIdx_ < static_cast<int>(project_.compositions.size())) {
    clip = iota::model::copyComposition(project_, selectedCompIdx_);
    if (clip.kind != iota::model::HierarchyClipboard::Kind::Empty) {
      banner = "Copied Composition " + std::to_string(selectedCompIdx_);
    }
  }
  if (clip.kind == iota::model::HierarchyClipboard::Kind::Empty) return;

  hierarchyClipboard_ = std::move(clip);
  lastClipboardProbeTime_ = -10.0;
  if (imguiInitialized_) {
    const std::string jsonTxt = iota::preset_io::serializeHierarchyClipboardToJson(hierarchyClipboard_);
    if (!jsonTxt.empty()) ImGui::SetClipboardText(jsonTxt.c_str());
  }
  statusBanner_ = std::move(banner);
}

void EditorApp::actionCutSelection() {
  if (hierarchyState_.selectedElements.empty()) return;
  std::optional<iota::model::ElementRef> fallbackSel;
  auto clip = iota::model::cutElements(project_, hierarchyState_.selectedElements, &fallbackSel);
  if (clip.kind != iota::model::HierarchyClipboard::Kind::Empty) {
    const size_t nCut = clip.elements.size();
    hierarchyClipboard_ = std::move(clip);
    lastClipboardProbeTime_ = -10.0;
    if (imguiInitialized_) {
      const std::string jsonTxt = iota::preset_io::serializeHierarchyClipboardToJson(hierarchyClipboard_);
      if (!jsonTxt.empty()) ImGui::SetClipboardText(jsonTxt.c_str());
    }
    if (fallbackSel.has_value()) {
      setSingleSelection(fallbackSel->compIdx, fallbackSel->elemIdx);
    } else {
      clampSelectionToProject();
    }
    pushUndoState(nCut == 1 ? "Cut Layer" : "Cut Layers");
    statusBanner_ = "Cut " + std::to_string(nCut) + " layer(s)";
  }
}

void EditorApp::actionPasteClipboard() {
  iota::model::HierarchyClipboard effective = hierarchyClipboard_;
  if (imguiInitialized_) {
    if (const char* txt = ImGui::GetClipboardText(); txt != nullptr && *txt != '\0') {
      if (auto parsed = iota::preset_io::parseHierarchyClipboardFromJson(txt)) {
        effective = std::move(*parsed);
      }
    }
  }
  if (effective.kind == iota::model::HierarchyClipboard::Kind::Empty || project_.compositions.empty()) {
    return;
  }

  const int dstComp = std::clamp(selectedCompIdx_, 0, static_cast<int>(project_.compositions.size()) - 1);
  int insertAt = -1;
  if (effective.kind == iota::model::HierarchyClipboard::Kind::Elements && selectedElemIdx_ >= 0) {
    insertAt = selectedElemIdx_ + 1;
  }
  const auto pasted = iota::model::pasteClipboard(project_, effective, dstComp, insertAt, false);
  if (!pasted.empty()) {
    if (effective.kind == iota::model::HierarchyClipboard::Kind::Composition) {
      setSingleSelection(pasted.front().compIdx, -1);
      pushUndoState("Paste Composition");
      statusBanner_ = "Pasted Composition " + std::to_string(pasted.front().compIdx);
    } else {
      hierarchyState_.setSelection(pasted, dstComp);
      syncSelectionFromHierarchy();
      pushUndoState(pasted.size() == 1 ? "Paste Layer" : "Paste Layers");
      statusBanner_ = "Pasted " + std::to_string(pasted.size()) + " layer(s)";
    }
  }
}

void EditorApp::actionDuplicateSelection() {
  if (!hierarchyState_.selectedElements.empty()) {
    const auto dups = iota::model::duplicateElements(project_, hierarchyState_.selectedElements);
    if (!dups.empty()) {
      hierarchyState_.setSelection(dups, selectedCompIdx_);
      syncSelectionFromHierarchy();
      pushUndoState(dups.size() == 1 ? "Duplicate Layer" : "Duplicate Layers");
      statusBanner_ = "Duplicated " + std::to_string(dups.size()) + " layer(s)";
    }
  } else if (selectedCompIdx_ >= 0 && selectedCompIdx_ < static_cast<int>(project_.compositions.size())) {
    const int newCompIdx = iota::model::duplicateComposition(project_, selectedCompIdx_);
    if (newCompIdx >= 0) {
      setSingleSelection(newCompIdx, -1);
      pushUndoState("Duplicate Composition");
      statusBanner_ = "Duplicated Composition [" + std::to_string(newCompIdx) + "]";
    }
  }
}

void EditorApp::actionDeleteSelection() {
  if (!hierarchyState_.selectedElements.empty()) {
    const size_t nDel = hierarchyState_.selectedElements.size();
    if (const auto fallback = iota::model::deleteElements(project_, hierarchyState_.selectedElements)) {
      setSingleSelection(fallback->compIdx, fallback->elemIdx);
      pushUndoState(nDel == 1 ? "Delete Layer" : "Delete Layers");
      statusBanner_ = "Deleted " + std::to_string(nDel) + " layer(s)";
    }
  } else if (selectedCompIdx_ > 0 && selectedCompIdx_ < static_cast<int>(project_.compositions.size())) {
    const int deletedIdx = selectedCompIdx_;
    if (iota::model::deleteComposition(project_, deletedIdx)) {
      setSingleSelection(std::max(0, deletedIdx - 1), -1);
      pushUndoState("Delete Composition");
      statusBanner_ = "Deleted Composition " + std::to_string(deletedIdx);
    }
  }
}

void EditorApp::actionPrecomposeSelection() {
  int srcComp = -1;
  if (!hierarchyState_.allSelectedInSameComp(&srcComp) || hierarchyState_.selectedElements.empty()) {
    return;
  }
  std::vector<int> indices;
  indices.reserve(hierarchyState_.selectedElements.size());
  for (const auto& r : hierarchyState_.selectedElements) {
    indices.push_back(r.elemIdx);
  }
  const auto res = iota::model::precomposeElements(project_, srcComp, indices);
  if (res.newCompIdx >= 0 && res.hostLayerRef.elemIdx >= 0) {
    setSingleSelection(res.hostLayerRef.compIdx, res.hostLayerRef.elemIdx);
    pushUndoState("Pre-Compose Layers");
    statusBanner_ = "Pre-composed into Composition " + std::to_string(res.newCompIdx);
  }
}

void EditorApp::actionNudgeSelection(int delta, bool toBoundary) {
  if (hierarchyState_.selectedElements.empty()) return;
  const auto moved = toBoundary
                         ? iota::model::moveElementsToBoundary(project_, hierarchyState_.selectedElements, delta < 0)
                         : iota::model::nudgeElements(project_, hierarchyState_.selectedElements, delta);
  if (!moved.empty() && moved != hierarchyState_.selectedElements) {
    hierarchyState_.setSelection(moved, selectedCompIdx_);
    syncSelectionFromHierarchy();
    pushUndoState(toBoundary ? (delta > 0 ? "Move Layer to Top" : "Move Layer to Bottom")
                             : (delta > 0 ? "Move Layer Up" : "Move Layer Down"));
  }
}

void EditorApp::actionSplitSelectedLayers() {
  if (project_.compositions.empty()) return;
  const int ci = std::clamp(timelineState_.activeCompIdx, 0,
                            static_cast<int>(project_.compositions.size()) - 1);
  const double compStartSec = std::max(
      0.0, static_cast<double>(project_.compositions[static_cast<size_t>(ci)].props.getFloat("startOffsetSec", 0.0f)));
  const double compLocalPosSec = std::max(0.0, audio_.currentTimeSeconds() - compStartSec);

  std::vector<iota::model::ElementRef> sources = hierarchyState_.selectedElements;
  if (sources.empty() && selectedElemIdx_ >= 0) {
    sources.push_back({selectedCompIdx_, selectedElemIdx_});
  }
  const auto created = iota::model::splitElementsAtTime(project_, sources, compLocalPosSec);
  if (!created.empty()) {
    hierarchyState_.setSelection(created, created.front().compIdx);
    syncSelectionFromHierarchy();
    pushUndoState(created.size() == 1 ? "Split Layer" : "Split Layers");
    statusBanner_ = "Split " + std::to_string(created.size()) + " layer(s)";
  } else {
    statusBanner_ = "Move playhead inside a trimmable layer to split";
  }
}

void EditorApp::actionCopyTimelineKeyframes() {
  if (timelineState_.selectedKeys.empty()) return;
  double minT = 1e12;
  std::vector<TimelinePanelState::CopiedKeyframeItem> items;
  for (const auto& s : timelineState_.selectedKeys) {
    if (s.trackIdx < 0 || s.trackIdx >= static_cast<int>(project_.desktopTracks.size())) continue;
    const auto& tr = project_.desktopTracks[static_cast<size_t>(s.trackIdx)];
    if (s.keyIdx < 0 || s.keyIdx >= static_cast<int>(tr.keyframes.size())) continue;
    const auto& kf = tr.keyframes[static_cast<size_t>(s.keyIdx)];
    minT = std::min(minT, kf.timeSec);
    items.push_back({tr.propertyPath, tr.valueType, kf.timeSec, kf});
  }
  if (items.empty()) return;
  for (auto& item : items) {
    item.relTimeSec = std::max(0.0, item.relTimeSec - minT);
  }
  std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
    return a.relTimeSec < b.relTimeSec;
  });
  timelineState_.keyframeClipboard.items = std::move(items);
  statusBanner_ = "Copied " + std::to_string(timelineState_.keyframeClipboard.items.size()) + " keyframe(s)";
}

void EditorApp::actionPasteTimelineKeyframes() {
  if (timelineState_.keyframeClipboard.items.empty() || project_.compositions.empty()) return;
  const int dstCompIdx = std::clamp(timelineState_.activeCompIdx, 0,
                                    static_cast<int>(project_.compositions.size()) - 1);
  const auto& comp = project_.compositions[static_cast<size_t>(dstCompIdx)];
  const int dstElemIdx = (selectedCompIdx_ == dstCompIdx && selectedElemIdx_ >= 0 &&
                          selectedElemIdx_ < static_cast<int>(comp.elements.size()))
                             ? selectedElemIdx_
                             : -1;
  const double compStartSec = std::max(
      0.0, static_cast<double>(comp.props.getFloat("startOffsetSec", 0.0f)));
  const double playLocal = std::max(0.0, audio_.currentTimeSeconds() - compStartSec);
  const double tol = iota::model::keyframeTimeToleranceForFps(static_cast<double>(currentTargetFps()));

  struct PastedRef {
    std::string propPath;
    double timeSec = 0.0;
  };
  std::vector<PastedRef> pastedRefs;
  pastedRefs.reserve(timelineState_.keyframeClipboard.items.size());

  for (const auto& item : timelineState_.keyframeClipboard.items) {
    iota::model::Keyframe kf = item.keyframe;
    kf.timeSec = std::max(0.0, playLocal + item.relTimeSec);
    if (auto* existingTr = iota::model::findKeyframeTrackMut(
            project_.desktopTracks, dstCompIdx, dstElemIdx, item.propertyPath)) {
      const int hit = iota::model::findKeyframeIndexAtTime(*existingTr, kf.timeSec, tol);
      if (hit >= 0) {
        kf.timeSec = existingTr->keyframes[static_cast<size_t>(hit)].timeSec;
        existingTr->keyframes[static_cast<size_t>(hit)] = kf;
      } else {
        iota::model::upsertKeyframe(
            project_.desktopTracks, dstCompIdx, dstElemIdx, item.propertyPath, item.valueType, kf);
      }
    } else {
      iota::model::upsertKeyframe(
          project_.desktopTracks, dstCompIdx, dstElemIdx, item.propertyPath, item.valueType, kf);
    }
    pastedRefs.push_back({item.propertyPath, kf.timeSec});
  }

  auto& rev = timelineState_.layerReveal[makeTimelineOwnerKey(dstCompIdx, dstElemIdx)];
  rev.expanded = true;

  timelineState_.selectedKeys.clear();
  for (const auto& pr : pastedRefs) {
    if (const auto* tr = iota::model::findKeyframeTrack(
            project_.desktopTracks, dstCompIdx, dstElemIdx, pr.propPath)) {
      const int ti = static_cast<int>(tr - project_.desktopTracks.data());
      const int ki = iota::model::findKeyframeIndexAtTime(*tr, pr.timeSec, 1e-4);
      if (ki >= 0 && !timelineState_.isKeySelected(ti, ki)) {
        timelineState_.selectedKeys.push_back({ti, ki});
      }
    }
  }
  timelineState_.syncPrimaryKeyFromSelection();
  pushUndoState("Paste Keyframes");
  statusBanner_ = "Pasted " + std::to_string(pastedRefs.size()) + " keyframe(s)";
}

void EditorApp::actionDeleteTimelineKeyframes() {
  if (timelineState_.selectedKeys.empty()) return;
  std::map<int, std::vector<int>> byTrackDesc;
  for (const auto& s : timelineState_.selectedKeys) {
    if (s.trackIdx >= 0 && s.trackIdx < static_cast<int>(project_.desktopTracks.size())) {
      byTrackDesc[s.trackIdx].push_back(s.keyIdx);
    }
  }
  size_t deletedCount = 0;
  for (auto& [ti, kis] : byTrackDesc) {
    auto& kfs = project_.desktopTracks[static_cast<size_t>(ti)].keyframes;
    std::sort(kis.rbegin(), kis.rend());
    kis.erase(std::unique(kis.begin(), kis.end()), kis.end());
    for (int ki : kis) {
      if (ki >= 0 && ki < static_cast<int>(kfs.size())) {
        kfs.erase(kfs.begin() + ki);
        ++deletedCount;
      }
    }
  }
  project_.desktopTracks.erase(
      std::remove_if(project_.desktopTracks.begin(), project_.desktopTracks.end(),
                     [](const iota::model::KeyframeTrack& tr) { return tr.keyframes.empty(); }),
      project_.desktopTracks.end());
  timelineState_.clearKeySelection();
  if (deletedCount > 0) {
    pushUndoState(deletedCount == 1 ? "Delete Keyframe" : "Delete Keyframes");
    statusBanner_ = "Deleted " + std::to_string(deletedCount) + " keyframe(s)";
  }
}

void EditorApp::actionApplyEasyEase(iota::model::KeyframeEasing easing) {
  if (timelineState_.selectedKeys.empty()) return;
  bool changed = false;
  for (const auto& s : timelineState_.selectedKeys) {
    if (s.trackIdx < 0 || s.trackIdx >= static_cast<int>(project_.desktopTracks.size())) continue;
    auto& tr = project_.desktopTracks[static_cast<size_t>(s.trackIdx)];
    if (s.keyIdx < 0 || s.keyIdx >= static_cast<int>(tr.keyframes.size())) continue;
    iota::model::applyKeyframeEasingPreset(tr, s.keyIdx, easing);
    changed = true;
  }
  if (changed) {
    if (timelineState_.graphEditor.autoFitY) {
      timelineState_.graphEditor.fitYRequested = true;
    }
    pushUndoState("Set Easy Ease");
    statusBanner_ = std::string("Keyframe Easing: ") + std::string(iota::model::keyframeEasingToString(easing));
  }
}

void EditorApp::actionJumpToAdjacentKeyframe(bool next) {
  if (project_.compositions.empty()) return;
  const int ci = std::clamp(timelineState_.activeCompIdx, 0,
                            static_cast<int>(project_.compositions.size()) - 1);
  const auto& comp = project_.compositions[static_cast<size_t>(ci)];
  const double compStartSec = std::max(
      0.0, static_cast<double>(comp.props.getFloat("startOffsetSec", 0.0f)));
  const double playLocal = std::max(0.0, audio_.currentTimeSeconds() - compStartSec);
  const double eps = iota::model::keyframeTimeToleranceForFps(static_cast<double>(currentTargetFps())) * 0.5;

  int filterElem = (selectedCompIdx_ == ci && selectedElemIdx_ >= 0) ? selectedElemIdx_ : -2;
  auto found = next
                   ? iota::model::findNextKeyframeTime(project_.desktopTracks, ci, filterElem, {}, playLocal, eps)
                   : iota::model::findPrevKeyframeTime(project_.desktopTracks, ci, filterElem, {}, playLocal, eps);
  if (!found.has_value() && filterElem != -2) {
    found = next
                ? iota::model::findNextKeyframeTime(project_.desktopTracks, ci, -2, {}, playLocal, eps)
                : iota::model::findPrevKeyframeTime(project_.desktopTracks, ci, -2, {}, playLocal, eps);
  }
  if (found.has_value()) {
    const double gTarget = std::max(0.0, *found + compStartSec);
    audio_.seekSeconds(gTarget);
    playAccumTimeSec_ = gTarget;
    renderer_.resetSimulation();
  }
}

void EditorApp::actionStepFrames(int deltaFrames) {
  const int fps = std::max(1, currentTargetFps());
  const double dur = audio_.durationSeconds();
  double target = std::max(0.0, audio_.currentTimeSeconds() + static_cast<double>(deltaFrames) / static_cast<double>(fps));
  if (dur > 0.0) {
    target = std::min(target, dur);
  }
  audio_.seekSeconds(target);
  playAccumTimeSec_ = target;
  renderer_.resetSimulation();
}

void EditorApp::actionRevealLayerProperty(std::string_view propName, bool additive) {
  if (project_.compositions.empty()) return;
  const int ci = std::clamp(timelineState_.activeCompIdx, 0,
                            static_cast<int>(project_.compositions.size()) - 1);
  std::vector<int> targets;
  for (const auto& r : hierarchyState_.selectedElements) {
    if (r.compIdx == ci && r.elemIdx >= 0) targets.push_back(r.elemIdx);
  }
  if (targets.empty() && selectedCompIdx_ == ci && selectedElemIdx_ >= 0) {
    targets.push_back(selectedElemIdx_);
  }
  for (int ei : targets) {
    const uint64_t oKey = makeTimelineOwnerKey(ci, ei);
    auto& rev = timelineState_.layerReveal[oKey];
    const bool alreadySingleTarget =
        (!additive && rev.expanded && !rev.onlyAnimated && !rev.showTransform &&
         rev.pinnedProps.size() == 1 && rev.pinnedProps.count(std::string(propName)) > 0);
    if (alreadySingleTarget) {
      rev.expanded = false;
      rev.pinnedProps.clear();
    } else {
      rev.expanded = true;
      rev.onlyAnimated = false;
      rev.showTransform = false;
      if (!additive) rev.pinnedProps.clear();
      rev.pinnedProps.insert(std::string(propName));
    }
  }
}

void EditorApp::actionToggleRevealAnimated() {
  if (project_.compositions.empty()) return;
  const int ci = std::clamp(timelineState_.activeCompIdx, 0,
                            static_cast<int>(project_.compositions.size()) - 1);
  const int nElems = static_cast<int>(project_.compositions[static_cast<size_t>(ci)].elements.size());
  std::vector<int> targets;
  for (const auto& r : hierarchyState_.selectedElements) {
    if (r.compIdx == ci && r.elemIdx >= 0 && r.elemIdx < nElems) targets.push_back(r.elemIdx);
  }
  if (targets.empty()) {
    for (int ei = 0; ei < nElems; ++ei) targets.push_back(ei);
  }

  bool anyOpenAnim = false;
  for (int ei : targets) {
    const auto it = timelineState_.layerReveal.find(makeTimelineOwnerKey(ci, ei));
    if (it != timelineState_.layerReveal.end() && it->second.expanded && it->second.onlyAnimated) {
      anyOpenAnim = true;
      break;
    }
  }

  for (int ei : targets) {
    bool hasTracks = false;
    for (const auto& tr : project_.desktopTracks) {
      if (tr.compositionIndex == ci && tr.elementIndex == ei && !tr.keyframes.empty()) {
        hasTracks = true;
        break;
      }
    }
    auto& rev = timelineState_.layerReveal[makeTimelineOwnerKey(ci, ei)];
    if (anyOpenAnim) {
      rev.expanded = false;
    } else if (hasTracks) {
      rev.expanded = true;
      rev.onlyAnimated = true;
    }
  }
}

void EditorApp::actionTrimOrAlignLayer(bool isOut, bool alignInsteadOfTrim) {
  if (project_.compositions.empty()) return;
  const int ci = std::clamp(timelineState_.activeCompIdx, 0,
                            static_cast<int>(project_.compositions.size()) - 1);
  auto& comp = project_.compositions[static_cast<size_t>(ci)];
  const int nElems = static_cast<int>(comp.elements.size());
  const double compStartSec = std::max(0.0, static_cast<double>(comp.props.getFloat("startOffsetSec", 0.0f)));
  const double playLocal = std::max(0.0, audio_.currentTimeSeconds() - compStartSec);
  const float playF = static_cast<float>(playLocal);

  std::vector<int> targets;
  for (const auto& r : hierarchyState_.selectedElements) {
    if (r.compIdx == ci && r.elemIdx >= 0 && r.elemIdx < nElems) targets.push_back(r.elemIdx);
  }
  if (targets.empty() && selectedCompIdx_ == ci && selectedElemIdx_ >= 0 && selectedElemIdx_ < nElems) {
    targets.push_back(selectedElemIdx_);
  }

  bool changed = false;
  for (int ei : targets) {
    auto& el = comp.elements[static_cast<size_t>(ei)];
    if (!iota::model::elementSupportsTimelineTrim(el.type)) continue;
    const float curIn = std::max(0.0f, el.props.getFloat("inPointSec", 0.0f));
    const float curOut = el.props.getFloat("outPointSec", -1.0f);
    if (!alignInsteadOfTrim) {
      if (!isOut) {
        const float newIn = (curOut >= 0.0f) ? std::min(playF, std::max(0.0f, curOut - 0.05f)) : playF;
        el.props.setFloat("inPointSec", newIn, 0.0f, 3600.0f, "9_timeline");
        changed = true;
      } else {
        const float newOut = std::max(curIn + 0.05f, playF);
        el.props.setFloat("outPointSec", newOut, -1.0f, 3600.0f, "9_timeline");
        changed = true;
      }
    } else {
      if (!isOut) {
        const double shift = playLocal - static_cast<double>(curIn);
        el.props.setFloat("inPointSec", playF, 0.0f, 3600.0f, "9_timeline");
        if (curOut >= 0.0f) {
          el.props.setFloat("outPointSec", std::max(playF + 0.05f, curOut + static_cast<float>(shift)),
                            -1.0f, 3600.0f, "9_timeline");
        }
        iota::model::shiftLayerKeyframes(project_.desktopTracks, ci, ei, shift);
        changed = true;
      } else if (curOut >= 0.0f) {
        const double shift = playLocal - static_cast<double>(curOut);
        const float nextIn = std::max(0.0f, curIn + static_cast<float>(shift));
        el.props.setFloat("inPointSec", nextIn, 0.0f, 3600.0f, "9_timeline");
        el.props.setFloat("outPointSec", std::max(nextIn + 0.05f, playF), -1.0f, 3600.0f, "9_timeline");
        iota::model::shiftLayerKeyframes(project_.desktopTracks, ci, ei, shift);
        changed = true;
      }
    }
  }
  if (changed) {
    pushUndoState(alignInsteadOfTrim ? (isOut ? "Align Layer Out-Point" : "Align Layer In-Point")
                                     : (isOut ? "Trim Layer Out-Point" : "Trim Layer In-Point"));
  }
}

void EditorApp::pushUndoState(std::string label) {
  undoStack_.pushSnapshot(std::move(label), project_);
  projectDirty_ = true;
  updateWindowTitle();
}

void EditorApp::drawMenuBar() {
  if (!ImGui::BeginMainMenuBar()) return;

  if (ImGui::BeginMenu("File")) {
    if (ImGui::MenuItem("Project Manager...\tCtrl+N")) {
      openProjectManagerModal_ = true;
    }
    if (ImGui::MenuItem("Community Templates...")) {
      projectManagerState_.focusCommunityTab = true;
      openProjectManagerModal_ = true;
    }
    if (ImGui::BeginMenu("Templates")) {
      for (const auto& tpl : bundledTemplates_) {
        if (ImGui::MenuItem(tpl.title.c_str())) {
          openBundledTemplate(tpl, tpl.title, tpl.defaultWidth, tpl.defaultHeight, tpl.defaultFps, "", false);
        }
        if (!tpl.description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip("%s", tpl.description.c_str());
        }
      }
      if (!bundledTemplates_.empty()) {
        ImGui::Separator();
      }
      for (const auto& st : iota::preset_io::projectTemplates()) {
        if (ImGui::MenuItem(st.title)) {
          applyCreatedTemplateProject(
              iota::preset_io::createProjectFromTemplate(st.kind, st.title, previewWidth_, previewHeight_, currentTargetFps()),
              false);
        }
        if (st.description && *st.description && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip("%s", st.description);
        }
      }
      ImGui::EndMenu();
    }
    if (ImGui::MenuItem("New Starter Project")) {
      project_ = iota::model::createStarterProject();
      currentProjectPath_.clear();
      renderer_.setProjectBasePath({});
      projectDirty_ = false;
      applyProjectMetadata(project_.metadata);
      setSingleSelection(0, 4);
      renderer_.invalidateLocalAssets();
      renderer_.resetSimulation();
      undoStack_.clear(project_);
      updateWindowTitle();
      statusBanner_ = "Created starter project";
    }
    if (ImGui::MenuItem("Open Project / Preset...\tCtrl+O")) {
      actionOpenPreset();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Save Project\tCtrl+S")) {
      saveCurrentProject();
    }
    if (ImGui::MenuItem("Save Project As (.iota)...\tCtrl+Shift+S")) {
      saveProjectAsDialog("iota");
    }
    if (ImGui::MenuItem("Export Preset (.viz)...")) {
      saveProjectAsDialog("viz");
    }
    if (ImGui::MenuItem("Export Scene JSON (.json)...")) {
      saveProjectAsDialog("json");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Open Audio Track...")) {
      actionOpenAudio();
    }
    if (ImGui::MenuItem("Load 110 Hz Synth Bass Test Tone")) {
      actionLoadBuiltinTestTone(110.0f);
    }
    ImGui::Separator();
#ifdef IOTA_ENABLE_VIDEO_EXPORT
    if (ImGui::MenuItem("Export Video (MP4)...")) {
      openExportModal_ = true;
    }
#else
    ImGui::BeginDisabled();
    ImGui::MenuItem("Export Video (MP4)...");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Offline MP4 export is available in the desktop app. Download your .iota project to render on desktop.");
    }
#endif
#ifndef __EMSCRIPTEN__
    ImGui::Separator();
    if (ImGui::MenuItem("Exit")) {
      glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
#endif
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Edit")) {
    const std::string undoLabel = undoStack_.canUndo()
                                      ? ("Undo " + undoStack_.undoDescription() + "\tCtrl+Z")
                                      : "Undo\tCtrl+Z";
    const std::string redoLabel = undoStack_.canRedo()
                                      ? ("Redo " + undoStack_.redoDescription() + "\tCtrl+Y")
                                      : "Redo\tCtrl+Y";
    if (ImGui::MenuItem(undoLabel.c_str(), nullptr, false, undoStack_.canUndo())) {
      actionUndo();
    }
    if (ImGui::MenuItem(redoLabel.c_str(), nullptr, false, undoStack_.canRedo())) {
      actionRedo();
    }
    ImGui::Separator();
    const bool hasElemSel = !hierarchyState_.selectedElements.empty();
    const bool hasCompSel =
        (selectedCompIdx_ >= 0 && selectedCompIdx_ < static_cast<int>(project_.compositions.size()));
    const bool canDeleteSel = hasElemSel || selectedCompIdx_ > 0;
    const bool canPrecomp = hierarchyState_.allSelectedInSameComp();
    if (ImGui::MenuItem("Cut\tCtrl+X", nullptr, false, hasElemSel)) {
      actionCutSelection();
    }
    if (ImGui::MenuItem("Copy\tCtrl+C", nullptr, false, hasElemSel || hasCompSel)) {
      actionCopySelection();
    }
    if (ImGui::MenuItem("Paste\tCtrl+V", nullptr, false, hasHierarchyClipboard(true))) {
      actionPasteClipboard();
    }
    if (ImGui::MenuItem("Duplicate\tCtrl+D", nullptr, false, hasElemSel || hasCompSel)) {
      actionDuplicateSelection();
    }
    if (ImGui::MenuItem("Delete\tDel", nullptr, false, canDeleteSel)) {
      actionDeleteSelection();
    }
    if (ImGui::MenuItem("Pre-Compose Selected", nullptr, false, canPrecomp)) {
      actionPrecomposeSelection();
    }
    ImGui::Separator();
    ImGui::MenuItem("Show Advanced Hidden Properties", nullptr, &showHiddenProps_);
    ImGui::MenuItem("Show Raw Property Keys", nullptr, &showRawPropertyKeys_);
    ImGui::MenuItem("Precise Numeric Inputs", nullptr, &preciseNumericInputs_);
#ifndef __EMSCRIPTEN__
    ImGui::Separator();
    if (ImGui::BeginMenu("Discord Rich Presence")) {
      const bool sdkAvailable = discordPresence_.isSdkAvailable();
      bool rpcEnabled = projectLibrary_.discordRichPresenceEnabled();
      if (!sdkAvailable) {
        ImGui::BeginDisabled();
      }
      if (ImGui::MenuItem("Enable Discord Rich Presence", nullptr, &rpcEnabled)) {
        projectLibrary_.setDiscordRichPresenceEnabled(rpcEnabled);
        discordPresence_.setEnabled(rpcEnabled);
        persistDiscordSettings();
      }
      if (!sdkAvailable) {
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("Discord Social SDK runtime library is missing in this build.");
        }
      }

      const bool canExpand = sdkAvailable && rpcEnabled;
      bool expanded = projectLibrary_.discordExpandedPresence();
      if (!canExpand) {
        ImGui::BeginDisabled();
      }
      if (ImGui::MenuItem("Expanded Presence", nullptr, &expanded)) {
        projectLibrary_.setDiscordExpandedPresence(expanded);
        discordPresence_.setExpanded(expanded);
        persistDiscordSettings();
      }
      if (!canExpand) {
        ImGui::EndDisabled();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            "Shows active composition name and export progress.\n"
            "Never shares file paths or private project metadata.");
      }

      ImGui::Separator();
      ImGui::TextDisabled("Status: %s", discordPresence_.statusText().c_str());
      if (rpcEnabled && sdkAvailable) {
        const auto desired = discordPresence_.currentDesiredPayload();
        ImGui::TextDisabled("%s", desired.details.c_str());
        if (desired.state.has_value()) {
          ImGui::TextDisabled("%s", desired.state->c_str());
        }
      }
      ImGui::EndMenu();
    }
#endif
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Viewport")) {
    if (ImGui::MenuItem("HD 720p (1280x720)", nullptr, previewWidth_ == 1280 && previewHeight_ == 720)) {
      previewWidth_ = 1280; previewHeight_ = 720;
    }
    if (ImGui::MenuItem("Full HD 1080p (1920x1080)", nullptr, previewWidth_ == 1920 && previewHeight_ == 1080)) {
      previewWidth_ = 1920; previewHeight_ = 1080;
    }
    if (ImGui::MenuItem("Vertical 9:16 (1080x1920)", nullptr, previewWidth_ == 1080 && previewHeight_ == 1920)) {
      previewWidth_ = 1080; previewHeight_ = 1920;
    }
    if (ImGui::MenuItem("Square 1:1 (1080x1080)", nullptr, previewWidth_ == 1080 && previewHeight_ == 1080)) {
      previewWidth_ = 1080; previewHeight_ = 1080;
    }
    if (ImGui::BeginMenu("Preview Resolution Scale")) {
      if (ImGui::MenuItem("100% (Native)", nullptr, previewScaleMode_ == PreviewScaleMode::Full100)) {
        previewScaleMode_ = PreviewScaleMode::Full100;
      }
      if (ImGui::MenuItem("75%", nullptr, previewScaleMode_ == PreviewScaleMode::Scale75)) {
        previewScaleMode_ = PreviewScaleMode::Scale75;
      }
      if (ImGui::MenuItem("50%", nullptr, previewScaleMode_ == PreviewScaleMode::Scale50)) {
        previewScaleMode_ = PreviewScaleMode::Scale50;
      }
      if (ImGui::MenuItem("Auto Fit Viewport Panel", nullptr, previewScaleMode_ == PreviewScaleMode::AutoFitViewport)) {
        previewScaleMode_ = PreviewScaleMode::AutoFitViewport;
      }
      ImGui::EndMenu();
    }
#ifndef __EMSCRIPTEN__
    if (ImGui::BeginMenu("VSync")) {
      if (ImGui::MenuItem("On (VSync)", nullptr, vsyncMode_ == VSyncMode::On)) {
        vsyncMode_ = VSyncMode::On;
        applySwapIntervalForCurrentMode();
      }
      if (ImGui::MenuItem("Adaptive (-1)", nullptr, vsyncMode_ == VSyncMode::Adaptive)) {
        if (isWaylandPlatform_ || supportsAdaptiveSwapInterval()) {
          vsyncMode_ = VSyncMode::Adaptive;
          applySwapIntervalForCurrentMode();
        } else {
          vsyncMode_ = VSyncMode::On;
          applySwapIntervalForCurrentMode();
          statusBanner_ = "Adaptive VSync not supported by display driver — using standard VSync";
        }
      }
      if (ImGui::MenuItem("Off (Uncapped)", nullptr, vsyncMode_ == VSyncMode::Off)) {
        vsyncMode_ = VSyncMode::Off;
        applySwapIntervalForCurrentMode();
      }
      ImGui::EndMenu();
    }
#endif
    ImGui::Separator();
    ImGui::MenuItem("FXAA Anti-Aliasing", nullptr, &fxaaEnabled_);
    if (ImGui::BeginMenu("Performance Overlay")) {
      if (ImGui::MenuItem("Off", "F3", perfOverlay_.mode == PerfOverlayMode::Off)) {
        perfOverlay_.mode = PerfOverlayMode::Off;
      }
      if (ImGui::MenuItem("Compact HUD", "F3", perfOverlay_.mode == PerfOverlayMode::Compact)) {
        perfOverlay_.mode = PerfOverlayMode::Compact;
      }
      if (ImGui::MenuItem("Detailed Stats + Graph", "F3", perfOverlay_.mode == PerfOverlayMode::Detailed)) {
        perfOverlay_.mode = PerfOverlayMode::Detailed;
      }
      ImGui::Separator();
      if (ImGui::BeginMenu("Corner Anchor")) {
        if (ImGui::MenuItem("Top-Left", nullptr, perfOverlay_.corner == PerfOverlayCorner::TopLeft)) {
          perfOverlay_.corner = PerfOverlayCorner::TopLeft;
        }
        if (ImGui::MenuItem("Top-Right", nullptr, perfOverlay_.corner == PerfOverlayCorner::TopRight)) {
          perfOverlay_.corner = PerfOverlayCorner::TopRight;
        }
        if (ImGui::MenuItem("Bottom-Left", nullptr, perfOverlay_.corner == PerfOverlayCorner::BottomLeft)) {
          perfOverlay_.corner = PerfOverlayCorner::BottomLeft;
        }
        if (ImGui::MenuItem("Bottom-Right", nullptr, perfOverlay_.corner == PerfOverlayCorner::BottomRight)) {
          perfOverlay_.corner = PerfOverlayCorner::BottomRight;
        }
        ImGui::EndMenu();
      }
      ImGui::MenuItem("Show Frame Graph", nullptr, &perfOverlay_.showFrameGraph);
      ImGui::EndMenu();
    }
    if (!project_.compositions.empty()) {
      auto ensureComp0HdrProps = [&]() {
        const auto defComp = iota::model::createDefaultComposition(0);
        auto& comp0 = project_.compositions[0];
        for (const auto& defItem : defComp.props.items()) {
          if (defItem.entry.groupTag == "3_hdrPost" && !comp0.props.contains(defItem.key)) {
            comp0.props.items().push_back(defItem);
          }
        }
      };
      auto& comp0Props = project_.compositions[0].props;
      ImGui::Separator();
      bool hdrOn = comp0Props.getBool("hdrPipeline", true);
      if (ImGui::MenuItem("HDR 16-bit Float Pipeline", nullptr, &hdrOn)) {
        ensureComp0HdrProps();
        comp0Props.setBool("hdrPipeline", hdrOn, "3_hdrPost", "b");
        pushUndoState(hdrOn ? "Enable HDR Pipeline" : "Disable HDR Pipeline");
      }
      bool bloomOn = comp0Props.getBool("bloomEnabled", false);
      if (ImGui::MenuItem("HDR Bloom Glow", nullptr, &bloomOn)) {
        ensureComp0HdrProps();
        comp0Props.setBool("bloomEnabled", bloomOn, "3_hdrPost", "b");
        pushUndoState(bloomOn ? "Enable HDR Bloom" : "Disable HDR Bloom");
      }
      if (ImGui::BeginMenu("Tonemapping")) {
        const std::string curTm = comp0Props.getString("tonemapMode", "None");
        for (const char* tm : {"None", "ACES", "AgX", "PBRNeutral", "Reinhard"}) {
          const bool selected = (curTm == tm);
          if (ImGui::MenuItem(tm, nullptr, selected)) {
            ensureComp0HdrProps();
            comp0Props.setString("tonemapMode", tm, "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
            pushUndoState(std::string("Set Tonemap: ") + tm);
          }
        }
        ImGui::EndMenu();
      }
      if (ImGui::MenuItem("Edit HDR & Bloom Settings...")) {
        ensureComp0HdrProps();
        setSingleSelection(0, -1);
      }
    }
    ImGui::Separator();
    ImGui::MenuItem("Project Panel", nullptr, &showAssetBrowserPanel_);
    ImGui::MenuItem("Sound Keys Panel", nullptr, &showSoundKeysPanel_);
    ImGui::MenuItem("Shader Editor", nullptr, &showShaderEditorPanel_);
    ImGui::MenuItem("Documentation Panel\tF1", nullptr, &showDocsPanel_);
    ImGui::Separator();
    if (ImGui::MenuItem("Reset Dock Layout")) {
      requestResetDockLayout_ = true;
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Help")) {
    if (ImGui::MenuItem("Welcome to Iota Studio...")) {
      showWelcomePanel_ = true;
      welcomePanelState_.focusRequested = true;
    }
    if (ImGui::MenuItem("Documentation...\tF1")) {
      showDocsPanel_ = true;
      docsPanelState_.focusRequested = true;
    }
#ifndef __EMSCRIPTEN__
    ImGui::Separator();
    if (ImGui::MenuItem("Check for Updates...")) {
      updateChecker_.startCheckAsync(IOTA_STUDIO_VERSION,
                                     iota::core::UpdateChecker::kDefaultRepoOwner,
                                     iota::core::UpdateChecker::kDefaultRepoName,
                                     true,
                                     kPreferMcpReleaseAsset);
      openUpdateModal_ = true;
    }
    if (ImGui::MenuItem("Open Releases Page")) {
      openExternalUrl(iota::core::UpdateChecker::kReleasesPageUrl);
    }
#endif
    ImGui::Separator();
#ifdef __EMSCRIPTEN__
    const std::string verLabel = std::string("Iota Studio v") + IOTA_STUDIO_VERSION + " (WebGL2)";
#else
    const std::string verLabel = std::string("Iota Studio v") + IOTA_STUDIO_VERSION;
#endif
    ImGui::MenuItem(verLabel.c_str(), nullptr, false, false);
    ImGui::EndMenu();
  }

#ifdef IOTA_ENABLE_MCP
  if (ImGui::BeginMenu("MCP")) {
    bool liveOn = mcpBridgeHost_.isListening();
    if (ImGui::MenuItem("Enable Live Studio Bridge", nullptr, &liveOn)) {
      if (liveOn) {
        enableMcpLiveBridge();
      } else {
        disableMcpLiveBridge("MCP Live Bridge disabled");
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip(
          "Allows local AI agents (via iota_mcp --attach or studio_connect) to inspect and edit this session.\n"
          "Automatically saves a <name>.mcp.iota working copy first so original files are never modified.");
    }
    ImGui::Separator();
    const char* bridgeState =
        !mcpBridgeHost_.isListening()
            ? "Status: Disabled"
            : (mcpBridgeHost_.hasConnectedClient() ? "Status: Listening (Agent Connected)"
                                                   : "Status: Listening (Waiting for Agent)");
    ImGui::MenuItem(bridgeState, nullptr, false, false);
    const std::string reqStr = "Requests Handled: " + std::to_string(mcpBridgeHost_.requestsHandled());
    ImGui::MenuItem(reqStr.c_str(), nullptr, false, false);
    if (!currentProjectPath_.empty()) {
      const std::string activeStr = "Active File: " + iota::core::pathFilenameUtf8(currentProjectPath_);
      ImGui::MenuItem(activeStr.c_str(), nullptr, false, false);
    }
    if (!mcpOriginalProjectPath_.empty()) {
      const std::string origStr = "Protected Original: " + iota::core::pathFilenameUtf8(mcpOriginalProjectPath_);
      ImGui::MenuItem(origStr.c_str(), nullptr, false, false);
    }
    const std::string curPipe = mcpBridgeHost_.isListening()
                                    ? mcpBridgeHost_.pipeName()
                                    : iota::mcp::defaultLiveBridgePipeName();
#ifdef _WIN32
    if (ImGui::MenuItem("Copy Bridge Pipe Name")) {
      ImGui::SetClipboardText(curPipe.c_str());
      statusBanner_ = "Copied MCP pipe name";
    }
#else
    if (ImGui::MenuItem("Copy Bridge Socket Path")) {
      ImGui::SetClipboardText(curPipe.c_str());
      statusBanner_ = "Copied MCP socket path";
    }
#endif
    ImGui::EndMenu();
  }

  if (mcpBridgeHost_.isListening()) {
    ImGui::Separator();
    const bool clientOn = mcpBridgeHost_.hasConnectedClient();
    ImGui::PushStyleColor(ImGuiCol_Button,
                          clientOn ? ImVec4(0.14f, 0.50f, 0.56f, 1.0f) : ImVec4(0.18f, 0.34f, 0.44f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          clientOn ? ImVec4(0.18f, 0.62f, 0.68f, 1.0f) : ImVec4(0.24f, 0.45f, 0.58f, 1.0f));
    const char* badge = clientOn ? "MCP Live (Connected)" : "MCP Live";
    if (ImGui::SmallButton(badge)) {
      disableMcpLiveBridge("MCP Live Bridge disabled");
    }
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
#ifdef _WIN32
      ImGui::SetTooltip("Pipe: %s\nClick to turn off MCP Live Studio Bridge.",
                        mcpBridgeHost_.pipeName().c_str());
#else
      ImGui::SetTooltip("Socket: %s\nClick to turn off MCP Live Studio Bridge.",
                        mcpBridgeHost_.pipeName().c_str());
#endif
    }
  }
#endif

  const auto updSnap = updateChecker_.snapshot();
  if (updSnap.status == iota::core::UpdateCheckStatus::UpdateAvailable) {
    if (!updateBannerNotified_) {
      updateBannerNotified_ = true;
      statusBanner_ = "Update available: " + updSnap.latestRelease.tagName;
    }
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.65f, 0.36f, 1.0f));
    const std::string badgeLabel = "Update Available (" + updSnap.latestRelease.tagName + ")";
    if (ImGui::SmallButton(badgeLabel.c_str())) {
      openUpdateModal_ = true;
    }
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Click to view release notes and open the GitHub release link.");
    }
  }

  ImGui::Separator();
  const char* pipeLabel = frameStats_.hdrPipelineActive
                              ? (frameStats_.bloomActive ? "HDR16F+Bloom" : "HDR16F")
                              : (frameStats_.bloomActive ? "SDR8+Bloom" : "SDR8");
  ImGui::TextDisabled("%s | %dx%d | %s | %.1f FPS | Draws: %d | Beat: %.2f",
                      statusBanner_.c_str(),
                      previewWidth_,
                      previewHeight_,
                      pipeLabel,
                      ImGui::GetIO().Framerate,
                      frameStats_.drawCalls,
                      frameStats_.beat);

  ImGui::EndMainMenuBar();
}

void EditorApp::drawViewportPanel() {
  ImGui::Begin("Viewport");

  // --- Independent Viewport Composition Selector & Lock Pin ---
  int vpCompIdx = iota::model::findCompositionIndexById(project_, viewportCompId_);
  if (vpCompIdx < 0 && !project_.compositions.empty()) {
    vpCompIdx = iota::model::resolveMainCompositionIndex(project_);
    viewportCompId_ = project_.compositions[static_cast<size_t>(vpCompIdx)].id;
  }
  const int vpNatW = iota::model::effectiveCompositionWidth(project_, vpCompIdx);
  const int vpNatH = iota::model::effectiveCompositionHeight(project_, vpCompIdx);
  const int vpNatFps = iota::model::effectiveCompositionFps(project_, vpCompIdx);

  if (!project_.compositions.empty() && vpCompIdx >= 0) {
    const auto& curVpComp = project_.compositions[static_cast<size_t>(vpCompIdx)];
    const bool isMain = (curVpComp.id == project_.metadata.mainCompositionId);
    const std::string vpLabel = curVpComp.displayName + (isMain ? " [Main]" : "");
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::BeginCombo("##vp_comp_sel", vpLabel.c_str())) {
      for (int ci = 0; ci < static_cast<int>(project_.compositions.size()); ++ci) {
        const auto& c = project_.compositions[static_cast<size_t>(ci)];
        const bool cMain = (c.id == project_.metadata.mainCompositionId);
        const std::string itemLbl = "[" + std::to_string(ci) + "] " + c.displayName + (cMain ? " [Main]" : "");
        if (ImGui::Selectable(itemLbl.c_str(), ci == vpCompIdx)) {
          viewportCompId_ = c.id;
          if (!viewportCompLocked_) {
            timelineState_.activeCompIdx = ci;
            hierarchyState_.selectComposition(ci);
            timelineState_.lastSyncedSelectedCompIdx = ci;
            syncSelectionFromHierarchy();
          }
        }
      }
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (viewportCompLocked_) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.50f, 0.72f, 1.0f));
    }
    if (ImGui::SmallButton(viewportCompLocked_ ? "Locked" : "Lock")) {
      viewportCompLocked_ = !viewportCompLocked_;
      if (viewportCompLocked_) {
        viewportCompId_ = curVpComp.id;
      }
    }
    if (viewportCompLocked_) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Lock Viewport to this composition while editing other compositions in the Timeline");
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%dx%d @ %dfps", vpNatW, vpNatH, vpNatFps);
  }

  const ImVec2 winPos = ImGui::GetWindowPos();
  const ImVec2 contentMin = ImGui::GetWindowContentRegionMin();
  const ImVec2 contentStart(winPos.x + contentMin.x, winPos.y + contentMin.y);
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  lastViewportAvailW_ = avail.x;
  lastViewportAvailH_ = avail.y;
  const auto tex = renderer_.finalOutputTexture();
  if (tex && avail.x > 8.0f && avail.y > 8.0f) {
    const float srcAspect = static_cast<float>(std::max(1, vpNatW)) / static_cast<float>(std::max(1, vpNatH));
    float drawW = avail.x;
    float drawH = drawW / srcAspect;
    if (drawH > avail.y) {
      drawH = avail.y;
      drawW = drawH * srcAspect;
    }
    const float padX = std::max(0.0f, (avail.x - drawW) * 0.5f);
    const float padY = std::max(0.0f, (avail.y - drawH) * 0.5f);
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + padX, ImGui::GetCursorPosY() + padY));

    const auto glId = static_cast<ImTextureID>(device_->nativeTextureId(tex));
    // OpenGL FBO color attachment has V=1 at screen top
    ImGui::Image(glId, ImVec2(drawW, drawH), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
  } else {
    ImGui::TextDisabled("No active render target.");
  }
  if (perfOverlay_.isVisible()) {
    PerfOverlayInputs perfIn;
    perfIn.frameDtSec = lastFrameDtSec_;
    perfIn.smoothedFps = ImGui::GetIO().Framerate;
    perfIn.uiCpuMs = lastUiCpuMs_;
    perfIn.nowWallSec = lastWallTimeSec_;
    perfIn.liveRenderW = lastLiveRenderW_;
    perfIn.liveRenderH = lastLiveRenderH_;
    perfIn.projectW = previewWidth_;
    perfIn.projectH = previewHeight_;
    perfIn.targetFps = currentTargetFps();
    switch (previewScaleMode_) {
      case PreviewScaleMode::Scale75: perfIn.previewScaleLabel = "75%"; break;
      case PreviewScaleMode::Scale50: perfIn.previewScaleLabel = "50%"; break;
      case PreviewScaleMode::AutoFitViewport: perfIn.previewScaleLabel = "Auto"; break;
      case PreviewScaleMode::Full100:
      default: perfIn.previewScaleLabel = "100%"; break;
    }
#ifdef __EMSCRIPTEN__
    perfIn.vsyncLabel = "Browser";
#else
    switch (vsyncMode_) {
      case VSyncMode::Off: perfIn.vsyncLabel = "NoVSync"; break;
      case VSyncMode::Adaptive: perfIn.vsyncLabel = "Adaptive"; break;
      case VSyncMode::On:
      default: perfIn.vsyncLabel = "VSync"; break;
    }
#endif
    perfIn.fxaaEnabled = fxaaEnabled_;
    perfIn.totalCompositions = static_cast<int>(project_.compositions.size());

    std::unordered_set<const uint8_t*> seenAssets;
    seenAssets.reserve(project_.localAssets.size());
    uint64_t assetBytes = 0;
    for (const auto& [name, bytes] : project_.localAssets) {
      (void)name;
      if (bytes.empty()) continue;
      if (seenAssets.insert(bytes.data()).second) {
        assetBytes += static_cast<uint64_t>(bytes.size());
      }
    }
    perfIn.uniqueLocalAssetsBytes = assetBytes;
    perfIn.localAssetCount = static_cast<int>(seenAssets.size());

    perfIn.audioLoaded = audio_.hasTrack();
    perfIn.audioPlaying = audio_.isPlaying();
    perfIn.audioSampleRate = audio_.sampleRate();
    perfIn.renderStats = &frameStats_;
    perfIn.device = device_.get();

    perfOverlay_.update(perfIn);
    perfOverlay_.draw(ImGui::GetWindowDrawList(), contentStart, avail, perfIn);
  }
  ImGui::End();
}

void EditorApp::drawHierarchyPanel() {
  HierarchyActions actions;
  renderHierarchyPanel(project_, hierarchyState_, hasHierarchyClipboard(), actions);
  syncSelectionFromHierarchy();
  if (!actions.statusMessage.empty()) {
    statusBanner_ = actions.statusMessage;
  }
  if (actions.undoSnapshotNeeded) {
    pushUndoState(actions.editLabel.empty() ? "Modify Hierarchy" : actions.editLabel);
  }
  if (actions.requestCopy) actionCopySelection();
  if (actions.requestCut) actionCutSelection();
  if (actions.requestPaste) actionPasteClipboard();
  if (actions.requestDuplicate) actionDuplicateSelection();
  if (actions.requestDelete) actionDeleteSelection();
  if (actions.requestPrecompose) actionPrecomposeSelection();
}

void EditorApp::drawInspectorPanel() {
  ImGui::Begin("Inspector");

  if (selectedCompIdx_ < 0 || selectedCompIdx_ >= static_cast<int>(project_.compositions.size())) {
    ImGui::TextDisabled("Select a composition or element in the Hierarchy.");
    ImGui::End();
    return;
  }

  auto& comp = project_.compositions[static_cast<size_t>(selectedCompIdx_)];
  ImGui::Checkbox("Precise Inputs", &preciseNumericInputs_);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Switch sliders to exact numeric text inputs (tip: Ctrl+Click any slider to type a value too)");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("? Docs")) {
    const iota::model::ElementType targetType =
        (selectedElemIdx_ >= 0 && selectedElemIdx_ < static_cast<int>(comp.elements.size()))
            ? comp.elements[static_cast<size_t>(selectedElemIdx_)].type
            : iota::model::ElementType::Composition;
    openDocsForElement(targetType);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
    ImGui::SetTooltip("Open Built-in Documentation for the selected layer or composition (F1)");
  }

  ImGui::SameLine();
  {
    const bool inspectingComp = (selectedElemIdx_ < 0);
    char compFxBtn[64];
    std::snprintf(compFxBtn, sizeof(compFxBtn), "Comp FX (%zu)", comp.effects.size());
    if (inspectingComp || !comp.effects.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Button,
                            inspectingComp ? ImVec4(0.18f, 0.50f, 0.72f, 1.0f) : ImVec4(0.16f, 0.34f, 0.46f, 1.0f));
    }
    if (ImGui::SmallButton(compFxBtn)) {
      hierarchyState_.selectComposition(selectedCompIdx_);
      selectedElemIdx_ = -1;
    }
    if (inspectingComp || !comp.effects.empty()) {
      ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
      ImGui::SetTooltip("Inspect Composition Settings & Inline Composition Effects");
    }
  }

  ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 28.0f));
  ImGui::InputTextWithHint("##insp_filter", "Filter options...", inspectorFilterBuf_, sizeof(inspectorFilterBuf_));
  ImGui::SameLine();
  if (ImGui::SmallButton("X##clr_insp")) {
    inspectorFilterBuf_[0] = '\0';
  }
  ImGui::Separator();

  const double compStartSec =
      std::max(0.0, static_cast<double>(comp.props.getFloat("startOffsetSec", 0.0f)));
  const double compLocalTimeSec = audio_.currentTimeSeconds() - compStartSec;

  InspectorActions actions;
  actions.showHiddenProperties = showHiddenProps_;
  actions.showRawPropertyKeys = showRawPropertyKeys_;
  actions.preciseNumericInputs = preciseNumericInputs_;
  actions.propertyFilter = inspectorFilterBuf_;
  actions.availableLocalAssets = &project_.localAssets;
  actions.desktopTracks = &project_.desktopTracks;
  actions.separatedVec2Props = &separatedVec2Props_;
  actions.ownerCompIdx = selectedCompIdx_;
  actions.ownerElemIdx = selectedElemIdx_;
  actions.currentLocalTimeSec = std::max(0.0, compLocalTimeSec);
  actions.targetFps = static_cast<double>(currentTargetFps());

  auto drawInlineEffectStack = [&](const char* headerTitle,
                                   const char* popupId,
                                   const char* ownerLabel,
                                   std::vector<iota::model::Element>& fxList,
                                   int idBase,
                                   bool defaultOpen) {
    char hdrTitleBuf[96];
    std::snprintf(hdrTitleBuf, sizeof(hdrTitleBuf), "%s (%zu)###%s_hdr", headerTitle, fxList.size(), popupId);
    const ImGuiTreeNodeFlags hdrFlags = (defaultOpen || !fxList.empty()) ? ImGuiTreeNodeFlags_DefaultOpen : 0;
    if (ImGui::CollapsingHeader(hdrTitleBuf, hdrFlags)) {
      char addBtnBuf[64];
      std::snprintf(addBtnBuf, sizeof(addBtnBuf), "+ Add Effect##%s", popupId);
      if (ImGui::SmallButton(addBtnBuf)) {
        ImGui::OpenPopup(popupId);
      }
      if (ImGui::BeginPopup(popupId)) {
        for (iota::model::ElementType fxType : iota::model::addableEffectTypes()) {
          const std::string fxName(iota::model::elementTypeToString(fxType));
          if (ImGui::MenuItem(fxName.c_str())) {
            auto fx = iota::model::createDefaultElement(fxType);
            iota::model::assignFreshElementId(project_, fx);
            if (fxType == iota::model::ElementType::BlurEffect) {
              fx.props.setInt("sourceCompositionIndex", 0, 0, 16, "1_appearance");
            } else {
              fx.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
              if (fx.props.contains("targetImage")) {
                fx.props.setString("targetImage", "composition:0", "img composition:0", "1_appearance");
              }
              if (fxType == iota::model::ElementType::MirrorEffect) {
                fx.props.setString("blendMode", "Opaque", "_child Alpha PreMulAlpha Screen Add AddAlpha Opaque", "1_appearance");
              }
            }
            fxList.push_back(std::move(fx));
            actions.modified = true;
            actions.undoSnapshotNeeded = true;
            actions.editLabel = std::string("Add ") + ownerLabel + " Effect: " + fxName;
          }
        }
        ImGui::EndPopup();
      }
      ImGui::SameLine();
      ImGui::TextDisabled("auto-targets this %s", ownerLabel);

      int fxToRemove = -1;
      int fxMoveFrom = -1;
      int fxMoveTo = -1;
      for (int fi = 0; fi < static_cast<int>(fxList.size()); ++fi) {
        auto& fx = fxList[static_cast<size_t>(fi)];
        ImGui::PushID(idBase + fi);
        bool fxVis = fx.props.getBool("visible", true);
        if (ImGui::Checkbox("##fx_en", &fxVis)) {
          fx.props.setBool("visible", fxVis, "0_general", "b");
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = std::string(fxVis ? "Enable " : "Disable ") + ownerLabel + " Effect";
        }
        ImGui::SameLine();
        const std::string hdrLbl = fx.displayName + " [" + fx.typeName + "]###fx_hdr_" + std::to_string(fi);
        const bool fxOpen = ImGui::TreeNodeEx(hdrLbl.c_str(), ImGuiTreeNodeFlags_AllowOverlap);
        ImGui::SameLine(std::max(140.0f, ImGui::GetContentRegionAvail().x - 52.0f));
        if (fi > 0 && ImGui::SmallButton("^")) {
          fxMoveFrom = fi;
          fxMoveTo = fi - 1;
        }
        if (fi > 0) ImGui::SameLine();
        if (fi + 1 < static_cast<int>(fxList.size()) && ImGui::SmallButton("v")) {
          fxMoveFrom = fi;
          fxMoveTo = fi + 1;
        }
        if (fi + 1 < static_cast<int>(fxList.size())) ImGui::SameLine();
        if (ImGui::SmallButton("X")) {
          fxToRemove = fi;
        }
        if (fxOpen) {
          InspectorActions fxActions = actions;
          fxActions.desktopTracks = nullptr;
          renderPropertyBagInspector(fx.props, fx.type, fxActions);
          if (fxActions.modified) actions.modified = true;
          if (fxActions.undoSnapshotNeeded) {
            actions.undoSnapshotNeeded = true;
            actions.editLabel = fxActions.editLabel.empty() ? (std::string("Edit ") + ownerLabel + " Effect") : fxActions.editLabel;
          }
          ImGui::TreePop();
        }
        ImGui::PopID();
      }
      if (fxToRemove >= 0 && fxToRemove < static_cast<int>(fxList.size())) {
        fxList.erase(fxList.begin() + fxToRemove);
        actions.modified = true;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = std::string("Remove ") + ownerLabel + " Effect";
      } else if (fxMoveFrom >= 0 && fxMoveTo >= 0 &&
                 fxMoveFrom < static_cast<int>(fxList.size()) &&
                 fxMoveTo < static_cast<int>(fxList.size())) {
        std::swap(fxList[static_cast<size_t>(fxMoveFrom)], fxList[static_cast<size_t>(fxMoveTo)]);
        actions.modified = true;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = std::string("Reorder ") + ownerLabel + " Effect";
      }
    }
  };

  if (selectedElemIdx_ >= 0 && selectedElemIdx_ < static_cast<int>(comp.elements.size())) {
    auto& el = comp.elements[static_cast<size_t>(selectedElemIdx_)];
    ImGui::TextWrapped("%s  [%s]", el.displayName.c_str(), el.typeName.c_str());
    char nameBuf[256]{};
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", el.displayName.c_str());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Layer Name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##LayerName", nameBuf, sizeof(nameBuf))) {
      el.displayName = nameBuf;
      actions.modified = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Rename Layer";
    }

    if (el.type == iota::model::ElementType::AudioProvider) {
      const bool missingTemporal =
          !el.props.contains("useAttackRelease") || !el.props.contains("temporalSmooth") ||
          !el.props.contains("attackMs") || !el.props.contains("releaseMs");
      const bool missingFreqSmooth = !el.props.contains("freqSmoothMode");
      if (missingTemporal) {
        if (ImGui::SmallButton("Enable Attack/Release Smoothing")) {
          if (!el.props.contains("useAttackRelease")) el.props.setBool("useAttackRelease", true, "2_temporal", "b");
          if (!el.props.contains("temporalSmooth")) el.props.setFloat("temporalSmooth", 0.5f, 0.0f, 1.0f, "2_temporal");
          if (!el.props.contains("attackMs")) el.props.setFloat("attackMs", 25.0f, 0.0f, 250.0f, "2_temporal");
          if (!el.props.contains("releaseMs")) el.props.setFloat("releaseMs", 150.0f, 0.0f, 1000.0f, "2_temporal");
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Attack/Release Smoothing";
        }
      }
      if (missingFreqSmooth) {
        if (ImGui::SmallButton("Enable Frequency Smoothing")) {
          el.props.setString("freqSmoothMode", "None",
                             "sel None MovingAverage Gaussian SavitzkyGolay",
                             "3_frequencySmooth");
          if (!el.props.contains("freqSmoothRadius")) el.props.setFloat("freqSmoothRadius", 2.0f, 0.0f, 8.0f, "3_frequencySmooth");
          if (!el.props.contains("freqSmoothStrength")) el.props.setFloat("freqSmoothStrength", 0.7f, 0.0f, 1.0f, "3_frequencySmooth");
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Frequency Smoothing";
        }
      }
    } else if (el.type == iota::model::ElementType::Bars) {
      if (!el.props.contains("curveInterpolation") || !el.props.contains("curveSubdivisions") ||
          !el.props.contains("hdrIntensity") || !el.props.contains("measureHdrIntensity")) {
        if (ImGui::SmallButton("Enable Curve & HDR Controls")) {
          if (!el.props.contains("curveInterpolation")) {
            el.props.setString("curveInterpolation", "None", "sel None Linear CatmullRom CubicBSpline", "1_bars");
          }
          if (!el.props.contains("curveSubdivisions")) {
            el.props.setInt("curveSubdivisions", 4, 1, 8, "1_bars");
          }
          if (!el.props.contains("hdrIntensity")) {
            el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "1_bars");
          }
          if (!el.props.contains("measureHdrIntensity")) {
            el.props.setMVar("measureHdrIntensity",
                             iota::model::MVariableFloat{{{"Nothing", 1.0f, 0.0f}}},
                             "mvarf 0.0 8.0",
                             "1_bars");
          }
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Bars Curve & HDR Controls";
        }
      }
    } else if (el.type == iota::model::ElementType::SoundKeys) {
      ImGui::Separator();
      renderSoundKeysCanvasAndMeters(el, frameStats_, activeSoundKeysRange_, actions, 115.0f);
    } else if (el.type == iota::model::ElementType::Particles) {
      ImGui::TextDisabled("Active: %d particles (%d aux)",
                          frameStats_.activeParticles,
                          frameStats_.activeAuxParticles);
      if (ImGui::SmallButton("Reset Sim")) {
        renderer_.resetSimulation();
      }
      auto upgradeParticularProps = [&]() {
        const auto defEl = iota::model::createDefaultElement(iota::model::ElementType::Particles);
        for (const auto& defItem : defEl.props.items()) {
          if (!el.props.contains(defItem.key)) {
            el.props.items().push_back(defItem);
          }
        }
        el.props.getOrAdd("CountLimit").typeTag = "i 1 50000";
        el.props.getOrAdd("trailLength").typeTag = "f 0.0 5.0";
        el.props.getOrAdd("emitterSizeZ").typeTag = "f 0.0 4000.0";
        el.props.getOrAdd("perspectiveFov").typeTag = "f 15.0 170.0";
        el.props.getOrAdd("cameraDistance").typeTag = "f 80.0 5000.0";
        el.props.getOrAdd("dofFocusDist").typeTag = "f 40.0 5000.0";
        el.props.getOrAdd("sizeOverLife").typeTag =
            "sel Linear FadeInOut EaseOut EaseIn Pulse Constant HoldFadeOut";
        el.props.getOrAdd("opacityOverLife").typeTag =
            "sel FadeInOut Linear EaseOut EaseIn Pulse Constant HoldFadeOut";
        el.props.getOrAdd("SpawnArea").typeTag =
            "_child HorizontalLine Rectangle Point Box3D Sphere Ring Grid LayerMask";
        el.props.getOrAdd("ForceField").typeTag =
            "_child None Vortex Attract Repel TurbulentVortex";
      };
      if (!el.props.contains("turbulenceAffectPos") || !el.props.contains("measurePhysicsTime")) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Enable Particular 3D Controls")) {
          upgradeParticularProps();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Particular 3D Controls";
        }
      }

      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Presets:");
      const float maxWrapX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
      auto applyPreset = [&](const char* label, const auto& applyFn) {
        const float btnW = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW <= maxWrapX) {
          ImGui::SameLine();
        }
        if (ImGui::SmallButton(label)) {
          upgradeParticularProps();
          applyFn();
          renderer_.resetSimulation();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = std::string("Apply Particle Preset: ") + label;
        }
      };
      applyPreset("BassNation", [&]() {
        el.props.setString("particleShape", "GlowSphere",
                           "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
        el.props.setFloat("feather", 0.80f, 0.0f, 1.0f, "appearance");
        el.props.setFloat("glowSize", 3.2f, 1.0f, 6.0f, "appearance");
        el.props.setFloat("glowOpacity", 0.42f, 0.0f, 1.0f, "appearance");
        el.props.setFloat("glowFeather", 1.0f, 0.0f, 1.0f, "appearance");
        el.props.setString("blendMode", "Screen", "_child Alpha PreMulAlpha Screen Add AddAlpha", "0_general");
        el.props.setVec2("position", {0.5f, 0.5f}, -1.0f, 1.0f, "0_general");
        el.props.setBool("scaleIsUniform", false, "0_general");
        el.props.setVec2("scale", {0.46f, 0.10f}, 0.0f, 4.0f, "0_general");
        auto& sa = el.props.getOrAdd("SpawnArea");
        sa.value = std::string("Box3D");
        sa.getOrAddChild("vectorRelativeToCenter").value = static_cast<int64_t>(1);
        sa.getOrAddChild("useRandomVectorInstead").value = static_cast<int64_t>(0);
        el.props.setInt("CountLimit", 2500, 1, 50000, "1_overall");
        el.props.setFloat("particlesPerSec", 80.0f, 0.0f, 5000.0f, "1_overall");
        el.props.setMVar("measureEmitRate",
                         iota::model::MVariableFloat{{{"Constant", 1.0f, 0.0f}, {"SoundKeys1", 1.417f, 0.0f}}},
                         "mvarf 0.0 5.0",
                         "1_overall");
        el.props.setMVar("measurePhysicsTime",
                         iota::model::MVariableFloat{{{"Constant", 1.0f, 0.0f}, {"SoundKeys1", 20.0f, 0.0f}}},
                         "mvarf 0.0 25.0",
                         "behaviour");
        el.props.setMVar("MeasureOverallSpeed",
                         iota::model::MVariableFloat{{{"Nothing", 0.0f, 0.0f}}},
                         "_child Nothing Beat TotalTime TrackPosition SoundKeys1 SoundKeys2 SoundKeys3",
                         "behaviour");
        el.props.setFloat("emitterSizeZ", 1000.0f, 0.0f, 4000.0f, "1_overall");
        el.props.setFloat("preRunSec", 3.0f, 0.0f, 10.0f, "1_overall");
        el.props.setBool("mirrorX", true, "1_overall");
        el.props.setBool("mirrorY", false, "1_overall");
        el.props.setFloat("Speed", 240.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("speedRandom", 110.0f, 0.0f, 500.0f, "behaviour");
        el.props.setFloat("directionSpread", 22.0f, 0.0f, 180.0f, "behaviour");
        el.props.setFloat("airResistance", 0.06f, 0.0f, 10.0f, "behaviour");
        el.props.setFloat("lifetime", 8.5f, 0.05f, 20.0f, "behaviour");
        el.props.setFloat("lifetimeRandom", 0.75f, 0.0f, 0.95f, "behaviour");
        el.props.setFloat("particleScale", 2.5f, 0.25f, 16.0f, "appearance");
        el.props.setFloat("sizeRandom", 1.0f, 0.0f, 1.0f, "appearance");
        el.props.setFloat("opacityRandom", 0.35f, 0.0f, 1.0f, "appearance");
        el.props.setString("sizeOverLife", "HoldFadeOut",
                           "sel Linear FadeInOut EaseOut EaseIn Pulse Constant HoldFadeOut", "appearance");
        el.props.setString("opacityOverLife", "Constant",
                           "sel FadeInOut Linear EaseOut EaseIn Pulse Constant HoldFadeOut", "appearance");
        el.props.setFloat("fadeInAndOutTime", 0.375f, 0.0f, 0.5f, "appearance");
        el.props.setFloat("startSize", 1.0f, 0.0f, 20.0f, "appearance");
        el.props.setFloat("fadeInSize", 1.0f, 0.0f, 20.0f, "appearance");
        el.props.setFloat("endSize", 0.0f, 0.0f, 20.0f, "appearance");
        el.props.setColorArgb("color", {255, 255, 255, 255}, "crgba", "1_overall");
        el.props.setColorHsla("ColorFrom", {0.0f, 0.0f, 1.0f, 1.0f}, "appearance");
        el.props.setColorHsla("ColorTo", {0.0f, 0.0f, 1.0f, 1.0f}, "appearance");
        el.props.setBool("useMidColor", false, "appearance");
        el.props.setFloat("colorRandomHue", 0.0f, 0.0f, 1.0f, "appearance");
        el.props.setFloat("orbitalSpinAmp", 20.0f, 0.0f, 200.0f, "behaviour");
        el.props.setFloat("orbitalSpinFreq", 0.5f, 0.0f, 10.0f, "behaviour");
        el.props.setFloat("orbitalSpinFadeIn", 1.0f, 0.0f, 5.0f, "behaviour");
        el.props.setFloat("sideSineWaveFreq", 0.0f, 0.0f, 10.0f, "waveBehaviour");
        el.props.setFloat("sideSineWaveFreqRandom", 0.0f, -10.0f, 10.0f, "waveBehaviour");
        el.props.setFloat("sideSineWaveMag", 0.0f, 0.0f, 10.0f, "waveBehaviour");
        el.props.setFloat("sideSineWaveMagRandom", 0.0f, -10.0f, 10.0f, "waveBehaviour");
        el.props.setVec2("gravity", {0.0f, 0.0f}, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("gravityZ", 0.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("windX", 0.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("windY", 0.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("windZ", -140.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("turbulenceAffectPos", 0.0f, 0.0f, 500.0f, "4_turbulence");
        el.props.setFloat("turbulenceAffectSize", 0.45f, 0.0f, 2.0f, "4_turbulence");
        el.props.setFloat("turbulenceAffectOpacity", 0.0f, 0.0f, 1.0f, "4_turbulence");
        el.props.setFloat("turbulenceScale", 2.0f, 0.1f, 10.0f, "4_turbulence");
        el.props.setFloat("turbulenceEvolution", 1.5f, 0.0f, 5.0f, "4_turbulence");
        el.props.setInt("turbulenceOctaves", 3, 1, 3, "4_turbulence");
        el.props.setFloat("turbulenceFadeIn", 0.5f, 0.0f, 5.0f, "4_turbulence");
        el.props.setString("auxEmitMode", "Off", "sel Off Continuously AtBounce AtDeath", "5_auxSystem");
        el.props.setBool("camera3DEnabled", true, "6_cameraDof");
        el.props.setFloat("perspectiveFov", 64.0f, 15.0f, 170.0f, "1_overall");
        el.props.setFloat("cameraDistance", 680.0f, 80.0f, 5000.0f, "6_cameraDof");
        el.props.setFloat("cameraOrbitYaw", 0.0f, -180.0f, 180.0f, "6_cameraDof");
        el.props.setFloat("cameraOrbitPitch", 0.0f, -85.0f, 85.0f, "6_cameraDof");
        el.props.setFloat("nearCameraFadeOutDistance", 35.0f, 0.0f, 500.0f, "appearance");
        el.props.setBool("dofEnabled", false, "6_cameraDof");
        el.props.setBool("velocityAngle", false, "appearance");
        el.props.setFloat("trailLength", 0.0f, 0.0f, 5.0f, "appearance");
        el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "appearance");
      });
      applyPreset("3D Bokeh", [&]() {
        el.props.setString("particleShape", "BokehRing",
                           "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
        el.props.getOrAdd("SpawnArea").value = std::string("Box3D");
        el.props.setInt("CountLimit", 800, 1, 50000, "1_overall");
        el.props.setFloat("particlesPerSec", 90.0f, 0.0f, 5000.0f, "1_overall");
        el.props.setMVar("measureEmitRate", iota::model::MVariableFloat::constant(1.0f), "mvarf 0.0 5.0", "1_overall");
        el.props.setFloat("emitterSizeZ", 350.0f, 0.0f, 1000.0f, "1_overall");
        el.props.setFloat("preRunSec", 1.5f, 0.0f, 10.0f, "1_overall");
        el.props.setFloat("Speed", 45.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("airResistance", 0.6f, 0.0f, 10.0f, "behaviour");
        el.props.setFloat("particleScale", 6.0f, 0.25f, 16.0f, "appearance");
        el.props.setFloat("colorRandomHue", 0.15f, 0.0f, 1.0f, "appearance");
        el.props.setFloat("turbulenceAffectPos", 40.0f, 0.0f, 500.0f, "4_turbulence");
        el.props.setString("auxEmitMode", "Off", "sel Off Continuously AtBounce AtDeath", "5_auxSystem");
        el.props.setBool("camera3DEnabled", true, "6_cameraDof");
        el.props.setFloat("cameraDistance", 420.0f, 80.0f, 2000.0f, "6_cameraDof");
        el.props.setBool("dofEnabled", true, "6_cameraDof");
        el.props.setFloat("dofFocusDist", 420.0f, 40.0f, 2000.0f, "6_cameraDof");
        el.props.setFloat("dofAperture", 0.75f, 0.0f, 2.0f, "6_cameraDof");
        el.props.setFloat("hdrIntensity", 2.4f, 0.0f, 16.0f, "appearance");
      });
      applyPreset("Audio Sparks", [&]() {
        el.props.setString("particleShape", "Streaklet",
                           "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
        el.props.getOrAdd("SpawnArea").value = std::string("Ring");
        el.props.setInt("CountLimit", 1500, 1, 50000, "1_overall");
        el.props.setFloat("particlesPerSec", 180.0f, 0.0f, 5000.0f, "1_overall");
        el.props.setMVar("measureEmitRate",
                         iota::model::MVariableFloat{{{"Constant", 0.25f, 0.0f}, {"Beat", 3.0f, 0.0f}}},
                         "mvarf 0.0 5.0",
                         "1_overall");
        el.props.setFloat("trailLength", 1.6f, 0.0f, 5.0f, "appearance");
        el.props.setFloat("Speed", 240.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("speedRandom", 120.0f, 0.0f, 500.0f, "behaviour");
        el.props.setFloat("airResistance", 1.8f, 0.0f, 10.0f, "behaviour");
        el.props.setVec2("gravity", {0.0f, 120.0f}, -500.0f, 500.0f, "behaviour");
        el.props.setBool("bounceEnabled", true, "behaviour");
        el.props.setFloat("bounceFloorY", 0.88f, 0.0f, 1.2f, "behaviour");
        el.props.setFloat("turbulenceAffectPos", 75.0f, 0.0f, 500.0f, "4_turbulence");
        el.props.setFloat("particleScale", 3.2f, 0.25f, 16.0f, "appearance");
        el.props.setColorHsla("ColorFrom", {0.08f, 1.0f, 0.72f, 1.0f}, "appearance");
        el.props.setColorHsla("ColorTo", {0.98f, 0.95f, 0.55f, 0.0f}, "appearance");
        el.props.setBool("useMidColor", false, "appearance");
        el.props.setFloat("hdrIntensity", 2.8f, 0.0f, 16.0f, "appearance");
      });
      applyPreset("Curl Smoke", [&]() {
        el.props.setString("particleShape", "Sphere",
                           "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
        el.props.setFloat("feather", 0.92f, 0.0f, 1.0f, "appearance");
        el.props.getOrAdd("SpawnArea").value = std::string("Sphere");
        el.props.setInt("CountLimit", 1200, 1, 50000, "1_overall");
        el.props.setFloat("particlesPerSec", 120.0f, 0.0f, 5000.0f, "1_overall");
        el.props.setMVar("measureEmitRate", iota::model::MVariableFloat::constant(1.0f), "mvarf 0.0 5.0", "1_overall");
        el.props.setFloat("emitterSizeZ", 180.0f, 0.0f, 1000.0f, "1_overall");
        el.props.setFloat("preRunSec", 1.5f, 0.0f, 10.0f, "1_overall");
        el.props.setFloat("lifetime", 3.5f, 0.05f, 20.0f, "behaviour");
        el.props.setFloat("Speed", 35.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("airResistance", 1.1f, 0.0f, 10.0f, "behaviour");
        el.props.setFloat("turbulenceAffectPos", 120.0f, 0.0f, 500.0f, "4_turbulence");
        el.props.setFloat("turbulenceAffectSize", 0.35f, 0.0f, 2.0f, "4_turbulence");
        el.props.setInt("turbulenceOctaves", 3, 1, 3, "4_turbulence");
        el.props.setFloat("particleScale", 7.5f, 0.25f, 16.0f, "appearance");
        el.props.setBool("useMidColor", true, "appearance");
        el.props.setColorHsla("ColorFrom", {0.55f, 0.85f, 0.65f, 0.35f}, "appearance");
        el.props.setColorHsla("ColorMid", {0.72f, 0.85f, 0.55f, 0.28f}, "appearance");
        el.props.setColorHsla("ColorTo", {0.88f, 0.75f, 0.45f, 0.0f}, "appearance");
      });
      applyPreset("Aux Trails", [&]() {
        el.props.setString("particleShape", "GlowSphere",
                           "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
        el.props.setFloat("feather", 0.7f, 0.0f, 1.0f, "appearance");
        el.props.getOrAdd("SpawnArea").value = std::string("Point");
        el.props.setInt("CountLimit", 2500, 1, 50000, "1_overall");
        el.props.setFloat("particlesPerSec", 24.0f, 0.0f, 5000.0f, "1_overall");
        el.props.setMVar("measureEmitRate", iota::model::MVariableFloat::constant(1.0f), "mvarf 0.0 5.0", "1_overall");
        el.props.setFloat("Speed", 220.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("directionSpread", 140.0f, 0.0f, 180.0f, "behaviour");
        el.props.setVec2("gravity", {0.0f, 110.0f}, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("turbulenceAffectPos", 55.0f, 0.0f, 500.0f, "4_turbulence");
        el.props.setFloat("trailLength", 0.0f, 0.0f, 5.0f, "appearance");
        el.props.setString("auxEmitMode", "Continuously", "sel Off Continuously AtBounce AtDeath", "5_auxSystem");
        el.props.setFloat("auxParticlesPerSec", 28.0f, 0.0f, 60.0f, "5_auxSystem");
        el.props.setFloat("auxLifetime", 0.75f, 0.05f, 5.0f, "5_auxSystem");
        el.props.setFloat("auxSizeScale", 0.55f, 0.1f, 3.0f, "5_auxSystem");
        el.props.setFloat("hdrIntensity", 2.2f, 0.0f, 16.0f, "appearance");
      });
      applyPreset("Layer Emit", [&]() {
        el.props.setString("particleShape", "GlowSphere",
                           "sel Sprite Sphere GlowSphere Star BokehRing Streaklet", "appearance");
        el.props.getOrAdd("SpawnArea").value = std::string("LayerMask");
        el.props.setString("emitterLayer", "", "img composition:0", "1_overall");
        el.props.setInt("CountLimit", 2000, 1, 50000, "1_overall");
        el.props.setFloat("particlesPerSec", 320.0f, 0.0f, 5000.0f, "1_overall");
        el.props.setMVar("measureEmitRate", iota::model::MVariableFloat::constant(1.0f), "mvarf 0.0 5.0", "1_overall");
        el.props.setFloat("Speed", 55.0f, -500.0f, 500.0f, "behaviour");
        el.props.setFloat("turbulenceAffectPos", 65.0f, 0.0f, 500.0f, "4_turbulence");
        el.props.setFloat("airResistance", 1.4f, 0.0f, 10.0f, "behaviour");
        el.props.setFloat("lifetime", 1.3f, 0.05f, 20.0f, "behaviour");
        el.props.setFloat("particleScale", 2.8f, 0.25f, 16.0f, "appearance");
        el.props.setFloat("hdrIntensity", 2.0f, 0.0f, 16.0f, "appearance");
      });
    } else if (el.type == iota::model::ElementType::BlurEffect) {
      if (!el.props.contains("measureBlurRadius") || !el.props.contains("blurType")) {
        if (ImGui::SmallButton("Enable Advanced Blur Controls")) {
          if (!el.props.contains("measureBlurRadius")) {
            el.props.setMVar("measureBlurRadius",
                             iota::model::MVariableFloat{{{"Nothing", 0.5f, 0.5f}}},
                             "mvarf 0.0 3.0",
                             "2_blur");
          }
          if (!el.props.contains("blurType")) {
            el.props.setString("blurType", "DualKawase",
                               "sel DualKawase Gaussian Radial Directional", "2_blur");
          }
          if (!el.props.contains("blurAngle")) {
            el.props.setFloat("blurAngle", 0.0f, 0.0f, 360.0f, "2_blur");
          }
          if (!el.props.contains("blurCenter")) {
            el.props.setVec2("blurCenter", {0.5f, 0.5f}, 0.0f, 1.0f, "2_blur");
          }
          el.props.getOrAdd("sourceCompositionIndex").typeTag = "i 0 5";
          el.props.getOrAdd("blurRadius").typeTag = "f 0.0 6.0";
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Advanced Blur Controls";
        }
      }
    } else if (el.type == iota::model::ElementType::MotionBlurEffect) {
      if (!el.props.contains("shutterAngle")) {
        if (ImGui::SmallButton("Enable Advanced Motion Blur Controls")) {
          el.props.getOrAdd("motionSource").typeTag = "_child EffectTransform Manual Temporal Hybrid";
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
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Advanced Motion Blur Controls";
        }
      }
    } else if (el.type == iota::model::ElementType::Text ||
               el.type == iota::model::ElementType::StatText ||
               el.type == iota::model::ElementType::AppLogo) {
      const char* fontBackendLabel =
          frameStats_.fontUsingDirectWrite
              ? "DirectWrite Unicode"
              : (frameStats_.fontUsingNativeBackend ? "FreeType + HarfBuzz Unicode" : "Fallback Atlas");
      ImGui::TextDisabled("%s | Cached glyphs: %d",
                          fontBackendLabel,
                          frameStats_.cachedGlyphs);
      auto ensureTextProps = [&]() {
        const auto defText = iota::model::createDefaultElement(iota::model::ElementType::Text);
        for (const auto& defItem : defText.props.items()) {
          if (!el.props.contains(defItem.key)) {
            el.props.items().push_back(defItem);
          }
        }
      };
      if (!el.props.contains("outlineWidth")) {
        if (ImGui::SmallButton("Enable Typography Controls")) {
          ensureTextProps();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable Typography Controls";
        }
      }
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Presets:");
      const float maxWrapX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
      auto applyTextPreset = [&](const char* label, const auto& fn) {
        const float btnW = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW <= maxWrapX) {
          ImGui::SameLine();
        }
        if (ImGui::SmallButton(label)) {
          ensureTextProps();
          fn();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = std::string("Apply Text Preset: ") + label;
        }
      };
      applyTextPreset("Clean Title", [&]() {
        el.props.setString("fontWeight", "Regular", "sel Default Light Regular SemiBold Bold Black", "2_typography");
        el.props.setBool("fontItalic", false, "2_typography", "b");
        el.props.setFloat("letterSpacing", 1.5f, -10.0f, 40.0f, "2_typography");
        el.props.setFloat("outlineWidth", 0.0f, 0.0f, 12.0f, "2_typography");
        el.props.setVec2("shadowOffset", {0.0f, 3.0f}, -40.0f, 40.0f, "2_typography");
        el.props.setColorArgb("shadowColor", {0, 0, 0, 140}, "crgba", "2_typography");
        el.props.setFloat("hdrIntensity", 1.0f, 0.0f, 16.0f, "appearance");
      });
      applyTextPreset("Neon Glow", [&]() {
        el.props.setString("fontWeight", "Bold", "sel Default Light Regular SemiBold Bold Black", "2_typography");
        el.props.setFloat("letterSpacing", 2.0f, -10.0f, 40.0f, "2_typography");
        el.props.setFloat("outlineWidth", 1.5f, 0.0f, 12.0f, "2_typography");
        el.props.setColorArgb("outlineColor", {0, 220, 255, 220}, "crgba", "2_typography");
        el.props.setVec2("shadowOffset", {0.0f, 0.0f}, -40.0f, 40.0f, "2_typography");
        el.props.setColorArgb("color", {220, 250, 255, 255}, "crgba", "appearance");
        el.props.setFloat("hdrIntensity", 2.6f, 0.0f, 16.0f, "appearance");
      });
      applyTextPreset("Bold Outline", [&]() {
        el.props.setString("fontWeight", "Black", "sel Default Light Regular SemiBold Bold Black", "2_typography");
        el.props.setFloat("letterSpacing", 0.5f, -10.0f, 40.0f, "2_typography");
        el.props.setFloat("outlineWidth", 4.0f, 0.0f, 12.0f, "2_typography");
        el.props.setColorArgb("outlineColor", {10, 10, 15, 255}, "crgba", "2_typography");
        el.props.setVec2("shadowOffset", {3.0f, 4.0f}, -40.0f, 40.0f, "2_typography");
        el.props.setColorArgb("shadowColor", {0, 0, 0, 210}, "crgba", "2_typography");
        el.props.setFloat("hdrIntensity", 1.1f, 0.0f, 16.0f, "appearance");
      });
      applyTextPreset("Cinema Wide", [&]() {
        el.props.setString("fontWeight", "Light", "sel Default Light Regular SemiBold Bold Black", "2_typography");
        el.props.setFloat("letterSpacing", 8.0f, -10.0f, 40.0f, "2_typography");
        el.props.setFloat("lineSpacing", 1.25f, 0.6f, 2.5f, "2_typography");
        el.props.setFloat("outlineWidth", 0.0f, 0.0f, 12.0f, "2_typography");
        el.props.setVec2("shadowOffset", {0.0f, 2.0f}, -40.0f, 40.0f, "2_typography");
        el.props.setColorArgb("shadowColor", {0, 0, 0, 160}, "crgba", "2_typography");
        el.props.setFloat("hdrIntensity", 1.2f, 0.0f, 16.0f, "appearance");
      });
    } else if (el.type == iota::model::ElementType::ShakeEffect) {
      ImGui::TextDisabled("Sapphire S_Shake Parity (Target: composition:0 shakes full canvas below)");
      const auto defShake = iota::model::createDefaultElement(iota::model::ElementType::ShakeEffect);
      auto resetShakeToNeutral = [&]() {
        auto& items = el.props.items();
        auto isMotionOrChannelGroup = [](const std::string& g) {
          return g.rfind("2_", 0) == 0 || g.rfind("3_", 0) == 0 ||
                 g.rfind("4_", 0) == 0 || g.rfind("5_", 0) == 0;
        };
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [&](const auto& it) {
                                     return isMotionOrChannelGroup(it.entry.groupTag);
                                   }),
                    items.end());
        for (const auto& defItem : defShake.props.items()) {
          if (isMotionOrChannelGroup(defItem.entry.groupTag)) {
            if (!el.props.contains(defItem.key)) {
              items.push_back(defItem);
            }
          } else if (!el.props.contains(defItem.key)) {
            items.push_back(defItem);
          }
        }
      };
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Presets:");
      const float maxWrapX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
      auto applyShakePreset = [&](const char* label, const auto& fn) {
        const float btnW = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW <= maxWrapX) {
          ImGui::SameLine();
        }
        if (ImGui::SmallButton(label)) {
          resetShakeToNeutral();
          fn();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = std::string("Apply Shake Preset: ") + label;
        }
      };
      applyShakePreset("Cinematic Ambient", [&]() {
        el.props.setString("style", "Normal", "sel Normal Twitchy Jumpy", "2_shakeMaster");
        el.props.setFloat("amplitude", 0.24f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 0.8f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setFloat("phase", 1.0f, -100.0f, 100.0f, "2_shakeMaster");
        el.props.setFloat("zDist", 1.0f, 0.15f, 3.0f, "2_shakeMaster");
        el.props.setInt("octaves", 3, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.075f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("xRandFreq", 1.0f, 0.1f, 5.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.083f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandFreq", 1.0f, 0.1f, 5.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.0f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 3.2f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("tiltRandFreq", 0.65f, 0.1f, 5.0f, "3_axes");
        el.props.setFloat("tiltWaveAmp", 2.2f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("tiltWaveFreq", 0.38f, 0.1f, 5.0f, "3_axes");
        el.props.setFloat("tiltPhase", 2.6f, -20.0f, 20.0f, "3_axes");
        el.props.setBool("motionBlur", false, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 1.0f, 0.0f, 4.0f, "5_motionAndCrop");
      });
      applyShakePreset("Handheld Drift", [&]() {
        el.props.setFloat("amplitude", 0.25f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 1.8f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setInt("octaves", 2, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.12f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.10f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.04f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 2.0f, 0.0f, 45.0f, "3_axes");
        el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 0.50f, 0.0f, 4.0f, "5_motionAndCrop");
      });
      applyShakePreset("Bass Impact", [&]() {
        el.props.setFloat("amplitude", 0.05f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"SoundKeys1", 1.6f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 9.0f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setInt("octaves", 4, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.20f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.18f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.12f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 5.0f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("twitchAmp", 0.35f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("redAmp", 1.12f, 0.0f, 3.0f, "4_channels");
        el.props.setFloat("blueAmp", 0.88f, 0.0f, 3.0f, "4_channels");
        el.props.setFloat("redPhase", 0.015f, -10.0f, 10.0f, "4_channels");
        el.props.setFloat("bluePhase", -0.015f, -10.0f, 10.0f, "4_channels");
        el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 1.2f, 0.0f, 4.0f, "5_motionAndCrop");
      });
      applyShakePreset("Twitchy Burst", [&]() {
        el.props.setString("style", "Twitchy", "sel Normal Twitchy Jumpy", "2_shakeMaster");
        el.props.setFloat("stillness", 0.70f, 0.0f, 1.0f, "2_shakeMaster");
        el.props.setFloat("twitchFreq", 2.0f, 0.05f, 20.0f, "2_shakeMaster");
        el.props.setFloat("amplitude", 0.55f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 12.0f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setInt("octaves", 4, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.22f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.18f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.10f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 5.5f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("twitchAmp", 0.45f, 0.0f, 1.0f, "3_axes");
        el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 1.1f, 0.0f, 4.0f, "5_motionAndCrop");
        el.props.setInt("blurSamples", 20, 4, 48, "5_motionAndCrop");
      });
      applyShakePreset("Jumpy Strobe", [&]() {
        el.props.setString("style", "Jumpy", "sel Normal Twitchy Jumpy", "2_shakeMaster");
        el.props.setFloat("drift", 0.25f, 0.0f, 1.0f, "2_shakeMaster");
        el.props.setFloat("centerBias", 1.5f, 0.0f, 10.0f, "2_shakeMaster");
        el.props.setFloat("amplitude", 0.50f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"Nothing", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 5.0f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setInt("octaves", 2, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.20f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.15f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.12f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 4.0f, 0.0f, 45.0f, "3_axes");
        el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 0.85f, 0.0f, 4.0f, "5_motionAndCrop");
      });
      applyShakePreset("Z-Pump Bounce", [&]() {
        el.props.setFloat("amplitude", 0.85f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"SoundKeys1", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 4.0f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setInt("octaves", 2, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.06f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.06f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.15f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zWaveAmp", 0.28f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zWaveFreq", 1.0f, 0.1f, 5.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 0.0f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("tiltWaveAmp", 2.5f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("tiltWaveFreq", 0.5f, 0.1f, 5.0f, "3_axes");
        el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 1.0f, 0.0f, 4.0f, "5_motionAndCrop");
      });
      applyShakePreset("RGB Glitch Twitch", [&]() {
        el.props.setString("style", "Twitchy", "sel Normal Twitchy Jumpy", "2_shakeMaster");
        el.props.setFloat("stillness", 0.55f, 0.0f, 1.0f, "2_shakeMaster");
        el.props.setFloat("twitchFreq", 3.0f, 0.05f, 20.0f, "2_shakeMaster");
        el.props.setFloat("amplitude", 0.55f, 0.0f, 5.0f, "2_shakeMaster");
        el.props.setMVar("measureAmplitude", iota::model::MVariableFloat{{{"Beat", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_shakeMaster");
        el.props.setFloat("frequency", 16.0f, 0.05f, 30.0f, "2_shakeMaster");
        el.props.setInt("octaves", 5, 1, 10, "2_shakeMaster");
        el.props.setFloat("xRandAmp", 0.22f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("yRandAmp", 0.16f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("zRandAmp", 0.10f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("tiltRandAmp", 4.5f, 0.0f, 45.0f, "3_axes");
        el.props.setFloat("twitchAmp", 0.85f, 0.0f, 1.0f, "3_axes");
        el.props.setFloat("redAmp", 1.35f, 0.0f, 3.0f, "4_channels");
        el.props.setFloat("greenAmp", 1.0f, 0.0f, 3.0f, "4_channels");
        el.props.setFloat("blueAmp", 0.70f, 0.0f, 3.0f, "4_channels");
        el.props.setFloat("redPhase", 0.05f, -10.0f, 10.0f, "4_channels");
        el.props.setFloat("bluePhase", -0.05f, -10.0f, 10.0f, "4_channels");
        el.props.setFloat("rgbRandomness", 0.55f, 0.0f, 2.0f, "4_channels");
        el.props.setFloat("rgbFrequency", 8.0f, 0.05f, 30.0f, "4_channels");
        el.props.setBool("motionBlur", true, "5_motionAndCrop", "b");
        el.props.setFloat("moBlurLength", 0.80f, 0.0f, 4.0f, "5_motionAndCrop");
      });
    } else if (el.type == iota::model::ElementType::TwitchEffect) {
      ImGui::TextDisabled("Video Copilot Twitch-style Multi-Operator Audio Glitch (Target: composition:0)");
      const auto defTwitch = iota::model::createDefaultElement(iota::model::ElementType::TwitchEffect);
      auto resetTwitchToNeutral = [&]() {
        auto& items = el.props.items();
        auto isTwitchGroup = [](const std::string& g) {
          return g.rfind("2_", 0) == 0 || g.rfind("3_", 0) == 0 ||
                 g.rfind("4_", 0) == 0 || g.rfind("5_", 0) == 0 ||
                 g.rfind("6_", 0) == 0;
        };
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [&](const auto& it) { return isTwitchGroup(it.entry.groupTag); }),
                    items.end());
        for (const auto& defItem : defTwitch.props.items()) {
          if (isTwitchGroup(defItem.entry.groupTag) || !el.props.contains(defItem.key)) {
            if (!el.props.contains(defItem.key)) {
              items.push_back(defItem);
            }
          }
        }
      };
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Presets:");
      const float maxWrapX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
      auto applyTwitchPreset = [&](const char* label, const auto& fn) {
        const float btnW = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW <= maxWrapX) {
          ImGui::SameLine();
        }
        if (ImGui::SmallButton(label)) {
          resetTwitchToNeutral();
          fn();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = std::string("Apply Twitch Preset: ") + label;
        }
      };
      applyTwitchPreset("R1 Smooth Slide Up", [&]() {
        el.props.setFloat("amount", 0.0f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"SoundKeys1", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setString("twitchMode", "Direct", "sel Direct Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setBool("motionBlur", true, "2_twitchMaster", "b");
        el.props.setFloat("moBlurLength", 1.0f, 0.0f, 4.0f, "2_twitchMaster");
        el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
        el.props.setBool("enableScale", true, "3_twitchEnable", "b");
        el.props.setBool("enableLight", false, "3_twitchEnable", "b");
        el.props.setBool("enableColor", false, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", false, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", false, "3_twitchEnable", "b");
        el.props.setString("slideDirection", "Up", "sel Both Horizontal Vertical Diagonal Up Down Left Right CustomAngle", "4_twitchSlideScale");
        el.props.setFloat("slideAmount", 0.25f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("slideRandomness", 0.0f, 0.0f, 1.0f, "4_twitchSlideScale");
        el.props.setFloat("slideRgbSplit", 0.25f, 0.0f, 2.0f, "4_twitchSlideScale");
        el.props.setFloat("scaleAmount", 0.12f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setString("scaleDirection", "ZoomIn", "sel ZoomIn ZoomOut Both", "4_twitchSlideScale");
        el.props.setFloat("scaleRotation", 0.0f, 0.0f, 45.0f, "4_twitchSlideScale");
        el.props.setFloat("scaleRandomness", 0.0f, 0.0f, 1.0f, "4_twitchSlideScale");
      });
      applyTwitchPreset("Multi-Band (R1/R2/R3)", [&]() {
        el.props.setFloat("amount", 0.0f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"Nothing", 0.0f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setString("twitchMode", "Random", "sel Direct Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setFloat("threshold", 0.30f, 0.0f, 0.95f, "2_twitchMaster");
        el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
        el.props.setBool("enableScale", true, "3_twitchEnable", "b");
        el.props.setBool("enableLight", true, "3_twitchEnable", "b");
        el.props.setBool("enableColor", false, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", true, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", true, "3_twitchEnable", "b");
        el.props.setMVar("measureSlide", iota::model::MVariableFloat{{{"SoundKeys1", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "4_twitchSlideScale");
        el.props.setString("slideDirection", "Up", "sel Both Horizontal Vertical Diagonal Up Down Left Right CustomAngle", "4_twitchSlideScale");
        el.props.setFloat("slideAmount", 0.22f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("slideRandomness", 0.15f, 0.0f, 1.0f, "4_twitchSlideScale");
        el.props.setFloat("slideRgbSplit", 0.35f, 0.0f, 2.0f, "4_twitchSlideScale");
        el.props.setMVar("measureScale", iota::model::MVariableFloat{{{"SoundKeys1", 1.0f, 0.0f}}}, "mvarf 0.0 5.0", "4_twitchSlideScale");
        el.props.setFloat("scaleAmount", 0.16f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setString("scaleDirection", "ZoomIn", "sel ZoomIn ZoomOut Both", "4_twitchSlideScale");
        el.props.setFloat("scaleRotation", 0.0f, 0.0f, 45.0f, "4_twitchSlideScale");
        el.props.setFloat("scaleRandomness", 0.10f, 0.0f, 1.0f, "4_twitchSlideScale");
        el.props.setMVar("measureLight", iota::model::MVariableFloat{{{"SoundKeys2", 1.20f, 0.0f}}}, "mvarf 0.0 5.0", "5_twitchLightColor");
        el.props.setFloat("lightAmount", 0.75f, 0.0f, 3.0f, "5_twitchLightColor");
        el.props.setString("lightBehavior", "Brighten", "sel Brighten Darken Both", "5_twitchLightColor");
        el.props.setFloat("lightRandomness", 0.25f, 0.0f, 1.0f, "5_twitchLightColor");
        el.props.setMVar("measureSlice", iota::model::MVariableFloat{{{"SoundKeys3", 1.30f, 0.0f}}}, "mvarf 0.0 5.0", "6_twitchBlurSlice");
        el.props.setFloat("sliceAmount", 0.30f, 0.0f, 1.0f, "6_twitchBlurSlice");
        el.props.setInt("sliceCount", 22, 2, 96, "6_twitchBlurSlice");
        el.props.setFloat("sliceRandomness", 0.50f, 0.0f, 1.0f, "6_twitchBlurSlice");
      });
      applyTwitchPreset("SoundKeys Bass Glitch", [&]() {
        el.props.setFloat("amount", 0.0f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"SoundKeys1", 1.55f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setFloat("speed", 14.0f, 0.1f, 60.0f, "2_twitchMaster");
        el.props.setString("twitchMode", "Random", "sel Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setFloat("threshold", 0.40f, 0.0f, 0.95f, "2_twitchMaster");
        el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
        el.props.setBool("enableScale", true, "3_twitchEnable", "b");
        el.props.setBool("enableLight", true, "3_twitchEnable", "b");
        el.props.setBool("enableColor", false, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", true, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", false, "3_twitchEnable", "b");
        el.props.setFloat("slideAmount", 0.25f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("slideRgbSplit", 0.45f, 0.0f, 2.0f, "4_twitchSlideScale");
        el.props.setFloat("scaleAmount", 0.22f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("lightAmount", 0.65f, 0.0f, 3.0f, "5_twitchLightColor");
      });
      applyTwitchPreset("Strobe Impact", [&]() {
        el.props.setFloat("amount", 0.0f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"Beat", 1.85f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setFloat("speed", 18.0f, 0.1f, 60.0f, "2_twitchMaster");
        el.props.setString("twitchMode", "Pulse", "sel Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setFloat("threshold", 0.25f, 0.0f, 0.95f, "2_twitchMaster");
        el.props.setBool("enableSlide", false, "3_twitchEnable", "b");
        el.props.setBool("enableScale", true, "3_twitchEnable", "b");
        el.props.setBool("enableLight", true, "3_twitchEnable", "b");
        el.props.setBool("enableColor", false, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", true, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", false, "3_twitchEnable", "b");
        el.props.setFloat("scaleAmount", 0.28f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setString("scaleDirection", "ZoomIn", "sel ZoomIn ZoomOut Both", "4_twitchSlideScale");
        el.props.setFloat("scaleRotation", 2.0f, 0.0f, 45.0f, "4_twitchSlideScale");
        el.props.setFloat("lightAmount", 1.20f, 0.0f, 3.0f, "5_twitchLightColor");
        el.props.setString("lightBehavior", "Both", "sel Brighten Darken Both", "5_twitchLightColor");
        el.props.setString("blurDirection", "RadialZoom", "sel Directional RadialZoom Isotropic", "6_twitchBlurSlice");
        el.props.setFloat("blurAmount", 0.50f, 0.0f, 1.5f, "6_twitchBlurSlice");
      });
      applyTwitchPreset("Cyberpunk Slice", [&]() {
        el.props.setFloat("amount", 0.25f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"SoundKeys1", 1.40f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setFloat("speed", 16.0f, 0.1f, 60.0f, "2_twitchMaster");
        el.props.setString("twitchMode", "Stutter", "sel Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setFloat("threshold", 0.45f, 0.0f, 0.95f, "2_twitchMaster");
        el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
        el.props.setBool("enableScale", false, "3_twitchEnable", "b");
        el.props.setBool("enableLight", true, "3_twitchEnable", "b");
        el.props.setBool("enableColor", true, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", false, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", true, "3_twitchEnable", "b");
        el.props.setFloat("slideAmount", 0.18f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setString("slideDirection", "Horizontal", "sel Both Horizontal Vertical Diagonal", "4_twitchSlideScale");
        el.props.setFloat("slideRgbSplit", 0.65f, 0.0f, 2.0f, "4_twitchSlideScale");
        el.props.setFloat("colorAmount", 0.65f, 0.0f, 1.0f, "5_twitchLightColor");
        el.props.setString("colorMode", "ChannelSwap", "sel HueShift Tint Invert ChannelSwap", "5_twitchLightColor");
        el.props.setFloat("sliceAmount", 0.42f, 0.0f, 1.0f, "6_twitchBlurSlice");
        el.props.setInt("sliceCount", 24, 2, 96, "6_twitchBlurSlice");
        el.props.setFloat("sliceRgbSplit", 0.75f, 0.0f, 2.0f, "6_twitchBlurSlice");
      });
      applyTwitchPreset("VHS Slip", [&]() {
        el.props.setFloat("amount", 0.35f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"SoundKeys1", 0.85f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setFloat("speed", 9.0f, 0.1f, 60.0f, "2_twitchMaster");
        el.props.setString("twitchMode", "Random", "sel Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setFloat("threshold", 0.52f, 0.0f, 0.95f, "2_twitchMaster");
        el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
        el.props.setBool("enableScale", false, "3_twitchEnable", "b");
        el.props.setBool("enableLight", false, "3_twitchEnable", "b");
        el.props.setBool("enableColor", true, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", true, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", true, "3_twitchEnable", "b");
        el.props.setString("slideDirection", "Horizontal", "sel Both Horizontal Vertical Diagonal", "4_twitchSlideScale");
        el.props.setFloat("slideAmount", 0.24f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("slideRgbSplit", 0.55f, 0.0f, 2.0f, "4_twitchSlideScale");
        el.props.setString("colorMode", "HueShift", "sel HueShift Tint Invert ChannelSwap", "5_twitchLightColor");
        el.props.setFloat("colorAmount", 0.35f, 0.0f, 1.0f, "5_twitchLightColor");
        el.props.setFloat("blurAmount", 0.28f, 0.0f, 1.5f, "6_twitchBlurSlice");
        el.props.setFloat("sliceAmount", 0.28f, 0.0f, 1.0f, "6_twitchBlurSlice");
        el.props.setInt("sliceCount", 36, 2, 96, "6_twitchBlurSlice");
      });
      applyTwitchPreset("Subtle Kinetic", [&]() {
        el.props.setFloat("amount", 0.20f, 0.0f, 5.0f, "2_twitchMaster");
        el.props.setMVar("measureAmount", iota::model::MVariableFloat{{{"SoundKeys1", 0.55f, 0.0f}}}, "mvarf 0.0 5.0", "2_twitchMaster");
        el.props.setFloat("speed", 6.0f, 0.1f, 60.0f, "2_twitchMaster");
        el.props.setString("twitchMode", "Smooth", "sel Random Pulse Stutter Smooth", "2_twitchMaster");
        el.props.setFloat("threshold", 0.35f, 0.0f, 0.95f, "2_twitchMaster");
        el.props.setBool("enableSlide", true, "3_twitchEnable", "b");
        el.props.setBool("enableScale", true, "3_twitchEnable", "b");
        el.props.setBool("enableLight", true, "3_twitchEnable", "b");
        el.props.setBool("enableColor", false, "3_twitchEnable", "b");
        el.props.setBool("enableBlur", false, "3_twitchEnable", "b");
        el.props.setBool("enableSlice", false, "3_twitchEnable", "b");
        el.props.setFloat("slideAmount", 0.10f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("slideRgbSplit", 0.15f, 0.0f, 2.0f, "4_twitchSlideScale");
        el.props.setFloat("scaleAmount", 0.12f, 0.0f, 1.5f, "4_twitchSlideScale");
        el.props.setFloat("scaleRotation", 1.5f, 0.0f, 45.0f, "4_twitchSlideScale");
        el.props.setFloat("lightAmount", 0.25f, 0.0f, 3.0f, "5_twitchLightColor");
      });
    }

    iota::model::ensureLayerOpacityProperty(el);
    if (el.type == iota::model::ElementType::CustomShader) {
      auto resolveShaderSrc = [&](const std::string& rawSrc) -> std::string {
        std::string_view sv = rawSrc;
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
        if (sv.rfind("local:", 0) == 0) {
          const auto it = project_.localAssets.find(std::string(sv.substr(6)));
          if (it != project_.localAssets.end()) {
            return std::string(reinterpret_cast<const char*>(it->second.data()), it->second.size());
          }
          return {};
        }
        return std::string(sv);
      };
      auto mergedParams =
          iota::engine::parseShaderParamAnnotations(resolveShaderSrc(el.props.getString("shaderFragment")));
      for (auto& vp : iota::engine::parseShaderParamAnnotations(resolveShaderSrc(el.props.getString("shaderVertex")))) {
        bool dup = false;
        for (const auto& fp : mergedParams) {
          if (fp.name == vp.name) {
            dup = true;
            break;
          }
        }
        if (!dup) mergedParams.push_back(std::move(vp));
      }
      if (!mergedParams.empty()) {
        iota::engine::syncShaderParamsToElementProps(el, mergedParams);
      }
    }

    if (el.type == iota::model::ElementType::Video) {
      ImGui::Spacing();
      ImGui::TextUnformatted("Video Media");
      const std::string curVideoPath = el.props.getString("videoPath");
      const bool isLocalVideo = (curVideoPath.rfind("local:", 0) == 0);
      const auto resolvedDisk =
          (!curVideoPath.empty() && !isLocalVideo)
              ? iota::core::resolvePortableMediaPath(curVideoPath, currentProjectPath_)
              : std::nullopt;
      const auto vStatus = renderer_.queryVideoLayerStatus(el.runtimeId());

      if (ImGui::Button("Browse / Relink Video...")) {
        if (window_) {
          static constexpr platform::FileDialogFilter kVideoFilters[] = {
              {"Videos (*.mp4;*.m4v;*.mov;*.webm;*.mkv;*.avi)", "mp4;m4v;mov;webm;mkv;avi"},
              {"All Files (*.*)", "*"},
          };
          const int compIdx = selectedCompIdx_;
          const int elemIdx = selectedElemIdx_;
          platform::requestOpenFile(
              window_,
              "Select Video File",
              kVideoFilters,
              [this, compIdx, elemIdx](std::filesystem::path chosen) {
                if (compIdx < 0 || compIdx >= static_cast<int>(project_.compositions.size())) return;
                auto& elems = project_.compositions[static_cast<size_t>(compIdx)].elements;
                if (elemIdx < 0 || elemIdx >= static_cast<int>(elems.size())) return;
                const std::string chosenUtf8 = iota::core::pathToUtf8(chosen);
                const std::string stored = currentProjectPath_.empty()
                                               ? chosenUtf8
                                               : iota::core::makePortableMediaPath(chosenUtf8, currentProjectPath_);
                elems[static_cast<size_t>(elemIdx)].props.setString("videoPath", stored, "asset", "1_video");
                renderer_.invalidateLocalAssets();
                pushUndoState("Set Video Source");
                statusBanner_ = "Linked video " + iota::core::pathFilenameUtf8(chosen);
              });
        }
      }

      std::error_code szEc;
      const uintmax_t diskSize =
          resolvedDisk ? std::filesystem::file_size(*resolvedDisk, szEc) : 0u;
      const bool canEmbed =
          resolvedDisk.has_value() && !szEc && diskSize > 0u && diskSize <= (12ull * 1024ull * 1024ull);
      ImGui::SameLine();
      ImGui::BeginDisabled(!canEmbed);
      if (ImGui::Button("Embed Clip (<=12MB)")) {
        auto bytes = readAllBytes(*resolvedDisk);
        if (!bytes.empty()) {
          const std::string fname = iota::core::pathFilenameUtf8(*resolvedDisk);
          project_.localAssets[fname] = std::move(bytes);
          el.props.setString("videoPath", "local:" + fname, "asset", "1_video");
          renderer_.invalidateLocalAssets();
          pushUndoState("Embed Video Clip");
          statusBanner_ = "Embedded video local:" + fname;
        }
      }
      ImGui::EndDisabled();
      if (!canEmbed && resolvedDisk.has_value() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("External clips <= 12 MB can be embedded directly inside .iota project archives.");
      }

      const bool canUseAudio = resolvedDisk.has_value() && (!vStatus || vStatus->hasAudio);
      ImGui::BeginDisabled(!canUseAudio);
      if (ImGui::Button("Use Video Audio as Main Track")) {
        std::string audioErr;
        if (audio_.loadFile(*resolvedDisk, &audioErr)) {
          const std::string diskUtf8 = iota::core::pathToUtf8(*resolvedDisk);
          project_.metadata.audioPath = currentProjectPath_.empty()
                                            ? diskUtf8
                                            : iota::core::makePortableMediaPath(diskUtf8, currentProjectPath_);
          playAccumTimeSec_ = 0.0;
          audio_.pause();
          renderer_.resetSimulation();
          pushUndoState("Use Video Audio Track");
          statusBanner_ = "Loaded audio from " + iota::core::pathFilenameUtf8(*resolvedDisk);
        } else {
          statusBanner_ = audioErr.empty() ? "No usable audio stream in video" : audioErr;
        }
      }
      ImGui::EndDisabled();

      if (curVideoPath.empty()) {
        ImGui::TextDisabled("Source: (none)");
      } else if (vStatus && vStatus->offline) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
                           "MEDIA OFFLINE: %s",
                           vStatus->error.c_str());
      } else if (vStatus && vStatus->open) {
        ImGui::TextDisabled("%dx%d @ %.2f fps  |  %.2fs  |  %s%s",
                            vStatus->width,
                            vStatus->height,
                            vStatus->fps,
                            vStatus->durationSec,
                            vStatus->codecName.c_str(),
                            vStatus->hasAlpha ? " [Alpha]" : "");
      }
    }

    ImGui::Separator();

    const bool layerSupportsEffects =
        (el.type != iota::model::ElementType::AudioProvider &&
         el.type != iota::model::ElementType::SoundKeys &&
         el.type != iota::model::ElementType::Null);
    if (layerSupportsEffects) {
      drawInlineEffectStack("Effect Controls", "##layer_add_fx_popup", "Layer", el.effects, 60000, false);
      ImGui::Separator();
    }

    renderPropertyBagInspector(el.props, el.type, actions);

    if (actions.requestLocalAssetImport && !actions.assetTargetPropName.empty() && window_) {
      static constexpr platform::FileDialogFilter kFilters[] = {
          {"Images (*.png;*.jpg;*.jpeg;*.bmp)", "png;jpg;jpeg;bmp"},
          {"All Files (*.*)", "*"},
      };
      const int compIdx = selectedCompIdx_;
      const int elemIdx = selectedElemIdx_;
      const std::string propName = actions.assetTargetPropName;
      platform::requestOpenFile(window_, "Import Image Asset into Preset", kFilters,
          [this, compIdx, elemIdx, propName](std::filesystem::path chosen) {
            if (compIdx < 0 || compIdx >= static_cast<int>(project_.compositions.size())) return;
            auto& elems = project_.compositions[static_cast<size_t>(compIdx)].elements;
            if (elemIdx < 0 || elemIdx >= static_cast<int>(elems.size())) return;
            auto bytes = readAllBytes(chosen);
            if (bytes.empty()) return;
            const std::string fname = iota::core::pathFilenameUtf8(chosen);
            project_.localAssets[fname] = std::move(bytes);
            elems[static_cast<size_t>(elemIdx)].props.setString(propName, "local:" + fname, "img", "1_image");
            renderer_.invalidateLocalAssets();
            pushUndoState("Import Local Asset");
            statusBanner_ = "Bundled asset local:" + fname;
          });
    }

    if (actions.requestLocalFontImport && !actions.assetTargetPropName.empty() && window_) {
      static constexpr platform::FileDialogFilter kFilters[] = {
          {"Fonts (*.ttf;*.otf;*.ttc)", "ttf;otf;ttc"},
          {"All Files (*.*)", "*"},
      };
      const int compIdx = selectedCompIdx_;
      const int elemIdx = selectedElemIdx_;
      const std::string propName = actions.assetTargetPropName;
      platform::requestOpenFile(window_, "Import TrueType / OpenType Font", kFilters,
          [this, compIdx, elemIdx, propName](std::filesystem::path chosen) {
            if (compIdx < 0 || compIdx >= static_cast<int>(project_.compositions.size())) return;
            auto& elems = project_.compositions[static_cast<size_t>(compIdx)].elements;
            if (elemIdx < 0 || elemIdx >= static_cast<int>(elems.size())) return;
            auto bytes = readAllBytes(chosen);
            if (bytes.empty()) return;
            const std::string fname = iota::core::pathFilenameUtf8(chosen);
            project_.localAssets[fname] = std::move(bytes);
            elems[static_cast<size_t>(elemIdx)].props.setString(propName, "local:" + fname, "passet", "appearance");
            renderer_.invalidateLocalAssets();
            pushUndoState("Import Custom Font");
            statusBanner_ = "Bundled font local:" + fname;
          });
    }

    if (actions.requestLocalShaderImport && !actions.assetTargetPropName.empty() && window_) {
      static constexpr platform::FileDialogFilter kFilters[] = {
          {"Shaders (*.glsl;*.frag;*.vert;*.fsh;*.vsh;*.fs;*.vs)", "glsl;frag;vert;fsh;vsh;fs;vs"},
          {"All Files (*.*)", "*"},
      };
      const int compIdx = selectedCompIdx_;
      const int elemIdx = selectedElemIdx_;
      const std::string propName = actions.assetTargetPropName;
      platform::requestOpenFile(window_, "Import GLSL Shader Asset into Project", kFilters,
          [this, compIdx, elemIdx, propName](std::filesystem::path chosen) {
            if (compIdx < 0 || compIdx >= static_cast<int>(project_.compositions.size())) return;
            auto& elems = project_.compositions[static_cast<size_t>(compIdx)].elements;
            if (elemIdx < 0 || elemIdx >= static_cast<int>(elems.size())) return;
            auto bytes = readAllBytes(chosen);
            if (bytes.empty()) return;
            const std::string fname = iota::core::pathFilenameUtf8(chosen);
            project_.localAssets[fname] = std::move(bytes);
            elems[static_cast<size_t>(elemIdx)].props.setString(propName, "local:" + fname, "etxt", "shader");
            renderer_.invalidateLocalAssets();
            pushUndoState("Import Shader Asset");
            statusBanner_ = "Bundled shader local:" + fname;
          });
    }

    if (actions.requestOpenShaderEditor && !actions.editShaderTargetProp.empty()) {
      std::string curVal = el.props.getString(actions.editShaderTargetProp, "");
      while (!curVal.empty() && std::isspace(static_cast<unsigned char>(curVal.front()))) curVal.erase(curVal.begin());
      while (!curVal.empty() && std::isspace(static_cast<unsigned char>(curVal.back()))) curVal.pop_back();
      if (curVal.rfind("local:", 0) == 0) {
        const std::string fname = curVal.substr(6);
        if (project_.localAssets.find(fname) != project_.localAssets.end()) {
          openShaderInEditor(fname);
        } else {
          statusBanner_ = "Shader asset not found: " + curVal;
        }
      } else {
        const bool isVert = (actions.editShaderTargetProp == "shaderVertex");
        const std::string base = isVert ? "custom_vert" : "custom_frag";
        const std::string ext = isVert ? ".vert" : ".glsl";
        std::string fname = base + ext;
        for (int idx = 2; project_.localAssets.find(fname) != project_.localAssets.end(); ++idx) {
          fname = base + "_" + std::to_string(idx) + ext;
        }
        std::string seedSrc = curVal;
        if (seedSrc.empty()) {
          seedSrc = isVert
                        ? "#version 450 core\n"
                          "layout(location = 0) in vec3 a_pos;\n"
                          "layout(location = 1) in vec4 a_color;\n"
                          "layout(location = 2) in vec2 a_uv;\n"
                          "uniform mat4 u_projView;\n"
                          "out vec4 v_color;\n"
                          "out vec2 v_uv;\n"
                          "void main() {\n"
                          "  v_color = a_color;\n"
                          "  v_uv = a_uv;\n"
                          "  gl_Position = u_projView * vec4(a_pos, 1.0);\n"
                          "}\n"
                        : "#version 450 core\n"
                          "in vec2 v_uv;\n"
                          "in vec4 v_color;\n"
                          "out vec4 iota_FragColor;\n"
                          "uniform sampler2D u_texture;\n"
                          "uniform float u_time;\n"
                          "uniform vec2 u_resolution;\n"
                          "uniform float u_beat;\n"
                          "uniform vec4 u_soundKeys;\n"
                          "void main() {\n"
                          "  iota_FragColor = texture(u_texture, v_uv) * v_color;\n"
                          "}\n";
        }
        project_.localAssets[fname] = std::vector<uint8_t>(seedSrc.begin(), seedSrc.end());
        el.props.setString(actions.editShaderTargetProp, "local:" + fname, "etxt", "shader");
        pushUndoState("Extract Shader to Asset");
        openShaderInEditor(fname);
        statusBanner_ = "Opened local:" + fname + " in Shader Editor";
      }
    }
  } else {
    ImGui::TextWrapped("Composition %d: %s", selectedCompIdx_, comp.displayName.c_str());
    char compNameBuf[256]{};
    std::snprintf(compNameBuf, sizeof(compNameBuf), "%s", comp.displayName.c_str());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Composition Name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##CompName", compNameBuf, sizeof(compNameBuf))) {
      comp.displayName = iota::core::sanitizeUtf8(compNameBuf);
      actions.modified = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      actions.undoSnapshotNeeded = true;
      actions.editLabel = "Rename Composition";
    }
    {
      int envIdx = (comp.environmentMode == "Cubemap360") ? 1 : 0;
      static constexpr const char* kEnvChoices[] = {"2D Framebuffer", "360° Cubemap"};
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Render Space");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(160.0f);
      if (ImGui::Combo("##CompEnvMode", &envIdx, kEnvChoices, 2)) {
        comp.environmentMode = (envIdx == 1) ? "Cubemap360" : "2D";
        actions.modified = true;
        actions.undoSnapshotNeeded = true;
        actions.editLabel = "Change Composition Render Space";
      }
      if (comp.environmentMode == "Cubemap360") {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(85.0f);
        int fsz = std::clamp(comp.cubemapFaceSize, 128, 2048);
        if (ImGui::InputInt("px##CompCmSz", &fsz, 0, 0)) {
          comp.cubemapFaceSize = std::clamp(fsz, 128, 2048);
          actions.modified = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Resize Cubemap Face";
        }
      }
    }
    if (selectedCompIdx_ == 0) {
      ImGui::TextDisabled("Pipeline: %s | Bloom: %s",
                          frameStats_.hdrPipelineActive ? "HDR16F Float" : "SDR8",
                          frameStats_.bloomActive ? "ON" : "OFF");
      auto ensureHdrProps = [&]() {
        const auto defComp = iota::model::createDefaultComposition(0);
        for (const auto& defItem : defComp.props.items()) {
          if (defItem.entry.groupTag == "3_hdrPost" && !comp.props.contains(defItem.key)) {
            comp.props.items().push_back(defItem);
          }
        }
      };
      if (!comp.props.contains("hdrPipeline")) {
        if (ImGui::SmallButton("Enable HDR & Bloom Controls")) {
          ensureHdrProps();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = "Enable HDR & Bloom Controls";
        }
      }
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("HDR Presets:");
      const float maxWrapX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
      auto applyHdrPreset = [&](const char* label, const auto& fn) {
        const float btnW = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW <= maxWrapX) {
          ImGui::SameLine();
        }
        if (ImGui::SmallButton(label)) {
          ensureHdrProps();
          fn();
          actions.modified = true;
          actions.undoSnapshotNeeded = true;
          actions.editLabel = std::string("Apply HDR Preset: ") + label;
        }
      };
      applyHdrPreset("Clean SDR", [&]() {
        comp.props.setBool("hdrPipeline", false, "3_hdrPost", "b");
        comp.props.setString("tonemapMode", "None", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
        comp.props.setBool("bloomEnabled", false, "3_hdrPost", "b");
        comp.props.setFloat("exposureEv", 0.0f, -4.0f, 4.0f, "3_hdrPost");
        comp.props.setFloat("contrast", 1.0f, 0.5f, 2.0f, "3_hdrPost");
        comp.props.setFloat("saturation", 1.0f, 0.0f, 2.0f, "3_hdrPost");
        comp.props.setFloat("gamma", 1.0f, 0.4f, 2.5f, "3_hdrPost");
        comp.props.setFloat("vignette", 0.0f, 0.0f, 1.0f, "3_hdrPost");
      });
      applyHdrPreset("ACES Cinema", [&]() {
        comp.props.setBool("hdrPipeline", true, "3_hdrPost", "b");
        comp.props.setString("tonemapMode", "ACES", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
        comp.props.setBool("bloomEnabled", true, "3_hdrPost", "b");
        comp.props.setFloat("bloomThreshold", 0.85f, 0.0f, 5.0f, "3_hdrPost");
        comp.props.setFloat("bloomSoftKnee", 0.55f, 0.0f, 1.0f, "3_hdrPost");
        comp.props.setFloat("bloomIntensity", 0.55f, 0.0f, 4.0f, "3_hdrPost");
        comp.props.setFloat("bloomRadius", 0.72f, 0.10f, 0.98f, "3_hdrPost");
        comp.props.setFloat("bloomAnamorphic", 0.0f, 0.0f, 1.0f, "3_hdrPost");
        comp.props.setFloat("contrast", 1.04f, 0.5f, 2.0f, "3_hdrPost");
        comp.props.setFloat("vignette", 0.18f, 0.0f, 1.0f, "3_hdrPost");
      });
      applyHdrPreset("AgX Neon", [&]() {
        comp.props.setBool("hdrPipeline", true, "3_hdrPost", "b");
        comp.props.setString("tonemapMode", "AgX", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
        comp.props.setBool("bloomEnabled", true, "3_hdrPost", "b");
        comp.props.setFloat("bloomThreshold", 0.65f, 0.0f, 5.0f, "3_hdrPost");
        comp.props.setFloat("bloomSoftKnee", 0.65f, 0.0f, 1.0f, "3_hdrPost");
        comp.props.setFloat("bloomIntensity", 0.80f, 0.0f, 4.0f, "3_hdrPost");
        comp.props.setFloat("bloomRadius", 0.78f, 0.10f, 0.98f, "3_hdrPost");
        comp.props.setFloat("bloomAnamorphic", 0.0f, 0.0f, 1.0f, "3_hdrPost");
        comp.props.setFloat("saturation", 1.12f, 0.0f, 2.0f, "3_hdrPost");
      });
      applyHdrPreset("Anamorphic Flare", [&]() {
        comp.props.setBool("hdrPipeline", true, "3_hdrPost", "b");
        comp.props.setString("tonemapMode", "ACES", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
        comp.props.setBool("bloomEnabled", true, "3_hdrPost", "b");
        comp.props.setFloat("bloomThreshold", 0.95f, 0.0f, 5.0f, "3_hdrPost");
        comp.props.setFloat("bloomIntensity", 0.70f, 0.0f, 4.0f, "3_hdrPost");
        comp.props.setFloat("bloomRadius", 0.85f, 0.10f, 0.98f, "3_hdrPost");
        comp.props.setFloat("bloomAnamorphic", 0.90f, 0.0f, 1.0f, "3_hdrPost");
        comp.props.setColorArgb("bloomTint", {160, 210, 255, 255}, "crgb", "3_hdrPost");
      });
      applyHdrPreset("Audio Pulse Bloom", [&]() {
        comp.props.setBool("hdrPipeline", true, "3_hdrPost", "b");
        comp.props.setString("tonemapMode", "PBRNeutral", "sel None ACES AgX PBRNeutral Reinhard", "3_hdrPost");
        comp.props.setBool("bloomEnabled", true, "3_hdrPost", "b");
        comp.props.setFloat("bloomThreshold", 0.75f, 0.0f, 5.0f, "3_hdrPost");
        comp.props.setFloat("bloomIntensity", 0.35f, 0.0f, 4.0f, "3_hdrPost");
        comp.props.setMVar("measureBloomIntensity",
                           iota::model::MVariableFloat{{{"SoundKeys1", 1.25f, 0.0f}}},
                           "mvarf 0.0 3.0",
                           "3_hdrPost");
        comp.props.setFloat("bloomRadius", 0.76f, 0.10f, 0.98f, "3_hdrPost");
      });
    }
    ImGui::Separator();

    // --- AE-style Inline Composition Effects Stack ---
    drawInlineEffectStack("Composition Effects", "##comp_add_fx_popup", "Composition", comp.effects, 50000, true);

    ImGui::Separator();
    renderPropertyBagInspector(comp.props, iota::model::ElementType::Composition, actions);
  }

  const double kfTol = iota::model::keyframeTimeToleranceForFps(actions.targetFps);
  const double tSec = std::max(0.0, actions.currentLocalTimeSec);
  auto& targetBag =
      (selectedElemIdx_ >= 0 && selectedElemIdx_ < static_cast<int>(comp.elements.size()))
          ? comp.elements[static_cast<size_t>(selectedElemIdx_)].props
          : comp.props;

  if (!actions.autoKeyProp.empty()) {
    iota::model::upsertKeyframePreservingEasing(
        project_.desktopTracks, selectedCompIdx_, selectedElemIdx_, actions.autoKeyProp,
        actions.keyframeActionType, tSec, actions.keyframeActionValue, kfTol);
  }

  if (!actions.armStopwatchProp.empty()) {
    if (actions.disarmStopwatch) {
      if (const auto* tr = iota::model::findKeyframeTrack(
              project_.desktopTracks, selectedCompIdx_, selectedElemIdx_, actions.armStopwatchProp);
          tr != nullptr && !tr->keyframes.empty()) {
        const auto baked = iota::model::evaluateKeyframeTrack(*tr, tSec);
        iota::model::applyKeyframeValueToPropertyBag(targetBag, actions.armStopwatchProp, baked);
      }
      iota::model::removeKeyframeTrack(
          project_.desktopTracks, selectedCompIdx_, selectedElemIdx_, actions.armStopwatchProp);
      pushUndoState("Clear Keyframes on " + actions.armStopwatchProp);
      statusBanner_ = "Cleared keyframes on " + actions.armStopwatchProp;
    } else {
      iota::model::upsertKeyframePreservingEasing(
          project_.desktopTracks, selectedCompIdx_, selectedElemIdx_, actions.armStopwatchProp,
          actions.keyframeActionType, tSec, actions.keyframeActionValue, kfTol);
      pushUndoState("Animate " + actions.armStopwatchProp);
      statusBanner_ = "Animated " + actions.armStopwatchProp;
    }
  }

  if (!actions.toggleKeyProp.empty()) {
    if (actions.removeKeyAtPlayhead) {
      if (iota::model::removeKeyframeAtTime(
              project_.desktopTracks, selectedCompIdx_, selectedElemIdx_, actions.toggleKeyProp, tSec, kfTol)) {
        pushUndoState("Remove Keyframe");
        statusBanner_ = "Removed keyframe on " + actions.toggleKeyProp;
      }
    } else {
      iota::model::upsertKeyframePreservingEasing(
          project_.desktopTracks, selectedCompIdx_, selectedElemIdx_, actions.toggleKeyProp,
          actions.keyframeActionType, tSec, actions.keyframeActionValue, kfTol);
      pushUndoState("Add Keyframe");
      statusBanner_ = "Keyframed " + actions.toggleKeyProp;
    }
  }

  if (!actions.separateDimProp.empty()) {
    std::string sepKey = std::to_string(selectedCompIdx_) + ":" + std::to_string(selectedElemIdx_) + ":";
    for (char c : actions.separateDimProp) {
      sepKey.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (actions.separateDimEnable) {
      separatedVec2Props_.insert(sepKey);
      (void)iota::model::separateVec2TrackDimensions(
          project_.desktopTracks, targetBag, selectedCompIdx_, selectedElemIdx_, actions.separateDimProp);
      pushUndoState("Separate Dimensions");
      statusBanner_ = "Separated dimensions for " + actions.separateDimProp;
    } else {
      separatedVec2Props_.erase(sepKey);
      (void)iota::model::combineVec2TrackDimensions(
          project_.desktopTracks, targetBag, selectedCompIdx_, selectedElemIdx_, actions.separateDimProp);
      pushUndoState("Combine Dimensions");
      statusBanner_ = "Combined dimensions for " + actions.separateDimProp;
    }
  }

  if (actions.requestSeek) {
    const double gTarget = std::max(0.0, actions.seekTargetLocalSec + compStartSec);
    audio_.seekSeconds(gTarget);
    playAccumTimeSec_ = gTarget;
    renderer_.resetSimulation();
  }

  if (actions.undoSnapshotNeeded) {
    pushUndoState(actions.editLabel.empty() ? "Modify Property" : actions.editLabel);
  }

  ImGui::End();
}

void EditorApp::drawAudioTimelinePanel() {
  TimelineActions tlActions;
  renderTimelinePanel(project_,
                      audio_,
                      frameStats_,
                      visOffsetMs_,
                      hierarchyState_,
                      timelineState_,
                      tlActions,
                      hasHierarchyClipboard(),
                      currentTargetFps(),
                      separatedVec2Props_);

  if (tlActions.requestOpenAudio) {
    actionOpenAudio();
  }
  if (tlActions.requestPlayPause) {
    if (audio_.isPlaying()) {
      audio_.pause();
    } else {
      audio_.play();
    }
  }
  if (tlActions.requestStop) {
    audio_.stop();
    playAccumTimeSec_ = 0.0;
    renderer_.resetSimulation();
  }
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  if (tlActions.requestExport) {
    openExportModal_ = true;
  }
#endif
  if (tlActions.requestSeek) {
    const double prevSec = audio_.currentTimeSeconds();
    audio_.seekSeconds(tlActions.seekTargetSec);
    playAccumTimeSec_ = tlActions.seekTargetSec;
    if (tlActions.seekCommitResetSim || std::abs(tlActions.seekTargetSec - prevSec) > 0.08) {
      renderer_.resetSimulation();
    }
  }
  if (tlActions.selectionChanged) {
    syncSelectionFromHierarchy();
  }
  if (tlActions.undoSnapshotNeeded) {
    pushUndoState(tlActions.editLabel.empty() ? "Timeline Edit" : tlActions.editLabel);
  }
  if (!tlActions.statusMessage.empty()) {
    statusBanner_ = tlActions.statusMessage;
  }

  if (tlActions.requestCopy) actionCopySelection();
  if (tlActions.requestCut) actionCutSelection();
  if (tlActions.requestPaste) actionPasteClipboard();
  if (tlActions.requestDuplicate) actionDuplicateSelection();
  if (tlActions.requestDelete) actionDeleteSelection();
  if (tlActions.requestPrecompose) actionPrecomposeSelection();
  if (tlActions.requestSplitLayer) actionSplitSelectedLayers();
  if (tlActions.requestCopyKeyframes) actionCopyTimelineKeyframes();
  if (tlActions.requestPasteKeyframes) actionPasteTimelineKeyframes();
  if (tlActions.requestDeleteKeyframes) actionDeleteTimelineKeyframes();
}

void EditorApp::drawSoundKeysPanel() {
  InspectorActions skActions;
  renderSoundKeysPanel(project_,
                       frameStats_,
                       activeSoundKeysRange_,
                       showSoundKeysPanel_,
                       selectedCompIdx_,
                       selectedElemIdx_,
                       skActions);
  if (skActions.requestOpenSoundKeysDocs) {
    openDocsForElement(iota::model::ElementType::SoundKeys);
  }
  if (skActions.undoSnapshotNeeded) {
    pushUndoState(skActions.editLabel.empty() ? "Modify Sound Keys" : skActions.editLabel);
  }
}

#ifdef IOTA_ENABLE_VIDEO_EXPORT
void EditorApp::drawExportModal() {
  if (openExportModal_) {
    ImGui::OpenPopup("Export Video (MP4)");
    openExportModal_ = false;
    exportModalError_.clear();
    exportModalSuccess_.clear();
    {
      const std::string sStr = iota::export_video::formatExportTimecode(exportCfg_.startSec);
      const std::string eStr = iota::export_video::formatExportTimecode(exportCfg_.endSec);
      std::snprintf(exportStartTcBuf_, sizeof(exportStartTcBuf_), "%s", sStr.c_str());
      std::snprintf(exportEndTcBuf_, sizeof(exportEndTcBuf_), "%s", eStr.c_str());
    }
    if (!encoderProbe_.snapshot().probed && !encoderProbe_.isProbing()) {
      encoderProbe_.startAsync();
    }
  }

  if (openExportModal_ || ImGui::IsPopupOpen("Export Video (MP4)")) {
    ImGui::SetNextWindowSizeConstraints(ImVec2(500.0f, 0.0f), ImVec2(660.0f, 820.0f));
  }
  if (ImGui::BeginPopupModal("Export Video (MP4)", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    const bool exporting = exportSession_.isActive();
    const auto hwCaps = encoderProbe_.snapshot();
    const bool probingHw = encoderProbe_.isProbing();

    auto showWrappedTooltip = [](const char* text) {
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(360.0f);
        ImGui::TextWrapped("%s", text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
      }
    };

    ImGui::BeginDisabled(exporting);

    // --- Selectable Output Composition ---
    if (!project_.compositions.empty()) {
      ImGui::SeparatorText("Output Composition");
      int expCompIdx = !exportCfg_.targetCompositionId.empty()
                           ? iota::model::findCompositionIndexById(project_, exportCfg_.targetCompositionId)
                           : iota::model::resolveMainCompositionIndex(project_);
      if (expCompIdx < 0 || expCompIdx >= static_cast<int>(project_.compositions.size())) {
        expCompIdx = iota::model::resolveMainCompositionIndex(project_);
        exportCfg_.targetCompositionId = project_.compositions[static_cast<size_t>(expCompIdx)].id;
      }
      const auto& selExpComp = project_.compositions[static_cast<size_t>(expCompIdx)];
      const bool selIsMain = (selExpComp.id == project_.metadata.mainCompositionId);
      const std::string expCompLbl =
          "[" + std::to_string(expCompIdx) + "] " + selExpComp.displayName + (selIsMain ? " [Main]" : "");
      ImGui::SetNextItemWidth(320.0f);
      if (ImGui::BeginCombo("Composition", expCompLbl.c_str())) {
        for (int ci = 0; ci < static_cast<int>(project_.compositions.size()); ++ci) {
          const auto& c = project_.compositions[static_cast<size_t>(ci)];
          const bool isM = (c.id == project_.metadata.mainCompositionId);
          const std::string lbl = "[" + std::to_string(ci) + "] " + c.displayName + (isM ? " [Main]" : "");
          if (ImGui::Selectable(lbl.c_str(), ci == expCompIdx)) {
            exportCfg_.targetCompositionId = c.id;
            exportCfg_.width = iota::model::effectiveCompositionWidth(project_, ci);
            exportCfg_.height = iota::model::effectiveCompositionHeight(project_, ci);
            exportCfg_.fps = iota::model::effectiveCompositionFps(project_, ci);
          }
        }
        ImGui::EndCombo();
      }
      showWrappedTooltip("Choose any composition in the project as the render target. Selecting a composition loads its dimensions and frame rate.");
    }

    ImGui::SeparatorText("Resolution & Frame Rate");
    if (ImGui::Button("720p60")) {
      exportCfg_.width = 1280; exportCfg_.height = 720; exportCfg_.fps = 60; exportCfg_.videoBitrateKbps = 12000;
    }
    ImGui::SameLine();
    if (ImGui::Button("1080p60")) {
      exportCfg_.width = 1920; exportCfg_.height = 1080; exportCfg_.fps = 60; exportCfg_.videoBitrateKbps = 18000;
    }
    ImGui::SameLine();
    if (ImGui::Button("1440p60")) {
      exportCfg_.width = 2560; exportCfg_.height = 1440; exportCfg_.fps = 60; exportCfg_.videoBitrateKbps = 28000;
    }
    ImGui::SameLine();
    if (ImGui::Button("Shorts 1080x1920")) {
      exportCfg_.width = 1080; exportCfg_.height = 1920; exportCfg_.fps = 60; exportCfg_.videoBitrateKbps = 16000;
    }

    ImGui::PushItemWidth(260.0f);
    if (ImGui::InputInt("Width", &exportCfg_.width)) {
      exportCfg_.width = std::clamp(exportCfg_.width, 64, 7680);
    }
    if (ImGui::InputInt("Height", &exportCfg_.height)) {
      exportCfg_.height = std::clamp(exportCfg_.height, 64, 7680);
    }
    if (ImGui::InputInt("Frame Rate (FPS)", &exportCfg_.fps)) {
      exportCfg_.fps = std::clamp(exportCfg_.fps, 1, 120);
    }

    ImGui::SeparatorText("Hardware & Video Encoder");

    static constexpr iota::export_video::VideoCodec kCodecs[] = {
        iota::export_video::VideoCodec::H264,
        iota::export_video::VideoCodec::H265,
        iota::export_video::VideoCodec::AV1,
    };
    if (ImGui::BeginCombo("Video Codec", iota::export_video::videoCodecDisplayName(exportCfg_.codec))) {
      for (auto codec : kCodecs) {
        const bool sel = (exportCfg_.codec == codec);
        if (ImGui::Selectable(iota::export_video::videoCodecDisplayName(codec), sel)) {
          exportCfg_.codec = codec;
        }
        if (sel) ImGui::SetItemDefaultFocus();
      }
      ImGui::EndCombo();
    }
    showWrappedTooltip(
        "H.264 / AVC offers maximum compatibility with Discord, YouTube, and mobile players.\n"
        "H.265 / HEVC produces smaller files at the same bitrate.\n"
        "AV1 delivers the highest compression efficiency (supports NVENC, VA-API, AMF, QSV, and CPU SVT-AV1).");

    auto backendOptionLabel = [&](iota::export_video::VideoEncoderBackend b) -> std::string {
      std::string lbl = iota::export_video::videoEncoderBackendDisplayName(b);
      if (probingHw && !hwCaps.probed) {
        lbl += "  [Detecting...]";
      } else if (hwCaps.probed) {
        if (!hwCaps.ffmpegAvailable) {
          lbl += "  [FFmpeg Missing]";
        } else if (b == iota::export_video::VideoEncoderBackend::Auto) {
          lbl += hwCaps.hasAnyHardware() ? "  [GPU Ready]" : "  [CPU Mode]";
        } else if (hwCaps.supports(b, exportCfg_.codec)) {
          lbl += "  [Available]";
        } else {
          lbl += "  [Not Detected]";
        }
      }
      return lbl;
    };

    static constexpr iota::export_video::VideoEncoderBackend kBackends[] = {
        iota::export_video::VideoEncoderBackend::Auto,
        iota::export_video::VideoEncoderBackend::NvidiaNvenc,
#ifndef _WIN32
        iota::export_video::VideoEncoderBackend::LinuxVaApi,
#endif
        iota::export_video::VideoEncoderBackend::AmdAmf,
        iota::export_video::VideoEncoderBackend::IntelQsv,
        iota::export_video::VideoEncoderBackend::CpuSoftware,
    };
    const std::string curBackendLabel = backendOptionLabel(exportCfg_.encoderBackend);
    if (ImGui::BeginCombo("Hardware / Encoder", curBackendLabel.c_str())) {
      for (auto b : kBackends) {
        const bool sel = (exportCfg_.encoderBackend == b);
        const std::string optLabel = backendOptionLabel(b);
        if (ImGui::Selectable(optLabel.c_str(), sel)) {
          exportCfg_.encoderBackend = b;
        }
        if (sel) ImGui::SetItemDefaultFocus();
      }
      ImGui::EndCombo();
    }
    showWrappedTooltip(
        "Auto uses GPU hardware acceleration (NVIDIA NVENC, Linux VA-API, AMD AMF, or Intel Quick Sync) when detected, "
        "which significantly speeds up MP4 rendering and reduces CPU usage.\n"
        "Select CPU Software (x264 / x265) for maximum software encoding quality.");

    static constexpr iota::export_video::EncoderPreset kPresets[] = {
        iota::export_video::EncoderPreset::Fast,
        iota::export_video::EncoderPreset::Balanced,
        iota::export_video::EncoderPreset::Quality,
    };
    if (ImGui::BeginCombo("Quality / Speed Preset",
                          iota::export_video::encoderPresetDisplayName(exportCfg_.encoderPreset))) {
      for (auto preset : kPresets) {
        const bool sel = (exportCfg_.encoderPreset == preset);
        if (ImGui::Selectable(iota::export_video::encoderPresetDisplayName(preset), sel)) {
          exportCfg_.encoderPreset = preset;
        }
        if (sel) ImGui::SetItemDefaultFocus();
      }
      ImGui::EndCombo();
    }
    showWrappedTooltip(
        "Controls the trade-off between export speed and compression efficiency for both GPU and CPU encoders.");

    if (ImGui::InputInt("Video Bitrate (kbps)", &exportCfg_.videoBitrateKbps)) {
      exportCfg_.videoBitrateKbps = std::clamp(exportCfg_.videoBitrateKbps, 500, 100000);
    }

    ImGui::Checkbox("Auto-fallback to CPU if hardware encoder fails", &exportCfg_.fallbackToCpuOnError);
    showWrappedTooltip(
        "When enabled, if a selected GPU encoder is unavailable on the current GPU or driver, export "
        "automatically falls back to CPU Software (libx264 / libx265 / libsvtav1) instead of aborting.");
    ImGui::Checkbox("FXAA Anti-Aliasing", &exportCfg_.fxaa);

    if (probingHw) {
      ImGui::TextDisabled("Hardware Status: Detecting GPU hardware encoders...");
    } else if (!hwCaps.ffmpegAvailable) {
      ImGui::TextColored(ImVec4(1.0f, 0.40f, 0.40f, 1.0f),
                         "FFmpeg not found — install FFmpeg to export MP4 videos.");
    } else if (hwCaps.hasAnyHardware()) {
      ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f), "%s", hwCaps.summaryText().c_str());
    } else {
      ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f),
                         "No GPU encoder detected — CPU Software encoding will be used.");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(probingHw);
    if (ImGui::SmallButton("Re-detect")) {
      encoderProbe_.startAsync();
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText("Time Range & Output");
    auto syncExportTimecodeBuffers = [&]() {
      const std::string sStr = iota::export_video::formatExportTimecode(exportCfg_.startSec);
      const std::string eStr = iota::export_video::formatExportTimecode(exportCfg_.endSec);
      std::snprintf(exportStartTcBuf_, sizeof(exportStartTcBuf_), "%s", sStr.c_str());
      std::snprintf(exportEndTcBuf_, sizeof(exportEndTcBuf_), "%s", eStr.c_str());
    };
    if (ImGui::Checkbox("Use MM:SS.mmm time format", &exportUseTimecode_)) {
      syncExportTimecodeBuffers();
    }
    showWrappedTooltip(
        "Enter Start / End times as minutes:seconds.milliseconds (e.g. 01:29.500 or 01:29:500) instead of decimal seconds.");

    if (exportUseTimecode_) {
      if (ImGui::InputText("Start Time (MM:SS.mmm)", exportStartTcBuf_, sizeof(exportStartTcBuf_),
                           ImGuiInputTextFlags_EnterReturnsTrue)) {
        if (auto parsed = iota::export_video::parseExportTimecode(exportStartTcBuf_)) {
          exportCfg_.startSec = std::max(0.0, *parsed);
        }
        syncExportTimecodeBuffers();
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        if (auto parsed = iota::export_video::parseExportTimecode(exportStartTcBuf_)) {
          exportCfg_.startSec = std::max(0.0, *parsed);
        }
        syncExportTimecodeBuffers();
      }

      if (ImGui::InputText("End Time (MM:SS.mmm, 0 = full)", exportEndTcBuf_, sizeof(exportEndTcBuf_),
                           ImGuiInputTextFlags_EnterReturnsTrue)) {
        if (auto parsed = iota::export_video::parseExportTimecode(exportEndTcBuf_)) {
          exportCfg_.endSec = std::max(0.0, *parsed);
        }
        syncExportTimecodeBuffers();
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        if (auto parsed = iota::export_video::parseExportTimecode(exportEndTcBuf_)) {
          exportCfg_.endSec = std::max(0.0, *parsed);
        }
        syncExportTimecodeBuffers();
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("Full")) {
        exportCfg_.startSec = 0.0;
        exportCfg_.endSec = 0.0;
        syncExportTimecodeBuffers();
      }
    } else {
      if (ImGui::InputDouble("Start Time (sec)", &exportCfg_.startSec, 0.5, 5.0, "%.3f")) {
        exportCfg_.startSec = std::max(0.0, exportCfg_.startSec);
        syncExportTimecodeBuffers();
      }
      if (ImGui::InputDouble("End Time (sec, 0 = full)", &exportCfg_.endSec, 0.5, 5.0, "%.3f")) {
        exportCfg_.endSec = std::max(0.0, exportCfg_.endSec);
        syncExportTimecodeBuffers();
      }
    }
    {
      const double effEnd = (exportCfg_.endSec > exportCfg_.startSec)
                                ? exportCfg_.endSec
                                : std::max(exportCfg_.startSec, audio_.durationSeconds());
      const double effDur = std::max(0.0, effEnd - exportCfg_.startSec);
      ImGui::TextDisabled("Export span: %s -> %s  (Duration: %s)",
                          iota::export_video::formatExportTimecode(exportCfg_.startSec).c_str(),
                          iota::export_video::formatExportTimecode(effEnd).c_str(),
                          iota::export_video::formatExportTimecode(effDur).c_str());
    }

    char outBuf[1024]{};
    const std::string outUtf8 = iota::core::pathToUtf8(exportCfg_.outputPath);
    std::snprintf(outBuf, sizeof(outBuf), "%s", outUtf8.c_str());
    if (ImGui::InputText("Output MP4", outBuf, sizeof(outBuf))) {
      exportCfg_.outputPath = iota::core::pathFromUtf8(outBuf);
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (ImGui::Button("Browse...") && window_) {
      static constexpr platform::FileDialogFilter kFilters[] = {
          {"MP4 Video (*.mp4)", "mp4"},
      };
      if (auto chosen = platform::showSaveFileDialog(
              window_, "Save Exported Video", kFilters, "mp4", "iota_export.mp4")) {
        exportCfg_.outputPath = *chosen;
      }
    }

    ImGui::EndDisabled();

    ImGui::Separator();
    if (exporting) {
      ImGui::Text("Active Encoder: %s (%s)",
                  exportSession_.activeEncoderDisplayName().c_str(),
                  exportSession_.activeFfmpegEncoder().c_str());
      if (exportSession_.usedCpuFallback()) {
        const std::string notice = exportSession_.fallbackNotice();
        ImGui::PushTextWrapPos(480.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", notice.c_str());
        ImGui::PopTextWrapPos();
      }

      const int encoded = exportSession_.encodedFrames();
      const int total = exportSession_.totalFrames();
      const float prog = total > 0 ? static_cast<float>(encoded) / static_cast<float>(total) : 0.0f;
      ImGui::ProgressBar(prog, ImVec2(360.0f, 0.0f));
      ImGui::Text("Encoding frame %d / %d (pre-roll %d / %d)...",
                  encoded,
                  total,
                  exportSession_.currentPreRollIndex(),
                  exportCfg_.preRollFrames);

      const double elapsedSec = std::max(0.0, glfwGetTime() - exportStartWallSec_);
      if (encoded > 0 && elapsedSec > 0.05) {
        const double fpsSpeed = static_cast<double>(encoded) / elapsedSec;
        const double rtMult = fpsSpeed / static_cast<double>(std::max(1, exportCfg_.fps));
        const int etaTotalSec = static_cast<int>(std::llround(
            static_cast<double>(std::max(0, total - encoded)) / std::max(0.05, fpsSpeed)));
        ImGui::TextDisabled("Speed: %.1f fps (%.2fx realtime)  |  ETA %d:%02d",
                            fpsSpeed,
                            rtMult,
                            etaTotalSec / 60,
                            etaTotalSec % 60);
      } else {
        ImGui::TextDisabled("Warming up pre-roll & encoder...");
      }

      if (ImGui::Button("Cancel Export")) {
        exportSession_.cancel();
        statusBanner_ = "Export cancelled";
      }
    } else {
      if (!exportModalError_.empty()) {
        ImGui::PushTextWrapPos(480.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f), "%s", exportModalError_.c_str());
        ImGui::PopTextWrapPos();
      } else if (!exportModalSuccess_.empty()) {
        ImGui::PushTextWrapPos(480.0f);
        ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f), "%s", exportModalSuccess_.c_str());
        ImGui::PopTextWrapPos();
      }

      if (ImGui::Button("Start Export")) {
        exportCfg_.visOffsetMs = visOffsetMs_;
        exportStartWallSec_ = glfwGetTime();
        exportModalError_.clear();
        exportModalSuccess_.clear();
        std::string err;
        renderer_.resetSimulation();
        if (exportSession_.begin(exportCfg_, audio_, &err, hwCaps.probed ? &hwCaps : nullptr)) {
          std::string msg = "Exporting MP4 (" + exportSession_.activeEncoderDisplayName() + ")";
          if (exportSession_.usedCpuFallback() && !exportSession_.fallbackNotice().empty()) {
            msg += " — " + exportSession_.fallbackNotice();
          }
          statusBanner_ = std::move(msg);
        } else {
          statusBanner_ = "Export failed to start: " + err;
          exportModalError_ = std::move(err);
        }
      }
      ImGui::SameLine();
      if (ImGui::Button("Close")) {
        ImGui::CloseCurrentPopup();
      }
    }

    ImGui::EndPopup();
  }
}
#endif

void EditorApp::drawAssetBrowserPanel() {
  AssetBrowserActions actions;
  renderAssetBrowserPanel(project_,
                          audio_,
                          *device_,
                          renderer_,
                          assetBrowserState_,
                          selectedCompIdx_,
                          selectedElemIdx_,
                          showAssetBrowserPanel_,
                          actions);

  if (actions.selectCompIdx >= 0) {
    setSingleSelection(actions.selectCompIdx, actions.selectElemIdx);
  }
  if (actions.invalidateLocalAssets) {
    renderer_.invalidateLocalAssets();
  }
  if (actions.requestImportImages && window_) {
    static constexpr platform::FileDialogFilter kFilters[] = {
        {"Images (*.png;*.jpg;*.jpeg;*.bmp;*.tga)", "png;jpg;jpeg;bmp;tga"},
        {"All Files (*.*)", "*"},
    };
    platform::requestOpenFiles(window_, "Import Image Assets into Project", kFilters,
        [this](std::vector<std::filesystem::path> chosen) {
          int imported = 0;
          for (const auto& path : chosen) {
            auto bytes = readAllBytes(path);
            if (!bytes.empty()) {
              const std::string fname = iota::core::pathFilenameUtf8(path);
              project_.localAssets[fname] = std::move(bytes);
              assetBrowserState_.selectedKind = BrowserItemKind::LocalImage;
              assetBrowserState_.selectedLabel = fname;
              assetBrowserState_.selectedUri = "local:" + fname;
              ++imported;
            }
          }
          if (imported > 0) {
            renderer_.invalidateLocalAssets();
            pushUndoState(imported == 1 ? "Import Image Asset" : "Import Image Assets");
            statusBanner_ = "Imported " + std::to_string(imported) + " asset(s)";
          }
        });
  }
  if (actions.requestImportVideos && window_) {
    static constexpr platform::FileDialogFilter kFilters[] = {
        {"Videos (*.mp4;*.m4v;*.mov;*.webm;*.mkv;*.avi)", "mp4;m4v;mov;webm;mkv;avi"},
        {"All Files (*.*)", "*"},
    };
    platform::requestOpenFiles(window_, "Import Video Clips into Project (Recommended <= 12 MB)", kFilters,
        [this](std::vector<std::filesystem::path> chosen) {
          int imported = 0;
          for (const auto& path : chosen) {
            auto bytes = readAllBytes(path);
            if (!bytes.empty()) {
              const std::string fname = iota::core::pathFilenameUtf8(path);
              project_.localAssets[fname] = std::move(bytes);
              assetBrowserState_.selectedKind = BrowserItemKind::LocalImage;
              assetBrowserState_.selectedLabel = fname;
              assetBrowserState_.selectedUri = "local:" + fname;
              ++imported;
            }
          }
          if (imported > 0) {
            renderer_.invalidateLocalAssets();
            pushUndoState(imported == 1 ? "Import Video Clip" : "Import Video Clips");
            statusBanner_ = "Imported " + std::to_string(imported) + " video clip(s)";
          }
        });
  }
  if (actions.requestImportShaders && window_) {
    static constexpr platform::FileDialogFilter kFilters[] = {
        {"Shaders (*.glsl;*.frag;*.vert;*.fsh;*.vsh;*.fs;*.vs)", "glsl;frag;vert;fsh;vsh;fs;vs"},
        {"All Files (*.*)", "*"},
    };
    platform::requestOpenFiles(window_, "Import GLSL Shader Assets into Project", kFilters,
        [this](std::vector<std::filesystem::path> chosen) {
          int imported = 0;
          for (const auto& path : chosen) {
            auto bytes = readAllBytes(path);
            if (!bytes.empty()) {
              const std::string fname = iota::core::pathFilenameUtf8(path);
              project_.localAssets[fname] = std::move(bytes);
              assetBrowserState_.selectedKind = BrowserItemKind::LocalImage;
              assetBrowserState_.selectedLabel = fname;
              assetBrowserState_.selectedUri = "local:" + fname;
              ++imported;
            }
          }
          if (imported > 0) {
            renderer_.invalidateLocalAssets();
            pushUndoState(imported == 1 ? "Import Shader Asset" : "Import Shader Assets");
            statusBanner_ = "Imported " + std::to_string(imported) + " shader(s)";
          }
        });
  }
  if (actions.requestReplaceLocalAsset && !actions.replaceTargetName.empty() && window_) {
    static constexpr platform::FileDialogFilter kFilters[] = {
        {"Supported Assets", "png;jpg;jpeg;bmp;tga;glsl;frag;vert;fsh;vsh;fs;vs"},
        {"All Files (*.*)", "*"},
    };
    const std::string targetName = actions.replaceTargetName;
    platform::requestOpenFile(window_, "Replace Local Asset File", kFilters,
        [this, targetName](std::filesystem::path chosen) {
          auto bytes = readAllBytes(chosen);
          if (!bytes.empty()) {
            project_.localAssets[targetName] = std::move(bytes);
            renderer_.invalidateLocalAssets();
            pushUndoState("Replace Local Asset");
            statusBanner_ = "Replaced local:" + targetName;
          }
        });
  }
  if (actions.requestImportAudio) {
    actionOpenAudio();
  }
  if (actions.requestLoadAudioPath && !actions.loadAudioPath.empty()) {
    const std::filesystem::path audioDiskPath = iota::core::pathFromUtf8(actions.loadAudioPath);
    std::string err;
    if (audio_.loadFile(audioDiskPath, &err)) {
      project_.metadata.audioPath = iota::core::pathToUtf8(audioDiskPath);
      playAccumTimeSec_ = 0.0;
      renderer_.resetSimulation();
      audio_.play();
      statusBanner_ = "Playing " + iota::core::pathFilenameUtf8(audioDiskPath);
    } else {
      statusBanner_ = "Audio load failed: " + err;
    }
  }
  if (actions.undoSnapshotNeeded) {
    pushUndoState(actions.editLabel.empty() ? "Modify Assets" : actions.editLabel);
  }
  if (actions.requestEditShader && !actions.editShaderAssetName.empty()) {
    openShaderInEditor(actions.editShaderAssetName);
  }
}

void EditorApp::drawProjectManagerModal() {
  ProjectManagerActions actions;
  CommunityTemplatesView communityView{
      communityTemplates_,
      communityLoading_,
      communityDownloading_,
      communityFromCache_,
      communityStatus_,
      communityError_,
      communityActiveId_,
  };
  renderProjectManagerModal(openProjectManagerModal_,
                            project_,
                            currentProjectPath_,
                            projectDirty_,
                            projectLibrary_,
                            bundledTemplates_,
                            communityView,
                            projectManagerState_,
                            actions);

  if (actions.registryModified && !isSmokeTest_) {
    projectLibrary_.save(iota::preset_io::ProjectLibrary::defaultRegistryPath());
    platform::syncPersistentStorage();
  }
  if (actions.openFileDialog) {
    actionOpenPreset();
  }
  if (actions.openRecentFile && !actions.openPath.empty()) {
    loadProjectFromPath(actions.openPath);
  }
  if (actions.refreshCommunityCatalog) {
    refreshCommunityCatalog();
  }
  if (actions.openSubmitTemplateUrl) {
    platform::openExternalUrl(window_, iota::preset_io::kCommunityTemplatesRepoUrl);
  }
  if (actions.createCommunityTemplate &&
      actions.communityTemplateIndex >= 0 &&
      actions.communityTemplateIndex < static_cast<int>(communityTemplates_.size())) {
    openCommunityTemplate(communityTemplates_[static_cast<size_t>(actions.communityTemplateIndex)],
                          "",
                          "",
                          actions.createAndSaveProject);
  } else if (actions.createBundledTemplate &&
             actions.bundledTemplateIndex >= 0 &&
             actions.bundledTemplateIndex < static_cast<int>(bundledTemplates_.size())) {
    openBundledTemplate(bundledTemplates_[static_cast<size_t>(actions.bundledTemplateIndex)],
                        projectManagerState_.newName,
                        projectManagerState_.newWidth,
                        projectManagerState_.newHeight,
                        projectManagerState_.newFps,
                        projectManagerState_.newNotes,
                        actions.createAndSaveProject);
  } else if (actions.createTemplateProject || actions.createAndSaveProject) {
    auto created = iota::preset_io::createProjectFromTemplate(actions.templateKind,
                                                              projectManagerState_.newName,
                                                              projectManagerState_.newWidth,
                                                              projectManagerState_.newHeight,
                                                              projectManagerState_.newFps);
    created.metadata.notes = projectManagerState_.newNotes;
    if (projectManagerState_.newEnvModeIdx == 1) {
      const int envIdx = iota::model::addComposition(created, "360° Environment");
      auto& envComp = created.compositions[static_cast<size_t>(envIdx)];
      envComp.environmentMode = "Cubemap360";
      envComp.cubemapFaceSize = std::clamp(projectManagerState_.newCubemapSize, 128, 2048);
      if (const auto* preset = iota::engine::findBuiltinShaderPreset("cosmic_environment")) {
        const std::string assetName = iota::engine::instantiateBuiltinShaderAsset(created, *preset);
        auto shEl = iota::model::createDefaultElement(iota::model::ElementType::CustomShader);
        iota::model::assignFreshElementId(created, shEl);
        shEl.displayName = "360° Cosmic Environment";
        shEl.props.setString("blendMode", "Opaque", "_child Opaque Alpha", "0_general");
        shEl.props.setString("TargetImage", "composition:0", "img composition:0", "1_appearance");
        shEl.props.setString("shaderFragment", "local:" + assetName, "etxt", "shader");
        envComp.elements.push_back(std::move(shEl));
      }
    }
    applyCreatedTemplateProject(std::move(created), actions.createAndSaveProject);
  }
  if (actions.applyCurrentSettings) {
    project_.metadata.name = projectManagerState_.curName;
    project_.metadata.notes = projectManagerState_.curNotes;
    project_.metadata.previewWidth = projectManagerState_.curWidth;
    project_.metadata.previewHeight = projectManagerState_.curHeight;
    project_.metadata.targetFps = projectManagerState_.curFps;
    applyProjectMetadata(project_.metadata);
    pushUndoState("Update Project Settings");
    statusBanner_ = "Updated project settings";
  }
  if (actions.requestChangeAudio) {
    actionOpenAudio();
  }
  if (actions.requestCleanUnusedAssets) {
    const int removed = iota::model::removeUnusedLocalAssets(project_);
    if (removed > 0) {
      renderer_.invalidateLocalAssets();
      pushUndoState("Remove Unused Assets");
      statusBanner_ = "Removed " + std::to_string(removed) + " unused asset(s)";
    } else {
      statusBanner_ = "No unused local assets found";
    }
  }
  if (actions.requestSave) saveCurrentProject();
  if (actions.requestSaveAsIota) saveProjectAsDialog("iota");
  if (actions.requestExportViz) saveProjectAsDialog("viz");
  if (actions.requestExportJson) saveProjectAsDialog("json");
}

void EditorApp::drawUpdateModal() {
  const auto snap = updateChecker_.snapshot();
  UpdateModalActions actions;
  renderUpdateModal(openUpdateModal_, snap, actions);

  if (actions.requestRecheck) {
    updateChecker_.startCheckAsync(IOTA_STUDIO_VERSION,
                                   iota::core::UpdateChecker::kDefaultRepoOwner,
                                   iota::core::UpdateChecker::kDefaultRepoName,
                                   true,
                                   kPreferMcpReleaseAsset);
  }
  if (actions.requestOpenUrl && !actions.urlToOpen.empty()) {
    openExternalUrl(actions.urlToOpen);
  }
  if (actions.copiedLink) {
    statusBanner_ = "Copied release link to clipboard";
  }
}

void EditorApp::drawVizImportNoticeModal() {
  if (openVizImportNoticeModal_) {
    ImGui::OpenPopup("Preset compatibility notice");
    openVizImportNoticeModal_ = false;
  }

  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(520.0f, 0.0f), ImGuiCond_Appearing);

  if (!ImGui::BeginPopupModal("Preset compatibility notice", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }

  if (!lastImportedVizName_.empty()) {
    ImGui::TextDisabled("Imported preset: %s", lastImportedVizName_.c_str());
    ImGui::Spacing();
  }

  ImGui::TextWrapped("When importing an Avee Player preset (.viz), some settings may require manual adjustment.");
  ImGui::Spacing();
  ImGui::TextWrapped(
      "Iota Studio uses a different rendering engine, audio analysis pipeline, and effect implementation. "
      "Consequently, certain visual properties and audio-reactive behaviors may differ from the original preset.");
  ImGui::Spacing();
  ImGui::TextUnformatted("You may need to adjust:");
  ImGui::BulletText("Effect intensity and blending");
  ImGui::BulletText("Audio sensitivity and smoothing");
  ImGui::BulletText("Spectrum and frequency ranges");
  ImGui::BulletText("Particle behavior and animation");
  ImGui::BulletText("Shader parameters and colors");
  ImGui::Spacing();
  ImGui::TextWrapped("Your imported preset will remain editable.");

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  ImGui::Checkbox("Don't show this notice again", &vizNoticeDontShowAgain_);

  ImGui::Spacing();
  const bool okClicked = ImGui::Button("OK", ImVec2(120.0f, 0.0f));
  ImGui::SetItemDefaultFocus();
  if (okClicked || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_Enter)) {
    if (vizNoticeDontShowAgain_) {
      projectLibrary_.setSuppressVizImportNotice(true);
      projectLibrary_.save(iota::preset_io::ProjectLibrary::defaultRegistryPath());
      platform::syncPersistentStorage();
    }
    ImGui::CloseCurrentPopup();
  }

  ImGui::EndPopup();
}

void EditorApp::openShaderInEditor(std::string_view assetName) {
  showShaderEditorPanel_ = true;
  shaderEditor_.openAsset(project_, assetName);
}

void EditorApp::drawShaderEditorPanel() {
  ShaderEditorActions actions;
  shaderEditor_.render(project_, showShaderEditorPanel_, frameStats_.lastError, codeFont_, actions);

  if (actions.modified) {
    projectDirty_ = true;
    updateWindowTitle();
  }
  if (actions.undoSnapshotNeeded) {
    pushUndoState(actions.editLabel.empty() ? "Edit Shader" : actions.editLabel);
  }
  if (actions.requestImportShader && window_) {
    static constexpr platform::FileDialogFilter kFilters[] = {
        {"Shaders (*.glsl;*.frag;*.vert;*.fsh;*.vsh;*.fs;*.vs)", "glsl;frag;vert;fsh;vsh;fs;vs"},
        {"All Files (*.*)", "*"},
    };
    platform::requestOpenFiles(window_, "Import GLSL Shader Assets into Project", kFilters,
        [this](std::vector<std::filesystem::path> chosen) {
          std::string firstImported;
          int imported = 0;
          for (const auto& path : chosen) {
            auto bytes = readAllBytes(path);
            if (!bytes.empty()) {
              const std::string fname = iota::core::pathFilenameUtf8(path);
              project_.localAssets[fname] = std::move(bytes);
              if (firstImported.empty()) firstImported = fname;
              ++imported;
            }
          }
          if (imported > 0) {
            renderer_.invalidateLocalAssets();
            pushUndoState(imported == 1 ? "Import Shader Asset" : "Import Shader Assets");
            openShaderInEditor(firstImported);
            statusBanner_ = "Opened local:" + firstImported + " in Shader Editor";
          }
        });
  }
  if (actions.requestAddCustomShaderLayer && !actions.addLayerAssetName.empty() && !project_.compositions.empty()) {
    const int compIdx = std::clamp(selectedCompIdx_, 0, static_cast<int>(project_.compositions.size()) - 1);
    auto el = iota::model::createDefaultElement(iota::model::ElementType::CustomShader);
    el.displayName = actions.addLayerAssetName;
    iota::model::assignAssetToElement(el, "local:" + actions.addLayerAssetName, false);
    auto& elems = project_.compositions[static_cast<size_t>(compIdx)].elements;
    elems.push_back(std::move(el));
    setSingleSelection(compIdx, static_cast<int>(elems.size()) - 1);
    pushUndoState("Add CustomShader Layer");
    statusBanner_ = "Added CustomShader layer for local:" + actions.addLayerAssetName;
  }
  if (!actions.statusMessage.empty()) {
    statusBanner_ = actions.statusMessage;
  }
  if (!actions.requestOpenUrl.empty()) {
    openExternalUrl(actions.requestOpenUrl);
  }
}

void EditorApp::drawDocsPanel() {
  DocsPanelActions actions;
  renderDocsPanel(showDocsPanel_, docsPanelState_, actions);
  if (!actions.copiedSnippet.empty()) {
    statusBanner_ = "Copied to clipboard: " + actions.copiedSnippet;
  }
}

void EditorApp::drawWelcomePanel() {
  if (!showWelcomePanel_) {
    return;
  }

  WelcomeEditorState ed;
  ed.hasUserAudio = audio_.hasTrack() && !audio_.currentFilePath().empty();
  ed.audioPlaying = audio_.isPlaying();
  if (!project_.compositions.empty()) {
    ed.bloomEnabled = project_.compositions[0].props.getBool("bloomEnabled", false);
  }
  for (const auto& comp : project_.compositions) {
    for (const auto& el : comp.elements) {
      if (el.type == iota::model::ElementType::Bars) {
        ed.hasBarsLayer = true;
      } else if (el.type == iota::model::ElementType::SoundKeys) {
        ed.hasSoundKeys = true;
      }
      if (ed.hasBarsLayer && ed.hasSoundKeys) {
        break;
      }
    }
    if (ed.hasBarsLayer && ed.hasSoundKeys) {
      break;
    }
  }
#ifdef __EMSCRIPTEN__
  ed.isWebBuild = true;
#else
  ed.isWebBuild = false;
#endif
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  ed.exportSupported = true;
  const auto hwCaps = encoderProbe_.snapshot();
  ed.ffmpegProbed = hwCaps.probed;
  ed.ffmpegProbing = encoderProbe_.isProbing();
  ed.ffmpegAvailable = hwCaps.ffmpegAvailable;
  ed.hasHardwareEncoders = hwCaps.hasAnyHardware();
  if (hwCaps.probed) {
    ed.encoderSummary = hwCaps.summaryText();
  }
#else
  ed.exportSupported = false;
#endif

  WelcomePanelActions actions;
  renderWelcomePanel(showWelcomePanel_,
                     welcomePanelState_,
                     ed,
                     projectLibrary_.entries(),
                     projectLibrary_.showWelcomeOnStartup(),
                     actions);

  if (actions.openProjectFile) {
    actionOpenPreset();
  }
  if (actions.openTemplatesModal) {
    projectManagerState_.focusTemplatesTab = true;
    openProjectManagerModal_ = true;
  }
  if (actions.openProjectManager) {
    openProjectManagerModal_ = true;
  }
  if (actions.openRecentProject && !actions.recentProjectPath.empty()) {
    loadProjectFromPath(actions.recentProjectPath);
  }
  if (actions.openAudioFile) {
    actionOpenAudio();
  }
  if (actions.togglePlayPause) {
    if (audio_.isPlaying()) {
      audio_.pause();
    } else if (audio_.hasTrack()) {
      audio_.play();
    }
  }
  if (actions.addBarsLayer && !project_.compositions.empty()) {
    const int targetComp = std::clamp(selectedCompIdx_, 0, static_cast<int>(project_.compositions.size()) - 1);
    auto& elems = project_.compositions[static_cast<size_t>(targetComp)].elements;
    elems.push_back(iota::model::createDefaultElement(iota::model::ElementType::Bars));
    setSingleSelection(targetComp, static_cast<int>(elems.size()) - 1);
    pushUndoState("Add Bars Layer");
  }
  if (actions.enableBloom && !project_.compositions.empty()) {
    auto& comp0 = project_.compositions[0];
    const auto defComp = iota::model::createDefaultComposition(0);
    for (const auto& defItem : defComp.props.items()) {
      if (defItem.entry.groupTag == "3_hdrPost" && !comp0.props.contains(defItem.key)) {
        comp0.props.items().push_back(defItem);
      }
    }
    comp0.props.setBool("hdrPipeline", true, "3_hdrPost", "b");
    comp0.props.setBool("bloomEnabled", true, "3_hdrPost", "b");
    pushUndoState("Enable HDR Bloom");
  }
  if (actions.openSoundKeysPanel) {
    showSoundKeysPanel_ = true;
  }
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  if (actions.requestFfmpegProbe) {
    if (!encoderProbe_.isProbing()) {
      encoderProbe_.startAsync();
    }
  }
  if (actions.openExportModal) {
    openExportModal_ = true;
  }
#endif
  if (actions.openDocsTopic) {
    showDocsPanel_ = true;
    docsPanelState_.openTopic(actions.docsTopic);
  }
  if (actions.openDocsElement) {
    openDocsForElement(actions.docsElement);
  }
  if (!actions.openExternalUrl.empty()) {
    openExternalUrl(actions.openExternalUrl);
  }
  if (actions.showOnStartupChanged) {
    projectLibrary_.setShowWelcomeOnStartup(actions.newShowOnStartup);
    persistDiscordSettings();
  }
}

void EditorApp::openDocsForElement(iota::model::ElementType type) {
  showDocsPanel_ = true;
  docsPanelState_.openElement(type);
}

void EditorApp::openExternalUrl(const std::string& url) {
  if (!iota::core::isSafeHttpsUrl(url)) {
    statusBanner_ = "Blocked unsafe URL";
    return;
  }
  if (!platform::openExternalUrl(window_, url)) {
    statusBanner_ = "Failed to open browser for link";
  } else {
    statusBanner_ = "Opened link in browser";
  }
}

void EditorApp::updateWindowTitle() {
  if (isSmokeTest_ || !window_) {
    return;
  }
  const std::string rawName = project_.metadata.name.empty() ? "Untitled Project" : project_.metadata.name;
  std::string title = "Iota Studio - " + iota::core::sanitizeUtf8(rawName);
#ifdef IOTA_ENABLE_MCP
  if (mcpBridgeHost_.isListening()) {
    title += " [MCP Live]";
  }
#endif
  if (projectDirty_) {
    title += " *";
  }
  glfwSetWindowTitle(window_, title.c_str());
}

void EditorApp::applyProjectMetadata(const iota::model::ProjectMetadata& meta) {
  previewWidth_ = std::max(64, meta.previewWidth);
  previewHeight_ = std::max(64, meta.previewHeight);
#ifdef IOTA_ENABLE_VIDEO_EXPORT
  exportCfg_.width = previewWidth_;
  exportCfg_.height = previewHeight_;
  exportCfg_.fps = std::clamp(meta.targetFps, 15, 240);
#else
  targetFpsSetting_ = std::clamp(meta.targetFps, 15, 240);
#endif
}

void EditorApp::recordProjectInLibrary(const std::filesystem::path& path) {
  if (isSmokeTest_ || path.empty()) {
    return;
  }
  iota::preset_io::RecentProjectEntry entry;
  entry.name = project_.metadata.name.empty()
                   ? iota::core::pathStemUtf8(path)
                   : iota::core::sanitizeUtf8(project_.metadata.name);
  entry.path = iota::core::pathToUtf8(path);
  entry.compositionCount = static_cast<int>(project_.compositions.size());
  entry.assetCount = static_cast<int>(project_.localAssets.size());
  projectLibrary_.recordOpened(std::move(entry));
  projectLibrary_.save(iota::preset_io::ProjectLibrary::defaultRegistryPath());
  platform::syncPersistentStorage();
}

void EditorApp::loadBundledTemplateCatalog() {
  const std::filesystem::path dir = platform::findBundledAssetPath("assets/templates");
  if (dir.empty()) {
    bundledTemplates_.clear();
    return;
  }
#ifdef __EMSCRIPTEN__
  constexpr bool kRequireArchiveExists = false;
#else
  constexpr bool kRequireArchiveExists = true;
#endif
  bundledTemplates_ = iota::preset_io::loadBundledTemplateManifest(dir, kRequireArchiveExists);
}

void EditorApp::applyCreatedTemplateProject(iota::model::Project proj, bool promptSaveAsIota) {
#ifdef IOTA_ENABLE_MCP
  if (mcpBridgeHost_.isListening()) {
    disableMcpLiveBridge("MCP Live Bridge disabled for newly created project");
  }
#endif
  project_ = std::move(proj);
  currentProjectPath_.clear();
  renderer_.setProjectBasePath({});
  projectDirty_ = false;
  applyProjectMetadata(project_.metadata);
  setSingleSelection(0, project_.compositions.empty() || project_.compositions[0].elements.empty() ? -1 : 0);
  shaderEditor_.clearIfMissing(project_);
  renderer_.invalidateLocalAssets();
  renderer_.resetSimulation();
  undoStack_.clear(project_);
  updateWindowTitle();
  statusBanner_ = "Created project " + project_.metadata.name;
  if (promptSaveAsIota) {
    saveProjectAsDialog("iota");
  }
}

void EditorApp::openBundledTemplate(const iota::preset_io::BundledTemplateInfo& tpl,
                                    std::string nameOverride,
                                    int widthOverride,
                                    int heightOverride,
                                    int fpsOverride,
                                    std::string notesOverride,
                                    bool promptSaveAsIota) {
#ifdef __EMSCRIPTEN__
  statusBanner_ = "Loading template " + tpl.title + "...";
  platform::requestFetchBundledTemplate(
      tpl.file,
      [this,
       tpl,
       nameOverride = std::move(nameOverride),
       widthOverride,
       heightOverride,
       fpsOverride,
       notesOverride = std::move(notesOverride),
       promptSaveAsIota](std::vector<uint8_t> bytes) mutable {
        std::string err;
        auto loaded = iota::preset_io::loadProjectFromBundledTemplateMemory(
            bytes, tpl, std::move(nameOverride), widthOverride, heightOverride, fpsOverride, &err);
        if (!loaded) {
          statusBanner_ = "Failed to load template: " + err;
          return;
        }
        if (!notesOverride.empty()) {
          loaded->metadata.notes = std::move(notesOverride);
        }
        applyCreatedTemplateProject(std::move(*loaded), promptSaveAsIota);
      },
      [this](std::string err) { statusBanner_ = "Failed to load template: " + err; });
#else
  std::string err;
  auto loaded = iota::preset_io::loadProjectFromBundledTemplate(
      tpl, std::move(nameOverride), widthOverride, heightOverride, fpsOverride, &err);
  if (!loaded) {
    statusBanner_ = "Failed to load template: " + err;
    return;
  }
  if (!notesOverride.empty()) {
    loaded->metadata.notes = std::move(notesOverride);
  }
  applyCreatedTemplateProject(std::move(*loaded), promptSaveAsIota);
#endif
}

void EditorApp::refreshCommunityCatalog() {
  if (communityLoading_) return;
  communityLoading_ = true;
  communityError_.clear();
  communityStatus_ = "Fetching community templates...";

  const std::filesystem::path cacheDir = iota::preset_io::defaultCommunityTemplatesCacheDir();
  const std::filesystem::path cacheIndexPath = cacheDir / "index.json";
  if (communityTemplates_.empty()) {
    const auto cachedBytes = readAllBytes(cacheIndexPath);
    if (!cachedBytes.empty()) {
      std::string parseErr;
      const std::string_view sv(reinterpret_cast<const char*>(cachedBytes.data()), cachedBytes.size());
      if (auto parsed = iota::preset_io::parseCommunityCatalogJson(sv, &parseErr)) {
        communityTemplates_ = std::move(*parsed);
        communityFromCache_ = true;
      }
    }
  }

  platform::requestFetchUrl(
      iota::preset_io::kDefaultCommunityCatalogUrl,
      2u * 1024u * 1024u,
      [this, alive = asyncAlive_, cacheDir, cacheIndexPath](std::vector<uint8_t> bytes) {
        if (!alive->load(std::memory_order_acquire)) return;
        communityLoading_ = false;
        std::string parseErr;
        const std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        auto parsed = iota::preset_io::parseCommunityCatalogJson(sv, &parseErr);
        if (!parsed) {
          communityError_ = parseErr.empty() ? "Failed parsing community catalog." : parseErr;
          return;
        }
        communityTemplates_ = std::move(*parsed);
        communityFromCache_ = false;
        communityError_.clear();
        communityStatus_ = std::to_string(communityTemplates_.size()) + " template(s) available";

        std::error_code ec;
        std::filesystem::create_directories(cacheDir, ec);
        std::ofstream ofs(cacheIndexPath, std::ios::binary | std::ios::trunc);
        if (ofs) {
          ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
          ofs.close();
          platform::syncPersistentStorage();
        }
      },
      [this, alive = asyncAlive_](std::string err) {
        if (!alive->load(std::memory_order_acquire)) return;
        communityLoading_ = false;
        if (!communityTemplates_.empty()) {
          communityFromCache_ = true;
          communityStatus_ = std::to_string(communityTemplates_.size()) + " template(s) loaded";
          communityError_.clear();
        } else {
          communityError_ = "Catalog unavailable: " + err;
          communityStatus_.clear();
        }
      });
}

void EditorApp::openCommunityTemplate(const iota::preset_io::CommunityTemplateInfo& tpl,
                                      std::string nameOverride,
                                      std::string notesOverride,
                                      bool promptSaveAsIota) {
  if (communityDownloading_) return;
  const std::filesystem::path cacheDir = iota::preset_io::defaultCommunityTemplatesCacheDir();
  const std::string shaTag = tpl.archiveSha256.empty() ? std::string("latest") : tpl.archiveSha256.substr(0, 12);
  std::string safeId = tpl.id;
  for (char& ch : safeId) {
    if (ch == '/' || ch == '\\' || ch == '.') ch = '_';
  }
  const std::filesystem::path cachedArchivePath = cacheDir / iota::core::pathFromUtf8(safeId + "-" + shaTag + ".iota");

  if (const auto cachedBytes = readAllBytes(cachedArchivePath); !cachedBytes.empty()) {
    std::string err;
    if (auto loaded = iota::preset_io::loadProjectFromCommunityTemplateMemory(
            cachedBytes, tpl, nameOverride, 0, 0, 0, &err)) {
      if (!notesOverride.empty()) loaded->metadata.notes = notesOverride;
      applyCreatedTemplateProject(std::move(*loaded), promptSaveAsIota);
      return;
    }
  }

  communityDownloading_ = true;
  communityActiveId_ = tpl.title;
  communityError_.clear();
  statusBanner_ = "Downloading community template " + tpl.title + "...";

  platform::requestFetchUrl(
      tpl.archiveUrl,
      12u * 1024u * 1024u,
      [this,
       alive = asyncAlive_,
       tpl,
       cacheDir,
       cachedArchivePath,
       nameOverride = std::move(nameOverride),
       notesOverride = std::move(notesOverride),
       promptSaveAsIota](std::vector<uint8_t> bytes) mutable {
        if (!alive->load(std::memory_order_acquire)) return;
        communityDownloading_ = false;
        communityActiveId_.clear();

        std::string err;
        auto loaded = iota::preset_io::loadProjectFromCommunityTemplateMemory(
            bytes, tpl, std::move(nameOverride), 0, 0, 0, &err);
        if (!loaded) {
          communityError_ = "Failed to load template: " + err;
          statusBanner_ = communityError_;
          return;
        }

        std::error_code ec;
        std::filesystem::create_directories(cacheDir, ec);
        std::ofstream ofs(cachedArchivePath, std::ios::binary | std::ios::trunc);
        if (ofs) {
          ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
          ofs.close();
          platform::syncPersistentStorage();
        }

        if (!notesOverride.empty()) loaded->metadata.notes = std::move(notesOverride);
        applyCreatedTemplateProject(std::move(*loaded), promptSaveAsIota);
      },
      [this, alive = asyncAlive_](std::string err) {
        if (!alive->load(std::memory_order_acquire)) return;
        communityDownloading_ = false;
        communityActiveId_.clear();
        communityError_ = "Failed to download template: " + err;
        statusBanner_ = communityError_;
      });
}

bool EditorApp::loadProjectFromPath(const std::filesystem::path& path) {
#ifdef IOTA_ENABLE_MCP
  if (mcpBridgeHost_.isListening()) {
    disableMcpLiveBridge("MCP Live Bridge disabled for newly opened project");
  }
#endif
  std::string err;
  auto loaded = iota::preset_io::loadProjectFromFile(path, &err);
  if (!loaded) {
    statusBanner_ = "Failed to load preset: " + err;
    return false;
  }
  project_ = std::move(*loaded);
  if (project_.metadata.name.empty() || project_.metadata.name == "Untitled Project") {
    project_.metadata.name = iota::core::pathStemUtf8(path);
  }
  currentProjectPath_ = path;
  renderer_.setProjectBasePath(currentProjectPath_);
  projectDirty_ = false;
  applyProjectMetadata(project_.metadata);
  setSingleSelection(0, project_.compositions.empty() || project_.compositions[0].elements.empty() ? -1 : 0);
  shaderEditor_.clearIfMissing(project_);
  renderer_.invalidateLocalAssets();
  renderer_.resetSimulation();
  undoStack_.clear(project_);

  if (!project_.metadata.audioPath.empty()) {
    if (auto resolvedAudio = iota::preset_io::resolvePortableAudioPath(project_.metadata.audioPath, path);
        resolvedAudio && audio_.loadFile(*resolvedAudio)) {
      playAccumTimeSec_ = 0.0;
      audio_.pause();
    }
  }

  recordProjectInLibrary(path);
  updateWindowTitle();
  statusBanner_ = "Loaded " + iota::core::pathFilenameUtf8(path);

  std::string ext = iota::core::pathToUtf8(path.extension());
  for (char& ch : ext) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
  }
  if (ext == ".viz" && !isSmokeTest_ && !projectLibrary_.suppressVizImportNotice()) {
    lastImportedVizName_ = iota::core::pathFilenameUtf8(path);
    vizNoticeDontShowAgain_ = false;
    openVizImportNoticeModal_ = true;
  }
  return true;
}

bool EditorApp::saveCurrentProject() {
  if (currentProjectPath_.empty()) {
    return saveProjectAsDialog("iota");
  }
  project_.metadata.previewWidth = previewWidth_;
  project_.metadata.previewHeight = previewHeight_;
  project_.metadata.targetFps = currentTargetFps();
  if (!project_.metadata.audioPath.empty()) {
    project_.metadata.audioPath =
        iota::preset_io::makePortableAudioPath(project_.metadata.audioPath, currentProjectPath_);
  }
  convertExternalVideoPathsToPortable(project_, currentProjectPath_);

  std::string err;
  if (!iota::preset_io::saveProjectAutoFormat(project_, currentProjectPath_, &err)) {
    statusBanner_ = "Save failed: " + err;
    return false;
  }
  projectDirty_ = false;
  recordProjectInLibrary(currentProjectPath_);
  platform::syncPersistentStorage();
  updateWindowTitle();
  statusBanner_ = "Saved " + iota::core::pathFilenameUtf8(currentProjectPath_);
  return true;
}

bool EditorApp::saveProjectAsDialog(const char* preferredExt) {
  if (!window_) return false;
  const std::string extStr = preferredExt ? preferredExt : "iota";
  const char* title = "Save Project (.iota)";
  std::vector<platform::FileDialogFilter> filters = {
      {"Iota Project (*.iota)", "iota"},
      {"Visualizer Preset (*.viz)", "viz"},
      {"JSON Scene (*.json)", "json"},
  };
  const char* defExt = "iota";
  const char* initName = "project.iota";
  if (extStr == "viz") {
    title = "Export Preset (.viz)";
    filters = {{"Visualizer Preset (*.viz)", "viz"}};
    defExt = "viz";
    initName = "preset.viz";
  } else if (extStr == "json") {
    title = "Export Scene JSON (.json)";
    filters = {{"JSON Scene (*.json)", "json"}};
    defExt = "json";
    initName = "scene.json";
  }

#ifdef __EMSCRIPTEN__
  std::string baseName = project_.metadata.name.empty() ? "project" : project_.metadata.name;
  for (char& ch : baseName) {
    if (ch == '/' || ch == '\\' || ch == ':' || ch == '*') ch = '_';
  }
  const std::string dlName = baseName + "." + defExt;
  auto chosen = platform::showSaveFileDialog(window_, title, filters, defExt, dlName.c_str());
#else
  auto chosen = platform::showSaveFileDialog(window_, title, filters, defExt, initName);
#endif
  if (!chosen) return false;

  project_.metadata.previewWidth = previewWidth_;
  project_.metadata.previewHeight = previewHeight_;
  project_.metadata.targetFps = currentTargetFps();
  if (!project_.metadata.audioPath.empty()) {
    project_.metadata.audioPath =
        iota::preset_io::makePortableAudioPath(project_.metadata.audioPath, *chosen);
  }
  convertExternalVideoPathsToPortable(project_, *chosen);
  if (project_.metadata.name.empty() || project_.metadata.name == "Untitled Project") {
    project_.metadata.name = iota::core::pathStemUtf8(*chosen);
  }

  std::string err;
  if (!iota::preset_io::saveProjectAutoFormat(project_, *chosen, &err)) {
    statusBanner_ = "Save failed: " + err;
    return false;
  }
  currentProjectPath_ = *chosen;
  renderer_.setProjectBasePath(currentProjectPath_);
  projectDirty_ = false;
  recordProjectInLibrary(*chosen);
  platform::syncPersistentStorage();
  platform::triggerWebFileDownload(*chosen, iota::core::pathFilenameUtf8(*chosen));
  updateWindowTitle();
  statusBanner_ = "Saved " + iota::core::pathFilenameUtf8(*chosen);
  return true;
}

void EditorApp::actionOpenPreset() {
  if (!window_) return;
  static constexpr platform::FileDialogFilter kFilters[] = {
      {"Iota & Presets (*.iota;*.viz;*.json;*.txt)", "iota;viz;json;txt"},
      {"All Files (*.*)", "*"},
  };
  platform::requestOpenFile(
      window_,
      "Open Project / Visualizer Preset (.iota / .viz / .json)",
      kFilters,
      [this](std::filesystem::path chosen) { loadProjectFromPath(chosen); });
}

void EditorApp::actionSavePreset(bool asViz) {
  saveProjectAsDialog(asViz ? "viz" : "json");
}

void EditorApp::actionOpenAudio() {
  if (!window_) return;
  static constexpr platform::FileDialogFilter kFilters[] = {
      {"Audio Files (*.mp3;*.wav;*.flac;*.ogg;*.m4a;*.aac;*.opus)", "mp3;wav;flac;ogg;m4a;aac;opus"},
      {"All Files (*.*)", "*"},
  };
  platform::requestOpenAudioFile(
      window_,
      "Open Audio Track",
      kFilters,
      [this](std::filesystem::path chosen) {
        std::string err;
        if (audio_.loadFile(chosen, &err)) {
          const std::string pathStr = iota::core::pathToUtf8(chosen);
          const std::string fname = iota::core::pathFilenameUtf8(chosen);
          project_.metadata.audioPath = pathStr;
          project_.metadata.audioAssets[fname] = pathStr;
          playAccumTimeSec_ = 0.0;
          renderer_.resetSimulation();
          audio_.play();
          pushUndoState("Link Audio Track");
          statusBanner_ = "Playing " + fname;
        } else {
          statusBanner_ = "Audio load failed: " + err;
        }
      },
      [this](platform::DecodedAudioPayload payload) {
        loadDecodedAudioTrack(std::move(payload));
      },
      [this](std::string errMsg) {
        statusBanner_ = "Audio load failed: " + errMsg;
      });
}

bool EditorApp::loadDecodedAudioTrack(platform::DecodedAudioPayload payload) {
  iota::audio::AudioTrackData track;
  track.sampleRate = std::max(8000, payload.sampleRate);
  track.channels = 2;
  track.filePath = payload.filename;
  track.title = iota::core::pathStemUtf8(iota::core::pathFromUtf8(payload.filename));
  track.interleavedPcm = std::move(payload.interleavedPcm);
  iota::audio::rebuildMonoAndDuration(track);
  std::string err;
  if (!audio_.loadTrack(std::move(track), &err)) {
    statusBanner_ = "Audio load failed: " + err;
    return false;
  }
  project_.metadata.audioPath = payload.filename;
  project_.metadata.audioAssets[payload.filename] = payload.filename;
  playAccumTimeSec_ = 0.0;
  renderer_.resetSimulation();
  platform::resumeWebAudioContext();
  audio_.play();
  pushUndoState("Link Audio Track");
  statusBanner_ = "Playing " + payload.filename;
  return true;
}

#ifdef __EMSCRIPTEN__
void EditorApp::handleDroppedOrPickedFile(const std::filesystem::path& path) {
  std::string ext = iota::core::pathToUtf8(path.extension());
  for (char& ch : ext) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
  }
  if (ext == ".iota" || ext == ".viz" || ext == ".json" || ext == ".txt") {
    loadProjectFromPath(path);
    return;
  }
  if (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" ||
      ext == ".m4a" || ext == ".aac" || ext == ".opus") {
    std::string err;
    if (audio_.loadFile(path, &err)) {
      const std::string fname = iota::core::pathFilenameUtf8(path);
      project_.metadata.audioPath = fname;
      playAccumTimeSec_ = 0.0;
      renderer_.resetSimulation();
      platform::resumeWebAudioContext();
      audio_.play();
      pushUndoState("Drop Audio Track");
      statusBanner_ = "Playing " + fname;
    } else {
      statusBanner_ = "Audio drop failed: " + err;
    }
    return;
  }
  auto bytes = readAllBytes(path);
  if (bytes.empty()) {
    statusBanner_ = "Dropped file was empty";
    return;
  }
  const std::string fname = iota::core::pathFilenameUtf8(path);
  project_.localAssets[fname] = std::move(bytes);
  renderer_.invalidateLocalAssets();
  if (ext == ".glsl" || ext == ".frag" || ext == ".vert" || ext == ".fsh" || ext == ".vsh" || ext == ".fs" || ext == ".vs") {
    pushUndoState("Drop Shader Asset");
    openShaderInEditor(fname);
    statusBanner_ = "Imported local:" + fname + " into Shader Editor";
  } else {
    assetBrowserState_.selectedKind = BrowserItemKind::LocalImage;
    assetBrowserState_.selectedLabel = fname;
    assetBrowserState_.selectedUri = "local:" + fname;
    pushUndoState("Drop Local Asset");
    statusBanner_ = "Imported asset local:" + fname;
  }
}
#endif

void EditorApp::actionLoadBuiltinTestTone(float freqHz) {
  auto track = iota::audio::createSyntheticSineTrack(freqHz, 8.0, 44100, 0.35f, "110 Hz Synth Test Tone");
  audio_.loadTrack(std::move(track));
  playAccumTimeSec_ = 0.0;
}

#ifdef IOTA_ENABLE_MCP

class EditorLiveStudioTarget final : public iota::mcp::IStudioBridgeTarget {
 public:
  explicit EditorLiveStudioTarget(EditorApp& app) noexcept : app_(app) {}

  bool isLiveStudio() const noexcept override { return true; }
  iota::model::Project& project() noexcept override { return app_.project_; }
  const iota::model::Project& project() const noexcept override { return app_.project_; }
  iota::audio::AudioEngine& audio() noexcept override { return app_.audio_; }
  const iota::audio::AudioEngine& audio() const noexcept override { return app_.audio_; }
  std::filesystem::path currentProjectPath() const override { return app_.currentProjectPath_; }

  bool loadProject(const std::filesystem::path& path,
                   std::string* outError,
                   std::filesystem::path* outWorkingCopyPath) override {
    std::string err;
    auto loaded = iota::preset_io::loadProjectFromFile(path, &err);
    if (!loaded) {
      if (outError) *outError = err;
      return false;
    }

    if (loaded->metadata.name.empty() || loaded->metadata.name == "Untitled Project") {
      loaded->metadata.name = iota::core::pathStemUtf8(path);
    }

    std::filesystem::path nextPath = path;
    std::filesystem::path origPath;
    if (!iota::mcp::isMcpWorkingCopyPath(path)) {
      const auto copyPath = iota::mcp::computeMcpWorkingCopyPath(path);
      if (!iota::preset_io::saveProjectAutoFormat(*loaded, copyPath, &err)) {
        if (outError) *outError = "Failed to create MCP working copy: " + err;
        return false;
      }
      origPath = path;
      nextPath = copyPath;
    }

    app_.project_ = std::move(*loaded);
    app_.mcpOriginalProjectPath_ = std::move(origPath);
    app_.currentProjectPath_ = nextPath;
    app_.renderer_.setProjectBasePath(nextPath);
    app_.projectDirty_ = false;
    app_.applyProjectMetadata(app_.project_.metadata);
    app_.setSingleSelection(
        0, app_.project_.compositions.empty() || app_.project_.compositions[0].elements.empty() ? -1 : 0);
    app_.renderer_.invalidateLocalAssets();
    app_.renderer_.resetSimulation();
    app_.undoStack_.clear(app_.project_);

    if (!app_.project_.metadata.audioPath.empty()) {
      if (auto resolvedAudio = iota::preset_io::resolvePortableAudioPath(app_.project_.metadata.audioPath, path);
          resolvedAudio && app_.audio_.loadFile(*resolvedAudio)) {
        app_.playAccumTimeSec_ = 0.0;
        app_.audio_.pause();
      }
    }

    app_.recordProjectInLibrary(nextPath);
    app_.updateWindowTitle();
    app_.statusBanner_ = "MCP Opened Working Copy: " + iota::core::pathFilenameUtf8(nextPath);
    if (outWorkingCopyPath) {
      *outWorkingCopyPath = nextPath;
    }
    return true;
  }

  bool createNewProject(iota::model::Project project,
                        const std::string& undoLabel) override {
    app_.project_ = std::move(project);
    app_.currentProjectPath_.clear();
    app_.renderer_.setProjectBasePath({});
    app_.mcpOriginalProjectPath_.clear();
    app_.projectDirty_ = true;
    app_.applyProjectMetadata(app_.project_.metadata);
    app_.setSingleSelection(
        0, app_.project_.compositions.empty() || app_.project_.compositions[0].elements.empty() ? -1 : 0);
    app_.renderer_.invalidateLocalAssets();
    app_.renderer_.resetSimulation();
    app_.pushUndoState(undoLabel);
    app_.updateWindowTitle();
    app_.statusBanner_ = undoLabel;
    return true;
  }

  bool saveProject(const std::filesystem::path& path,
                   bool allowVizOverwrite,
                   std::string* outError,
                   std::filesystem::path* outSavedPath) override {
    const std::filesystem::path target = path.empty() ? app_.currentProjectPath_ : path;
    if (target.empty()) {
      if (outError) *outError = "No target path provided and current project has not been saved yet.";
      return false;
    }
    if (iota::mcp::isVizExtension(target) && !allowVizOverwrite && iota::core::pathExistsNoThrow(target)) {
      if (outError) {
        *outError =
            "Refusing to overwrite legacy .viz template '" + iota::core::pathToUtf8(target) +
            "' without allow_viz_overwrite=true. Save to a .iota path instead.";
      }
      return false;
    }

    app_.project_.metadata.previewWidth = app_.previewWidth_;
    app_.project_.metadata.previewHeight = app_.previewHeight_;
    app_.project_.metadata.targetFps = std::clamp(app_.exportCfg_.fps, 15, 120);

    std::string err;
    if (!iota::preset_io::saveProjectAutoFormat(app_.project_, target, &err)) {
      if (outError) *outError = err;
      return false;
    }
    app_.currentProjectPath_ = target;
    app_.renderer_.setProjectBasePath(target);
    app_.projectDirty_ = false;
    app_.recordProjectInLibrary(target);
    app_.updateWindowTitle();
    app_.statusBanner_ = "MCP Saved " + iota::core::pathFilenameUtf8(target);
    if (outSavedPath) {
      *outSavedPath = target;
    }
    return true;
  }

  void commitEdit(const std::string& label,
                  bool invalidateAssets,
                  bool resetSim) override {
    app_.clampSelectionToProject();
    if (invalidateAssets) {
      app_.renderer_.invalidateLocalAssets();
    }
    if (resetSim) {
      app_.renderer_.resetSimulation();
    }
    app_.pushUndoState(label.empty() ? "MCP Edit" : label);
    app_.statusBanner_ = label.empty() ? "MCP Edit" : label;
  }

  bool canUndo() const noexcept override { return app_.undoStack_.canUndo(); }
  bool canRedo() const noexcept override { return app_.undoStack_.canRedo(); }

  bool undo(std::string* outLabel) override {
    if (!app_.undoStack_.canUndo()) {
      return false;
    }
    const std::string desc = app_.undoStack_.undoDescription();
    app_.actionUndo();
    if (outLabel) *outLabel = desc;
    return true;
  }

  bool redo(std::string* outLabel) override {
    if (!app_.undoStack_.canRedo()) {
      return false;
    }
    const std::string desc = app_.undoStack_.redoDescription();
    app_.actionRedo();
    if (outLabel) *outLabel = desc;
    return true;
  }

  bool renderPreviewPng(int width,
                        int height,
                        double timeSec,
                        int preRollFrames,
                        bool fxaa,
                        std::vector<uint8_t>& outPng,
                        iota::engine::RenderFrameStats& outStats,
                        std::string* outError,
                        std::string targetCompositionId = {}) override {
    const int w = std::clamp(width > 0 ? width : app_.previewWidth_, 64, 4096);
    const int h = std::clamp(height > 0 ? height : app_.previewHeight_, 64, 4096);
    const int roll = std::clamp(preRollFrames, 0, 120);
    const double tTarget = std::max(0.0, timeSec);
    const float dt = 1.0f / static_cast<float>(std::clamp(app_.exportCfg_.fps, 15, 120));

    app_.renderer_.resetSimulation();
    iota::rhi::RenderTargetHandle finalRt{};
    for (int i = -roll; i <= 0; ++i) {
      const double tFrame = std::max(0.0, tTarget + static_cast<double>(i) * dt);
      iota::engine::FrameTiming timing;
      timing.dt = dt;
      timing.totalTimeSec = tFrame;
      timing.playAccumTimeSec = tFrame;
      timing.isExporting = true;
      timing.visOffsetMs = app_.visOffsetMs_;
      timing.fxaaEnabled = fxaa;
      timing.fpsStat = static_cast<float>(std::clamp(app_.exportCfg_.fps, 15, 120));
      timing.targetCompositionId = targetCompositionId;

      finalRt = app_.renderer_.renderFrame(app_.project_, app_.audio_, timing, w, h, {}, &outStats);
      if (!finalRt) {
        if (outError) *outError = "SceneRenderer returned null render target.";
        return false;
      }
    }

    std::vector<uint8_t> rgba;
    int rw = 0;
    int rh = 0;
    if (!app_.device_->readRenderTargetRgba(finalRt, rw, rh, rgba, true) || rw != w || rh != h) {
      if (outError) *outError = "Failed to read rendered preview framebuffer.";
      return false;
    }

    outPng = iota::mcp::encodeRgbaToPng(rw, rh, rgba);
    if (outPng.empty()) {
      if (outError) *outError = "PNG compression failed.";
      return false;
    }
    return true;
  }

  bool exportVideo(const iota::export_video::ExportSettings& settings,
                   std::string* outError,
                   std::string* outEncoderUsed,
                   bool* outUsedFallback,
                   std::string* outFallbackNotice) override {
    iota::export_video::ExportSettings effective = settings;
    effective.visOffsetMs = app_.visOffsetMs_;
    iota::export_video::VideoExportSession session;
    if (!session.begin(effective, app_.audio_, outError)) {
      return false;
    }
    if (outEncoderUsed) *outEncoderUsed = session.activeEncoderDisplayName();
    if (outUsedFallback) *outUsedFallback = session.usedCpuFallback();
    if (outFallbackNotice) *outFallbackNotice = session.fallbackNotice();

    app_.renderer_.resetSimulation();
    while (!session.isDone()) {
      if (!session.stepFrame(*app_.device_, app_.renderer_, app_.project_, app_.audio_, outError)) {
        session.cancel();
        return false;
      }
    }
    const bool fin = session.finish(outError);
    app_.renderer_.resetSimulation();
    return fin;
  }

  bool controlPlayback(std::string_view action,
                       std::optional<double> seekSec,
                       std::string* outError) override {
    if (seekSec.has_value()) {
      const double clamped = std::max(0.0, *seekSec);
      app_.audio_.seekSeconds(clamped);
      app_.playAccumTimeSec_ = clamped;
    }
    if (action == "play") {
      app_.audio_.play();
    } else if (action == "pause") {
      app_.audio_.pause();
    } else if (action == "stop") {
      app_.audio_.stop();
      app_.playAccumTimeSec_ = 0.0;
    } else if (action == "toggle") {
      if (app_.audio_.isPlaying()) app_.audio_.pause();
      else app_.audio_.play();
    } else if (action == "seek") {
      if (!seekSec.has_value()) {
        if (outError) *outError = "Action 'seek' requires seek_sec.";
        return false;
      }
    } else if (!action.empty()) {
      if (outError) *outError = "Unknown playback action: " + std::string(action);
      return false;
    }
    return true;
  }

  int previewWidth() const noexcept override { return app_.previewWidth_; }
  int previewHeight() const noexcept override { return app_.previewHeight_; }
  int targetFps() const noexcept override { return std::clamp(app_.exportCfg_.fps, 15, 120); }

  void setPreviewMetrics(int width, int height, int fps) override {
    if (width > 0) {
      app_.previewWidth_ = std::clamp(width, 64, 4096);
      app_.project_.metadata.previewWidth = app_.previewWidth_;
    }
    if (height > 0) {
      app_.previewHeight_ = std::clamp(height, 64, 4096);
      app_.project_.metadata.previewHeight = app_.previewHeight_;
    }
    if (fps > 0) {
      app_.exportCfg_.fps = std::clamp(fps, 15, 120);
      app_.project_.metadata.targetFps = app_.exportCfg_.fps;
    }
  }

 private:
  EditorApp& app_;
};

bool EditorApp::enableMcpLiveBridge() {
  if (mcpBridgeHost_.isListening()) {
    return true;
  }

  if (!currentProjectPath_.empty() && !iota::mcp::isMcpWorkingCopyPath(currentProjectPath_)) {
    const std::filesystem::path copyPath = iota::mcp::computeMcpWorkingCopyPath(currentProjectPath_);
    project_.metadata.previewWidth = previewWidth_;
    project_.metadata.previewHeight = previewHeight_;
    project_.metadata.targetFps = std::clamp(exportCfg_.fps, 15, 120);

    std::string saveErr;
    if (!iota::preset_io::saveProjectAutoFormat(project_, copyPath, &saveErr)) {
      statusBanner_ = "Failed to create MCP working copy: " + saveErr;
      return false;
    }
    mcpOriginalProjectPath_ = currentProjectPath_;
    currentProjectPath_ = copyPath;
    renderer_.setProjectBasePath(currentProjectPath_);
    projectDirty_ = false;
    recordProjectInLibrary(copyPath);
  }

  pushUndoState("Before MCP Live Bridge");

  if (!mcpBridgeHost_.start()) {
    statusBanner_ = "Failed to start MCP Live Bridge listener.";
    return false;
  }

  updateWindowTitle();
  if (!currentProjectPath_.empty()) {
    statusBanner_ = "MCP Live Bridge enabled (" + iota::core::pathFilenameUtf8(currentProjectPath_) + ")";
  } else {
    statusBanner_ = "MCP Live Bridge enabled";
  }
  return true;
}

void EditorApp::disableMcpLiveBridge(std::string_view reason) {
  mcpBridgeHost_.stop();
  mcpOriginalProjectPath_.clear();
  updateWindowTitle();
  if (!reason.empty()) {
    statusBanner_ = std::string(reason);
  }
}

void EditorApp::pollMcpLiveBridge() {
  if (!mcpBridgeHost_.isListening()) {
    return;
  }
  EditorLiveStudioTarget target(*this);
  const uint64_t handled = mcpBridgeHost_.requestsHandled();
  mcpBridgeHost_.pollAndDispatch(
      [&](const nlohmann::json& req) {
        return iota::mcp::executeTargetBridgeRequest(target, req, handled);
      },
      8);
}

#endif  // IOTA_ENABLE_MCP

std::string EditorApp::activeCompositionDisplayName() const {
  if (project_.compositions.empty()) {
    return {};
  }
  int idx = selectedCompIdx_;
  if (idx < 0 || idx >= static_cast<int>(project_.compositions.size())) {
    idx = 0;
  }
  return project_.compositions[static_cast<size_t>(idx)].displayName;
}

void EditorApp::persistDiscordSettings() {
  if (!isSmokeTest_) {
    projectLibrary_.save(iota::preset_io::ProjectLibrary::defaultRegistryPath());
  }
}

void EditorApp::updateDiscordPresence(double nowWallSec, bool isMinimized) {
  if (isSmokeTest_) {
    return;
  }
  constexpr double kIdleTimeoutSec = 60.0;
  iota::discord::PresenceSnapshot snapshot;
  snapshot.compositionName = activeCompositionDisplayName();

#ifdef IOTA_ENABLE_VIDEO_EXPORT
  if (exportSession_.isActive()) {
    snapshot.state = iota::discord::PresenceActivityState::Exporting;
    snapshot.exportEncodedFrames = exportSession_.encodedFrames();
    snapshot.exportTotalFrames = exportSession_.totalFrames();
  } else
#endif
  if (audio_.isPlaying()) {
    snapshot.state = iota::discord::PresenceActivityState::Previewing;
  } else if (isMinimized || (nowWallSec - lastUserActivityWallSec_ >= kIdleTimeoutSec)) {
    snapshot.state = iota::discord::PresenceActivityState::Idle;
  } else {
    snapshot.state = iota::discord::PresenceActivityState::Editing;
  }

  discordPresence_.updateState(snapshot);
  discordPresence_.tick(nowWallSec);
}

}  // namespace iota::studio
