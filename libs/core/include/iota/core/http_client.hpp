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

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace iota::core {

struct HttpBytesResult {
  bool ok = false;
  int statusCode = 0;
  std::vector<uint8_t> bytes;
  std::string error;
};

/// Synchronous bounded HTTPS GET request (WinHTTP on Windows, libcurl on Linux).
[[nodiscard]] HttpBytesResult httpGetBytes(std::string_view url,
                                           size_t maxBytes = 12u * 1024u * 1024u,
                                           const std::atomic<bool>* cancelled = nullptr,
                                           int timeoutSec = 15);

/// Computes lowercase hex SHA-256 digest of a byte span (64 hex characters).
[[nodiscard]] std::string sha256Hex(std::span<const uint8_t> data);

}  // namespace iota::core
