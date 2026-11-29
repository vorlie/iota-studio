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
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

namespace iota::core {

/// Persistent fixed-size worker pool for non-allocating parallel range execution.
/// Falls back cleanly to single-threaded inline execution on Emscripten or when workerCount == 0.
class ThreadPool {
 public:
  using RangeCallback = void (*)(size_t begin, size_t end, void* userData);

  static size_t defaultWorkerCount() noexcept;

  explicit ThreadPool(size_t workerCount = defaultWorkerCount());
  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;
  ThreadPool(ThreadPool&&) = delete;
  ThreadPool& operator=(ThreadPool&&) = delete;

  [[nodiscard]] size_t workerCount() const noexcept { return workerCount_; }

  void parallelFor(size_t itemCount, size_t minGrain, RangeCallback fn, void* userData);

  template <typename Fn>
  void parallelFor(size_t itemCount, size_t minGrain, Fn&& fn) {
    auto thunk = [](size_t begin, size_t end, void* ptr) {
      (*static_cast<std::remove_reference_t<Fn>*>(ptr))(begin, end);
    };
    parallelFor(itemCount, minGrain, thunk, &fn);
  }

 private:
  void workerLoop();

  size_t workerCount_ = 0;

#ifndef __EMSCRIPTEN__
  struct ActiveJob {
    RangeCallback fn = nullptr;
    void* userData = nullptr;
    size_t itemCount = 0;
    size_t chunkSize = 1;
    std::atomic<size_t> nextIndex{0};
    std::atomic<size_t> activeWorkers{0};
  };

  std::mutex dispatchMutex_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::condition_variable doneCv_;
  std::vector<std::thread> workers_;
  bool stopping_ = false;
  size_t generation_ = 0;
  ActiveJob* currentJob_ = nullptr;
#endif
};

}  // namespace iota::core
