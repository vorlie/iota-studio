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

#include "iota/core/system_metrics.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten/heap.h>
#include <malloc.h>
#endif

namespace iota::core {

namespace {

#if defined(__linux__) || defined(_WIN32)
// Minimal C ABI subset for NVIDIA NVML loaded dynamically at runtime.
constexpr int kNvmlSuccess = 0;
constexpr unsigned int kNvmlTemperatureGpu = 0;

struct NvmlDeviceOpaque;
using NvmlDevice = NvmlDeviceOpaque*;
using NvmlReturn = int;

struct NvmlUtilization {
  unsigned int gpu = 0;
  unsigned int memory = 0;
};

struct NvmlMemory {
  unsigned long long total = 0;
  unsigned long long free = 0;
  unsigned long long used = 0;
};

struct NvmlDynamicApi {
#if defined(_WIN32)
  HMODULE lib = nullptr;
#else
  void* lib = nullptr;
#endif
  bool attempted = false;
  bool initialized = false;
  NvmlDevice device0 = nullptr;

  NvmlReturn (*nvmlInit_v2)() = nullptr;
  NvmlReturn (*nvmlShutdown)() = nullptr;
  NvmlReturn (*nvmlDeviceGetHandleByIndex_v2)(unsigned int, NvmlDevice*) = nullptr;
  NvmlReturn (*nvmlDeviceGetUtilizationRates)(NvmlDevice, NvmlUtilization*) = nullptr;
  NvmlReturn (*nvmlDeviceGetMemoryInfo)(NvmlDevice, NvmlMemory*) = nullptr;
  NvmlReturn (*nvmlDeviceGetTemperature)(NvmlDevice, unsigned int, unsigned int*) = nullptr;

  template <typename Fn>
  static bool loadSym(
#if defined(_WIN32)
      HMODULE mod,
#else
      void* mod,
#endif
      const char* name,
      Fn& out) noexcept {
#if defined(_WIN32)
    out = reinterpret_cast<Fn>(GetProcAddress(mod, name));
#else
    out = reinterpret_cast<Fn>(dlsym(mod, name));
#endif
    return out != nullptr;
  }

  void ensureInit() noexcept {
    if (attempted) return;
    attempted = true;
#if defined(_WIN32)
    lib = LoadLibraryA("nvml.dll");
#else
    lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
      lib = dlopen("libnvidia-ml.so", RTLD_LAZY | RTLD_LOCAL);
    }
#endif
    if (!lib) return;

    if (!loadSym(lib, "nvmlInit_v2", nvmlInit_v2) ||
        !loadSym(lib, "nvmlDeviceGetHandleByIndex_v2", nvmlDeviceGetHandleByIndex_v2)) {
      shutdown();
      return;
    }
    loadSym(lib, "nvmlShutdown", nvmlShutdown);
    loadSym(lib, "nvmlDeviceGetUtilizationRates", nvmlDeviceGetUtilizationRates);
    loadSym(lib, "nvmlDeviceGetMemoryInfo", nvmlDeviceGetMemoryInfo);
    loadSym(lib, "nvmlDeviceGetTemperature", nvmlDeviceGetTemperature);

    if (nvmlInit_v2() != kNvmlSuccess) {
      shutdown();
      return;
    }
    initialized = true;
    if (nvmlDeviceGetHandleByIndex_v2(0, &device0) != kNvmlSuccess) {
      device0 = nullptr;
    }
  }

  bool poll(SystemMetricsSnapshot& snap) const noexcept {
    if (!initialized || !device0) return false;
    bool gotAny = false;
    if (nvmlDeviceGetUtilizationRates) {
      NvmlUtilization util{};
      if (nvmlDeviceGetUtilizationRates(device0, &util) == kNvmlSuccess) {
        snap.hasGpuUsage = true;
        snap.gpuUsagePercent = std::clamp(static_cast<float>(util.gpu), 0.0f, 100.0f);
        gotAny = true;
      }
    }
    if (nvmlDeviceGetMemoryInfo) {
      NvmlMemory mem{};
      if (nvmlDeviceGetMemoryInfo(device0, &mem) == kNvmlSuccess && mem.total > 0) {
        snap.hasGpuVram = true;
        snap.gpuVramTotalBytes = static_cast<uint64_t>(mem.total);
        snap.gpuVramUsedBytes = static_cast<uint64_t>(mem.used);
        gotAny = true;
      }
    }
    if (nvmlDeviceGetTemperature) {
      unsigned int temp = 0;
      if (nvmlDeviceGetTemperature(device0, kNvmlTemperatureGpu, &temp) == kNvmlSuccess) {
        snap.hasGpuTemp = true;
        snap.gpuTempC = static_cast<float>(temp);
        gotAny = true;
      }
    }
    return gotAny;
  }

  void shutdown() noexcept {
    if (initialized && nvmlShutdown) {
      nvmlShutdown();
    }
    initialized = false;
    device0 = nullptr;
    if (lib) {
#if defined(_WIN32)
      FreeLibrary(lib);
#else
      dlclose(lib);
#endif
      lib = nullptr;
    }
  }
};
#endif

#if defined(__linux__)
bool readUint64File(const std::filesystem::path& path, uint64_t& outVal) noexcept {
  std::ifstream f(path);
  if (!f.is_open()) return false;
  uint64_t val = 0;
  if (!(f >> val)) return false;
  outVal = val;
  return true;
}

bool readProcMemKbValue(const std::string& line, const char* prefix, uint64_t& outBytes) noexcept {
  const size_t prefixLen = std::strlen(prefix);
  if (line.compare(0, prefixLen, prefix) != 0) return false;
  const char* p = line.c_str() + prefixLen;
  while (*p == ' ' || *p == '\t') ++p;
  char* endPtr = nullptr;
  const unsigned long long kb = std::strtoull(p, &endPtr, 10);
  if (endPtr == p) return false;
  outBytes = static_cast<uint64_t>(kb) * 1024ULL;
  return true;
}

bool readSelfCpuJiffies(uint64_t& outJiffies) noexcept {
  std::ifstream f("/proc/self/stat");
  if (!f.is_open()) return false;
  std::string line;
  std::getline(f, line);
  const size_t rparen = line.rfind(')');
  if (rparen == std::string::npos || rparen + 2 >= line.size()) return false;
  std::istringstream iss(line.substr(rparen + 2));
  // Fields after "(comm) ": state(0), ppid(1), pgrp(2), session(3), tty(4), tpgid(5),
  // flags(6), minflt(7), cminflt(8), majflt(9), cmajflt(10), utime(11), stime(12)
  std::string tok;
  uint64_t utime = 0;
  uint64_t stime = 0;
  for (int idx = 0; idx <= 12; ++idx) {
    if (!(iss >> tok)) return false;
    if (idx == 11) utime = std::strtoull(tok.c_str(), nullptr, 10);
    if (idx == 12) stime = std::strtoull(tok.c_str(), nullptr, 10);
  }
  outJiffies = utime + stime;
  return true;
}

bool readSystemCpuJiffies(uint64_t& outTotal, uint64_t& outIdle) noexcept {
  std::ifstream f("/proc/stat");
  if (!f.is_open()) return false;
  std::string line;
  if (!std::getline(f, line)) return false;
  if (line.compare(0, 4, "cpu ") != 0) return false;
  std::istringstream iss(line.substr(4));
  uint64_t vals[10]{};
  int count = 0;
  while (count < 10 && (iss >> vals[count])) {
    ++count;
  }
  if (count < 4) return false;
  uint64_t total = 0;
  for (int i = 0; i < count; ++i) total += vals[i];
  const uint64_t idle = vals[3] + (count > 4 ? vals[4] : 0);
  outTotal = total;
  outIdle = idle;
  return true;
}
#endif

}  // namespace

struct SystemMetricsSampler::Impl {
  SystemMetricsSnapshot snap{};
  bool hasSampledOnce = false;
  double lastSampleWallSec = -1e9;

#if defined(__linux__)
  long clkTck = 100;
  bool hasPrevProcCpu = false;
  uint64_t prevProcJiffies = 0;
  double prevProcWallSec = 0.0;

  bool hasPrevSysCpu = false;
  uint64_t prevSysTotal = 0;
  uint64_t prevSysIdle = 0;

  NvmlDynamicApi nvml;
  bool drmScanned = false;
  std::filesystem::path drmBusyPath;
  std::filesystem::path drmVramUsedPath;
  std::filesystem::path drmVramTotalPath;
  std::filesystem::path drmTempPath;

  void discoverDrmPaths() noexcept {
    if (drmScanned) return;
    drmScanned = true;
    std::error_code ec;
    const std::filesystem::path drmRoot("/sys/class/drm");
    if (!std::filesystem::exists(drmRoot, ec)) return;

    std::vector<std::filesystem::path> cards;
    for (const auto& entry : std::filesystem::directory_iterator(drmRoot, ec)) {
      const std::string name = entry.path().filename().string();
      if (name.rfind("card", 0) == 0 && name.find('-') == std::string::npos) {
        cards.push_back(entry.path());
      }
    }
    std::sort(cards.begin(), cards.end());

    for (const auto& card : cards) {
      const auto devDir = card / "device";
      const auto busy = devDir / "gpu_busy_percent";
      const auto vramUsed = devDir / "mem_info_vram_used";
      const auto vramTotal = devDir / "mem_info_vram_total";
      const bool hasBusy = std::filesystem::exists(busy, ec);
      const bool hasVram = std::filesystem::exists(vramUsed, ec) && std::filesystem::exists(vramTotal, ec);
      if (!hasBusy && !hasVram) continue;

      if (hasBusy) drmBusyPath = busy;
      if (hasVram) {
        drmVramUsedPath = vramUsed;
        drmVramTotalPath = vramTotal;
      }
      const auto hwmonDir = devDir / "hwmon";
      if (std::filesystem::exists(hwmonDir, ec)) {
        for (const auto& hm : std::filesystem::directory_iterator(hwmonDir, ec)) {
          const auto t1 = hm.path() / "temp1_input";
          if (std::filesystem::exists(t1, ec)) {
            drmTempPath = t1;
            break;
          }
        }
      }
      break;
    }
  }
#elif defined(_WIN32)
  bool hasPrevProcCpu = false;
  uint64_t prevProcKernel = 0;
  uint64_t prevProcUser = 0;
  double prevProcWallSec = 0.0;

  bool hasPrevSysCpu = false;
  uint64_t prevSysIdle = 0;
  uint64_t prevSysKernel = 0;
  uint64_t prevSysUser = 0;

  NvmlDynamicApi nvml;

  bool dxgiAttempted = false;
  HMODULE dxgiMod = nullptr;
  IDXGIAdapter3* dxgiAdapter3 = nullptr;
  uint64_t dxgiDedicatedTotal = 0;

  bool pdhAttempted = false;
  HMODULE pdhMod = nullptr;
  PDH_HQUERY pdhQuery = nullptr;
  PDH_HCOUNTER pdhGpuCounter = nullptr;
  bool pdhPrimed = false;
  using FnPdhOpenQueryW = PDH_STATUS(WINAPI*)(LPCWSTR, DWORD_PTR, PDH_HQUERY*);
  using FnPdhCloseQuery = PDH_STATUS(WINAPI*)(PDH_HQUERY);
  using FnPdhAddEnglishCounterW = PDH_STATUS(WINAPI*)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER*);
  using FnPdhCollectQueryData = PDH_STATUS(WINAPI*)(PDH_HQUERY);
  using FnPdhGetFormattedCounterArrayW =
      PDH_STATUS(WINAPI*)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
  FnPdhCloseQuery pPdhCloseQuery = nullptr;
  FnPdhCollectQueryData pPdhCollectQueryData = nullptr;
  FnPdhGetFormattedCounterArrayW pPdhGetFormattedCounterArrayW = nullptr;

  void ensureDxgi() noexcept {
    if (dxgiAttempted) return;
    dxgiAttempted = true;
    dxgiMod = LoadLibraryA("dxgi.dll");
    if (!dxgiMod) return;
    using FnCreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto pCreateFactory =
        reinterpret_cast<FnCreateDXGIFactory1>(GetProcAddress(dxgiMod, "CreateDXGIFactory1"));
    if (!pCreateFactory) {
      FreeLibrary(dxgiMod);
      dxgiMod = nullptr;
      return;
    }

    IDXGIFactory1* factory = nullptr;
    if (FAILED(pCreateFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) {
      FreeLibrary(dxgiMod);
      dxgiMod = nullptr;
      return;
    }

    IDXGIAdapter3* bestAdapter = nullptr;
    uint64_t bestDedicated = 0;
    for (UINT idx = 0;; ++idx) {
      IDXGIAdapter1* adapter1 = nullptr;
      if (factory->EnumAdapters1(idx, &adapter1) == DXGI_ERROR_NOT_FOUND) break;
      if (!adapter1) continue;
      DXGI_ADAPTER_DESC1 desc{};
      if (SUCCEEDED(adapter1->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
        IDXGIAdapter3* adapter3 = nullptr;
        if (SUCCEEDED(adapter1->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&adapter3))) &&
            adapter3) {
          const uint64_t ded = static_cast<uint64_t>(desc.DedicatedVideoMemory);
          if (!bestAdapter || ded > bestDedicated) {
            if (bestAdapter) bestAdapter->Release();
            bestAdapter = adapter3;
            bestDedicated = ded;
          } else {
            adapter3->Release();
          }
        }
      }
      adapter1->Release();
    }
    factory->Release();
    dxgiAdapter3 = bestAdapter;
    dxgiDedicatedTotal = bestDedicated;
  }

  void ensurePdh() noexcept {
    if (pdhAttempted) return;
    pdhAttempted = true;
    pdhMod = LoadLibraryA("pdh.dll");
    if (!pdhMod) return;

    auto pOpenQuery = reinterpret_cast<FnPdhOpenQueryW>(GetProcAddress(pdhMod, "PdhOpenQueryW"));
    auto pAddCounter =
        reinterpret_cast<FnPdhAddEnglishCounterW>(GetProcAddress(pdhMod, "PdhAddEnglishCounterW"));
    pPdhCloseQuery = reinterpret_cast<FnPdhCloseQuery>(GetProcAddress(pdhMod, "PdhCloseQuery"));
    pPdhCollectQueryData =
        reinterpret_cast<FnPdhCollectQueryData>(GetProcAddress(pdhMod, "PdhCollectQueryData"));
    pPdhGetFormattedCounterArrayW = reinterpret_cast<FnPdhGetFormattedCounterArrayW>(
        GetProcAddress(pdhMod, "PdhGetFormattedCounterArrayW"));

    if (!pOpenQuery || !pAddCounter || !pPdhCloseQuery || !pPdhCollectQueryData || !pPdhGetFormattedCounterArrayW) {
      shutdownPdh();
      return;
    }
    if (pOpenQuery(nullptr, 0, &pdhQuery) != ERROR_SUCCESS || !pdhQuery) {
      shutdownPdh();
      return;
    }
    if (pAddCounter(pdhQuery, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &pdhGpuCounter) !=
        ERROR_SUCCESS) {
      shutdownPdh();
      return;
    }
    if (pPdhCollectQueryData(pdhQuery) == ERROR_SUCCESS) {
      pdhPrimed = true;
    }
  }

  void shutdownPdh() noexcept {
    if (pdhQuery && pPdhCloseQuery) {
      pPdhCloseQuery(pdhQuery);
    }
    pdhQuery = nullptr;
    pdhGpuCounter = nullptr;
    pdhPrimed = false;
    if (pdhMod) {
      FreeLibrary(pdhMod);
      pdhMod = nullptr;
    }
  }
#endif

  Impl() {
    snap.logicalCpuCores = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
#if defined(__linux__)
    const long tck = sysconf(_SC_CLK_TCK);
    if (tck > 0) clkTck = tck;
#endif
  }

  ~Impl() {
#if defined(__linux__)
    nvml.shutdown();
#elif defined(_WIN32)
    nvml.shutdown();
    shutdownPdh();
    if (dxgiAdapter3) {
      dxgiAdapter3->Release();
      dxgiAdapter3 = nullptr;
    }
    if (dxgiMod) {
      FreeLibrary(dxgiMod);
      dxgiMod = nullptr;
    }
#endif
  }

  void pollNow(double nowWallSec) {
    lastSampleWallSec = nowWallSec;
    hasSampledOnce = true;

#if defined(__linux__)
    // 1. Process RAM
    {
      std::ifstream f("/proc/self/status");
      std::string line;
      uint64_t rss = 0;
      uint64_t hwm = 0;
      bool gotRss = false;
      bool gotHwm = false;
      while (std::getline(f, line)) {
        if (!gotRss && readProcMemKbValue(line, "VmRSS:", rss)) gotRss = true;
        else if (!gotHwm && readProcMemKbValue(line, "VmHWM:", hwm)) gotHwm = true;
        if (gotRss && gotHwm) break;
      }
      if (gotRss) {
        snap.hasProcessRam = true;
        snap.processRamBytes = rss;
        snap.processPeakRamBytes = gotHwm ? std::max(hwm, rss) : rss;
      }
    }

    // 2. System RAM
    {
      std::ifstream f("/proc/meminfo");
      std::string line;
      uint64_t total = 0;
      uint64_t avail = 0;
      uint64_t freeMem = 0;
      bool gotTotal = false;
      bool gotAvail = false;
      bool gotFree = false;
      while (std::getline(f, line)) {
        if (!gotTotal && readProcMemKbValue(line, "MemTotal:", total)) gotTotal = true;
        else if (!gotAvail && readProcMemKbValue(line, "MemAvailable:", avail)) gotAvail = true;
        else if (!gotFree && readProcMemKbValue(line, "MemFree:", freeMem)) gotFree = true;
        if (gotTotal && gotAvail) break;
      }
      if (gotTotal && total > 0) {
        const uint64_t availBytes = gotAvail ? avail : (gotFree ? freeMem : 0);
        snap.hasSystemRam = true;
        snap.systemRamTotalBytes = total;
        snap.systemRamUsedBytes = (total > availBytes) ? (total - availBytes) : 0;
      }
    }

    // 3. Process CPU %
    {
      uint64_t jiffies = 0;
      if (readSelfCpuJiffies(jiffies)) {
        if (hasPrevProcCpu && nowWallSec > prevProcWallSec + 1e-4 && clkTck > 0) {
          const double wallDelta = nowWallSec - prevProcWallSec;
          const uint64_t dJiffies = (jiffies >= prevProcJiffies) ? (jiffies - prevProcJiffies) : 0;
          const double cpuSec = static_cast<double>(dJiffies) / static_cast<double>(clkTck);
          const double pct = (cpuSec / (wallDelta * static_cast<double>(snap.logicalCpuCores))) * 100.0;
          snap.hasProcessCpu = true;
          snap.processCpuPercent = std::clamp(static_cast<float>(pct), 0.0f, 100.0f);
        }
        prevProcJiffies = jiffies;
        prevProcWallSec = nowWallSec;
        hasPrevProcCpu = true;
      }
    }

    // 4. System CPU %
    {
      uint64_t sysTotal = 0;
      uint64_t sysIdle = 0;
      if (readSystemCpuJiffies(sysTotal, sysIdle)) {
        if (hasPrevSysCpu && sysTotal > prevSysTotal) {
          const uint64_t dTotal = sysTotal - prevSysTotal;
          const uint64_t dIdle = (sysIdle >= prevSysIdle) ? (sysIdle - prevSysIdle) : 0;
          const uint64_t dBusy = (dTotal > dIdle) ? (dTotal - dIdle) : 0;
          const double pct = (static_cast<double>(dBusy) / static_cast<double>(dTotal)) * 100.0;
          snap.hasSystemCpu = true;
          snap.systemCpuPercent = std::clamp(static_cast<float>(pct), 0.0f, 100.0f);
        }
        prevSysTotal = sysTotal;
        prevSysIdle = sysIdle;
        hasPrevSysCpu = true;
      }
    }

    // 5. GPU telemetry (NVML primary -> DRM sysfs fallback)
    snap.hasGpuUsage = false;
    snap.hasGpuVram = false;
    snap.hasGpuTemp = false;
    snap.gpuProbeSource.clear();

    nvml.ensureInit();
    if (nvml.poll(snap)) {
      snap.gpuProbeSource = "NVML";
    } else {
      discoverDrmPaths();
      bool gotDrm = false;
      if (!drmBusyPath.empty()) {
        uint64_t busy = 0;
        if (readUint64File(drmBusyPath, busy)) {
          snap.hasGpuUsage = true;
          snap.gpuUsagePercent = std::clamp(static_cast<float>(busy), 0.0f, 100.0f);
          gotDrm = true;
        }
      }
      if (!drmVramUsedPath.empty() && !drmVramTotalPath.empty()) {
        uint64_t used = 0;
        uint64_t total = 0;
        if (readUint64File(drmVramUsedPath, used) && readUint64File(drmVramTotalPath, total) && total > 0) {
          snap.hasGpuVram = true;
          snap.gpuVramUsedBytes = used;
          snap.gpuVramTotalBytes = total;
          gotDrm = true;
        }
      }
      if (!drmTempPath.empty()) {
        uint64_t milliC = 0;
        if (readUint64File(drmTempPath, milliC) && milliC > 0) {
          snap.hasGpuTemp = true;
          snap.gpuTempC = static_cast<float>(milliC) * 0.001f;
          gotDrm = true;
        }
      }
      if (gotDrm) {
        snap.gpuProbeSource = "DRM";
      }
    }

#elif defined(_WIN32)
    // 1. Process RAM
    {
      PROCESS_MEMORY_COUNTERS pmc{};
      pmc.cb = sizeof(pmc);
      if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        snap.hasProcessRam = true;
        snap.processRamBytes = static_cast<uint64_t>(pmc.WorkingSetSize);
        snap.processPeakRamBytes = static_cast<uint64_t>(pmc.PeakWorkingSetSize);
      }
    }

    // 2. System RAM
    {
      MEMORYSTATUSEX ms{};
      ms.dwLength = sizeof(ms);
      if (GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys > 0) {
        snap.hasSystemRam = true;
        snap.systemRamTotalBytes = static_cast<uint64_t>(ms.ullTotalPhys);
        snap.systemRamUsedBytes =
            (ms.ullTotalPhys > ms.ullAvailPhys) ? static_cast<uint64_t>(ms.ullTotalPhys - ms.ullAvailPhys) : 0;
      }
    }

    // 3. Process CPU %
    {
      FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
      if (GetProcessTimes(GetCurrentProcess(), &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        ULARGE_INTEGER k{}, u{};
        k.LowPart = ftKernel.dwLowDateTime;
        k.HighPart = ftKernel.dwHighDateTime;
        u.LowPart = ftUser.dwLowDateTime;
        u.HighPart = ftUser.dwHighDateTime;
        if (hasPrevProcCpu && nowWallSec > prevProcWallSec + 1e-4) {
          const uint64_t dTicks = (k.QuadPart >= prevProcKernel ? k.QuadPart - prevProcKernel : 0) +
                                  (u.QuadPart >= prevProcUser ? u.QuadPart - prevProcUser : 0);
          const double cpuSec = static_cast<double>(dTicks) * 1e-7;  // 100ns units
          const double wallDelta = nowWallSec - prevProcWallSec;
          const double pct = (cpuSec / (wallDelta * static_cast<double>(snap.logicalCpuCores))) * 100.0;
          snap.hasProcessCpu = true;
          snap.processCpuPercent = std::clamp(static_cast<float>(pct), 0.0f, 100.0f);
        }
        prevProcKernel = k.QuadPart;
        prevProcUser = u.QuadPart;
        prevProcWallSec = nowWallSec;
        hasPrevProcCpu = true;
      }
    }

    // 4. System CPU %
    {
      FILETIME ftIdle{}, ftKernel{}, ftUser{};
      if (GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) {
        ULARGE_INTEGER i{}, k{}, u{};
        i.LowPart = ftIdle.dwLowDateTime;
        i.HighPart = ftIdle.dwHighDateTime;
        k.LowPart = ftKernel.dwLowDateTime;
        k.HighPart = ftKernel.dwHighDateTime;
        u.LowPart = ftUser.dwLowDateTime;
        u.HighPart = ftUser.dwHighDateTime;
        if (hasPrevSysCpu) {
          const uint64_t dIdle = (i.QuadPart >= prevSysIdle) ? (i.QuadPart - prevSysIdle) : 0;
          const uint64_t dKernel = (k.QuadPart >= prevSysKernel) ? (k.QuadPart - prevSysKernel) : 0;
          const uint64_t dUser = (u.QuadPart >= prevSysUser) ? (u.QuadPart - prevSysUser) : 0;
          const uint64_t dTotal = dKernel + dUser;
          if (dTotal > 0) {
            const uint64_t dBusy = (dTotal > dIdle) ? (dTotal - dIdle) : 0;
            const double pct = (static_cast<double>(dBusy) / static_cast<double>(dTotal)) * 100.0;
            snap.hasSystemCpu = true;
            snap.systemCpuPercent = std::clamp(static_cast<float>(pct), 0.0f, 100.0f);
          }
        }
        prevSysIdle = i.QuadPart;
        prevSysKernel = k.QuadPart;
        prevSysUser = u.QuadPart;
        hasPrevSysCpu = true;
      }
    }

    // 5. GPU telemetry: NVML + DXGI process/budget + PDH 3D utilization fallback
    snap.hasGpuUsage = false;
    snap.hasGpuVram = false;
    snap.hasProcessGpuVram = false;
    snap.hasGpuTemp = false;
    snap.gpuProbeSource.clear();

    nvml.ensureInit();
    const bool gotNvml = nvml.poll(snap);

    ensureDxgi();
    bool gotDxgi = false;
    if (dxgiAdapter3) {
      DXGI_QUERY_VIDEO_MEMORY_INFO vmi{};
      if (SUCCEEDED(dxgiAdapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vmi))) {
        snap.hasProcessGpuVram = true;
        snap.processGpuVramBytes = static_cast<uint64_t>(vmi.CurrentUsage);
        snap.gpuVramBudgetBytes = static_cast<uint64_t>(vmi.Budget);
        gotDxgi = true;
        if (!snap.hasGpuVram && dxgiDedicatedTotal > 0) {
          snap.hasGpuVram = true;
          snap.gpuVramUsedBytes = static_cast<uint64_t>(vmi.CurrentUsage);
          snap.gpuVramTotalBytes = dxgiDedicatedTotal;
        }
      }
    }

    bool gotPdh = false;
    if (!snap.hasGpuUsage) {
      ensurePdh();
      if (pdhQuery && pPdhCollectQueryData && pPdhGetFormattedCounterArrayW) {
        if (pPdhCollectQueryData(pdhQuery) == ERROR_SUCCESS && pdhPrimed) {
          DWORD bufSize = 0;
          DWORD itemCount = 0;
          PDH_STATUS st = pPdhGetFormattedCounterArrayW(pdhGpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
          if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bufSize > 0) {
            std::vector<uint8_t> buf(bufSize);
            auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
            if (pPdhGetFormattedCounterArrayW(pdhGpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount, items) ==
                ERROR_SUCCESS) {
              double sumPct = 0.0;
              for (DWORD n = 0; n < itemCount; ++n) {
                if (items[n].FmtValue.CStatus == static_cast<DWORD>(PDH_CSTATUS_VALID_DATA) &&
                    items[n].FmtValue.doubleValue > 0.0) {
                  sumPct += items[n].FmtValue.doubleValue;
                }
              }
              snap.hasGpuUsage = true;
              snap.gpuUsagePercent = std::clamp(static_cast<float>(sumPct), 0.0f, 100.0f);
              gotPdh = true;
            }
          }
        }
        pdhPrimed = true;
      }
    }

    if (gotNvml) {
      snap.gpuProbeSource = gotDxgi ? "NVML+DXGI" : "NVML";
    } else if (gotDxgi && gotPdh) {
      snap.gpuProbeSource = "DXGI+PDH";
    } else if (gotDxgi) {
      snap.gpuProbeSource = "DXGI";
    } else if (gotPdh) {
      snap.gpuProbeSource = "PDH";
    }

#elif defined(__EMSCRIPTEN__)
    const struct mallinfo mi = mallinfo();
    snap.hasProcessRam = true;
    snap.processRamBytes = static_cast<uint64_t>(std::max(0, mi.uordblks));
    snap.processPeakRamBytes = std::max(snap.processPeakRamBytes, snap.processRamBytes);

    snap.hasSystemRam = true;
    snap.systemRamTotalBytes = static_cast<uint64_t>(emscripten_get_heap_size());
    snap.systemRamUsedBytes = snap.processRamBytes;
#endif
  }
};

SystemMetricsSampler::SystemMetricsSampler() : impl_(std::make_unique<Impl>()) {}
SystemMetricsSampler::~SystemMetricsSampler() = default;
SystemMetricsSampler::SystemMetricsSampler(SystemMetricsSampler&&) noexcept = default;
SystemMetricsSampler& SystemMetricsSampler::operator=(SystemMetricsSampler&&) noexcept = default;

const SystemMetricsSnapshot& SystemMetricsSampler::sample(double nowWallSec, double minIntervalSec) {
  if (!impl_->hasSampledOnce || (nowWallSec - impl_->lastSampleWallSec) >= minIntervalSec ||
      nowWallSec < impl_->lastSampleWallSec) {
    impl_->pollNow(nowWallSec);
  }
  return impl_->snap;
}

const SystemMetricsSnapshot& SystemMetricsSampler::latest() const noexcept {
  return impl_->snap;
}

void SystemMetricsSampler::forceRefresh(double nowWallSec) {
  impl_->pollNow(nowWallSec);
}

void FrameTimingHistory::pushSampleMs(float frameMs) noexcept {
  if (!std::isfinite(frameMs) || frameMs <= 0.0f) {
    return;
  }
  const float clamped = std::clamp(frameMs, 0.05f, 1000.0f);
  samples_[writeIdx_] = clamped;
  writeIdx_ = (writeIdx_ + 1u) % kCapacity;
  if (count_ < kCapacity) {
    ++count_;
  }
}

void FrameTimingHistory::clear() noexcept {
  samples_.fill(0.0f);
  writeIdx_ = 0;
  count_ = 0;
}

size_t FrameTimingHistory::orderedSamples(std::array<float, kCapacity>& outSamples) const noexcept {
  if (count_ == 0) {
    return 0;
  }
  const size_t start = (count_ == kCapacity) ? writeIdx_ : 0u;
  for (size_t i = 0; i < count_; ++i) {
    outSamples[i] = samples_[(start + i) % kCapacity];
  }
  return count_;
}

FrameTimingSummary FrameTimingHistory::summarize(float currentFpsHint) const noexcept {
  FrameTimingSummary out{};
  out.sampleCount = count_;
  if (count_ == 0) {
    out.currentFps = std::max(0.0f, currentFpsHint);
    out.currentMs = (out.currentFps > 0.01f) ? (1000.0f / out.currentFps) : 0.0f;
    return out;
  }

  std::array<float, kCapacity> sorted{};
  float sumMs = 0.0f;
  float minMs = samples_[0];
  float maxMs = samples_[0];
  const size_t lastIdx = (writeIdx_ + kCapacity - 1u) % kCapacity;
  out.currentMs = samples_[lastIdx];

  const size_t start = (count_ == kCapacity) ? writeIdx_ : 0u;
  for (size_t i = 0; i < count_; ++i) {
    const float v = samples_[(start + i) % kCapacity];
    sorted[i] = v;
    sumMs += v;
    minMs = std::min(minMs, v);
    maxMs = std::max(maxMs, v);
  }

  out.minMs = minMs;
  out.maxMs = maxMs;
  out.avgMs = sumMs / static_cast<float>(count_);
  out.avgFps = (out.avgMs > 0.001f) ? (1000.0f / out.avgMs) : 0.0f;
  out.currentFps = (currentFpsHint > 0.01f)
                       ? currentFpsHint
                       : ((out.currentMs > 0.001f) ? (1000.0f / out.currentMs) : 0.0f);

  std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count_));
  const size_t slowCount = std::max<size_t>(1u, count_ / 100u);
  double slowSum = 0.0;
  for (size_t i = count_ - slowCount; i < count_; ++i) {
    slowSum += static_cast<double>(sorted[i]);
  }
  const double slowAvgMs = slowSum / static_cast<double>(slowCount);
  out.onePercentLowFps = (slowAvgMs > 0.001) ? static_cast<float>(1000.0 / slowAvgMs) : 0.0f;
  return out;
}

}  // namespace iota::core
