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

#include "iota/core/http_client.hpp"

#include "iota/core/update_checker.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#elif defined(IOTA_HAS_LIBCURL)
#include <curl/curl.h>
#endif

namespace iota::core {

namespace {

inline constexpr std::array<uint32_t, 64> kSha256K = {{
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
}};

constexpr uint32_t rotr32(uint32_t x, uint32_t n) noexcept {
  return (x >> n) | (x << (32u - n));
}

void sha256CompressBlock(std::array<uint32_t, 8>& state, const uint8_t block[64]) noexcept {
  uint32_t w[64]{};
  for (int i = 0; i < 16; ++i) {
    const int b = i * 4;
    w[i] = (static_cast<uint32_t>(block[b + 0]) << 24) |
           (static_cast<uint32_t>(block[b + 1]) << 16) |
           (static_cast<uint32_t>(block[b + 2]) << 8) |
           static_cast<uint32_t>(block[b + 3]);
  }
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = rotr32(w[i - 15], 7u) ^ rotr32(w[i - 15], 18u) ^ (w[i - 15] >> 3);
    const uint32_t s1 = rotr32(w[i - 2], 17u) ^ rotr32(w[i - 2], 19u) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  uint32_t a = state[0];
  uint32_t b = state[1];
  uint32_t c = state[2];
  uint32_t d = state[3];
  uint32_t e = state[4];
  uint32_t f = state[5];
  uint32_t g = state[6];
  uint32_t h = state[7];

  for (int i = 0; i < 64; ++i) {
    const uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
    const uint32_t ch = (e & f) ^ ((~e) & g);
    const uint32_t temp1 = h + s1 + ch + kSha256K[static_cast<size_t>(i)] + w[i];
    const uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t temp2 = s0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;
}

#ifdef _WIN32

std::wstring utf8ToWide(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
  return out;
}

struct ScopedWinHttp {
  HINTERNET h = nullptr;
  ScopedWinHttp() = default;
  explicit ScopedWinHttp(HINTERNET handle) noexcept : h(handle) {}
  ~ScopedWinHttp() {
    if (h != nullptr) WinHttpCloseHandle(h);
  }
  ScopedWinHttp(const ScopedWinHttp&) = delete;
  ScopedWinHttp& operator=(const ScopedWinHttp&) = delete;
  explicit operator bool() const noexcept { return h != nullptr; }
};

#elif defined(IOTA_HAS_LIBCURL)

struct CurlBytesWriteCtx {
  std::vector<uint8_t>* bytes = nullptr;
  size_t maxBytes = 0;
  const std::atomic<bool>* cancelled = nullptr;
  bool overflow = false;
};

size_t curlBytesWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* ctx = static_cast<CurlBytesWriteCtx*>(userdata);
  if (!ctx || !ctx->bytes) return 0;
  if (ctx->cancelled && ctx->cancelled->load(std::memory_order_acquire)) return 0;
  const size_t total = size * nmemb;
  if (ctx->bytes->size() + total > ctx->maxBytes) {
    ctx->overflow = true;
    return 0;
  }
  const size_t oldSz = ctx->bytes->size();
  ctx->bytes->resize(oldSz + total);
  if (total > 0) {
    std::memcpy(ctx->bytes->data() + oldSz, ptr, total);
  }
  return total;
}

int curlBytesProgressCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  const auto* cancelled = static_cast<const std::atomic<bool>*>(clientp);
  if (cancelled && cancelled->load(std::memory_order_acquire)) return 1;
  return 0;
}

#endif

}  // namespace

std::string sha256Hex(std::span<const uint8_t> data) {
  std::array<uint32_t, 8> state = {{
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  }};

  size_t offset = 0;
  while (offset + 64u <= data.size()) {
    sha256CompressBlock(state, data.data() + offset);
    offset += 64u;
  }

  uint8_t tail[128]{};
  const size_t rem = data.size() - offset;
  if (rem > 0) {
    std::memcpy(tail, data.data() + offset, rem);
  }
  tail[rem] = 0x80u;
  const size_t totalTailBytes = (rem < 56u) ? 64u : 128u;
  const uint64_t bitLen = static_cast<uint64_t>(data.size()) * 8ull;
  for (int i = 0; i < 8; ++i) {
    tail[totalTailBytes - 8u + static_cast<size_t>(i)] =
        static_cast<uint8_t>((bitLen >> ((7 - i) * 8)) & 0xFFu);
  }
  sha256CompressBlock(state, tail);
  if (totalTailBytes == 128u) {
    sha256CompressBlock(state, tail + 64);
  }

  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.resize(64);
  for (int i = 0; i < 8; ++i) {
    const uint32_t w = state[static_cast<size_t>(i)];
    for (int j = 0; j < 8; ++j) {
      out[static_cast<size_t>(i * 8 + j)] = kHex[(w >> ((7 - j) * 4)) & 0xFu];
    }
  }
  return out;
}

HttpBytesResult httpGetBytes(std::string_view url,
                             size_t maxBytes,
                             const std::atomic<bool>* cancelled,
                             int timeoutSec) {
  HttpBytesResult res;
  if (!isSafeHttpsUrl(url)) {
    res.error = "Invalid or non-HTTPS URL.";
    return res;
  }
  if (cancelled && cancelled->load(std::memory_order_acquire)) {
    res.error = "Cancelled";
    return res;
  }

  const size_t clampedMax = std::max<size_t>(1024u, maxBytes);
  const int clampedTimeout = std::clamp(timeoutSec, 2, 120);

#ifdef _WIN32
  const std::wstring wUrl = utf8ToWide(url);
  if (wUrl.empty()) {
    res.error = "Invalid UTF-8 URL.";
    return res;
  }
  URL_COMPONENTSW comps{};
  comps.dwStructSize = sizeof(comps);
  comps.dwHostNameLength = static_cast<DWORD>(-1);
  comps.dwUrlPathLength = static_cast<DWORD>(-1);
  comps.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &comps) ||
      comps.nScheme != INTERNET_SCHEME_HTTPS || !comps.lpszHostName || comps.dwHostNameLength == 0) {
    res.error = "Only HTTPS URLs are supported.";
    return res;
  }

  const std::wstring host(comps.lpszHostName, comps.dwHostNameLength);
  std::wstring path = (comps.lpszUrlPath && comps.dwUrlPathLength > 0)
                          ? std::wstring(comps.lpszUrlPath, comps.dwUrlPathLength)
                          : L"/";
  if (comps.lpszExtraInfo && comps.dwExtraInfoLength > 0) {
    path.append(comps.lpszExtraInfo, comps.dwExtraInfoLength);
  }

  const std::wstring ua = L"IotaStudio/" + utf8ToWide(IOTA_STUDIO_VERSION);
  ScopedWinHttp session(WinHttpOpen(
      ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
  if (!session) {
    res.error = "Failed to initialize Windows HTTP session.";
    return res;
  }
  const int timeoutMs = clampedTimeout * 1000;
  WinHttpSetTimeouts(session.h, 5000, 5000, timeoutMs, timeoutMs);

  ScopedWinHttp connect(WinHttpConnect(session.h, host.c_str(), comps.nPort, 0));
  if (!connect) {
    res.error = "Unable to connect to remote host.";
    return res;
  }

  ScopedWinHttp request(WinHttpOpenRequest(
      connect.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
      WINHTTP_FLAG_SECURE));
  if (!request) {
    res.error = "Failed to open HTTPS request.";
    return res;
  }

  DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

  if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.h, nullptr)) {
    res.error = "HTTPS request failed (offline or blocked).";
    return res;
  }

  DWORD statusCode = 0;
  DWORD statusSz = sizeof(statusCode);
  if (WinHttpQueryHeaders(request.h,
                          WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX,
                          &statusCode,
                          &statusSz,
                          WINHTTP_NO_HEADER_INDEX)) {
    res.statusCode = static_cast<int>(statusCode);
  }
  if (res.statusCode != 200) {
    res.error = "HTTP " + std::to_string(res.statusCode) + " fetching remote resource.";
    return res;
  }

  for (;;) {
    if (cancelled && cancelled->load(std::memory_order_acquire)) {
      res.error = "Cancelled";
      res.bytes.clear();
      return res;
    }
    DWORD avail = 0;
    if (!WinHttpQueryDataAvailable(request.h, &avail)) {
      res.error = "Failed reading HTTPS response.";
      res.bytes.clear();
      return res;
    }
    if (avail == 0) break;
    if (res.bytes.size() + avail > clampedMax) {
      res.error = "Remote response exceeds maximum allowed size.";
      res.bytes.clear();
      return res;
    }
    const size_t oldSz = res.bytes.size();
    res.bytes.resize(oldSz + avail);
    DWORD readBytes = 0;
    if (!WinHttpReadData(request.h, res.bytes.data() + oldSz, avail, &readBytes)) {
      res.error = "Failed reading HTTPS response body.";
      res.bytes.clear();
      return res;
    }
    res.bytes.resize(oldSz + readBytes);
  }
  res.ok = true;
  return res;

#elif defined(IOTA_HAS_LIBCURL)
  static std::once_flag curlInitFlag;
  std::call_once(curlInitFlag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });

  CURL* curl = curl_easy_init();
  if (!curl) {
    res.error = "Failed to initialize libcurl session.";
    return res;
  }

  const std::string urlStr(url);
  const std::string ua = std::string("IotaStudio/") + IOTA_STUDIO_VERSION;
  CurlBytesWriteCtx writeCtx{&res.bytes, clampedMax, cancelled, false};

  curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());
  curl_easy_setopt(curl, CURLOPT_USERAGENT, ua.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(clampedTimeout));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curlBytesWriteCb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writeCtx);
  if (cancelled) {
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &curlBytesProgressCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(cancelled));
  }

  const CURLcode rc = curl_easy_perform(curl);
  long httpCode = 0;
  char* effUrl = nullptr;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
  curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effUrl);
  res.statusCode = static_cast<int>(httpCode);

  if (rc != CURLE_OK) {
    if (writeCtx.overflow) {
      res.error = "Remote response exceeds maximum allowed size.";
    } else if (cancelled && cancelled->load(std::memory_order_acquire)) {
      res.error = "Cancelled";
    } else {
      res.error = std::string("Network error: ") + curl_easy_strerror(rc);
    }
    res.bytes.clear();
  } else if (effUrl && !isSafeHttpsUrl(effUrl)) {
    res.error = "Redirected to a non-HTTPS URL.";
    res.bytes.clear();
  } else if (res.statusCode != 200) {
    res.error = "HTTP " + std::to_string(res.statusCode) + " fetching remote resource.";
    res.bytes.clear();
  } else {
    res.ok = true;
  }

  curl_easy_cleanup(curl);
  return res;

#else
  (void)clampedMax;
  (void)clampedTimeout;
  res.error = "Synchronous HTTPS fetch is unavailable on this build.";
  return res;
#endif
}

}  // namespace iota::core
