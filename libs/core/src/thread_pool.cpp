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

#include "iota/core/thread_pool.hpp"

#include <algorithm>

namespace iota::core {

size_t ThreadPool::defaultWorkerCount() noexcept {
#ifdef __EMSCRIPTEN__
  return 0;
#else
  const unsigned int hw = std::thread::hardware_concurrency();
  const size_t extra = (hw > 1u) ? static_cast<size_t>(hw - 1u) : 0u;
  return std::clamp<size_t>(extra, 0u, 8u);
#endif
}

ThreadPool::ThreadPool(size_t workerCount)
#ifdef __EMSCRIPTEN__
    : workerCount_(0) {
  (void)workerCount;
}
#else
    : workerCount_(std::min<size_t>(workerCount, 32u)) {
  workers_.reserve(workerCount_);
  for (size_t i = 0; i < workerCount_; ++i) {
    workers_.emplace_back([this]() { workerLoop(); });
  }
}
#endif

ThreadPool::~ThreadPool() {
#ifndef __EMSCRIPTEN__
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    ++generation_;
    cv_.notify_all();
  }
  for (auto& t : workers_) {
    if (t.joinable()) {
      t.join();
    }
  }
#endif
}

#ifndef __EMSCRIPTEN__
namespace {

thread_local bool t_inThreadPoolExecution = false;

struct ScopedExecGuard {
  bool prev = false;
  ScopedExecGuard() noexcept : prev(t_inThreadPoolExecution) { t_inThreadPoolExecution = true; }
  ~ScopedExecGuard() noexcept { t_inThreadPoolExecution = prev; }
};

void runJobChunks(size_t itemCount,
                  size_t chunkSize,
                  ThreadPool::RangeCallback fn,
                  void* userData,
                  std::atomic<size_t>& nextIndex) {
  for (;;) {
    const size_t begin = nextIndex.fetch_add(chunkSize, std::memory_order_relaxed);
    if (begin >= itemCount) {
      break;
    }
    const size_t end = std::min(itemCount, begin + chunkSize);
    fn(begin, end, userData);
  }
}

}  // namespace

void ThreadPool::workerLoop() {
  ScopedExecGuard execGuard;
  size_t seenGeneration = 0;
  for (;;) {
    ActiveJob* job = nullptr;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [&]() { return stopping_ || generation_ != seenGeneration; });
      if (stopping_) {
        break;
      }
      seenGeneration = generation_;
      job = currentJob_;
    }

    if (job != nullptr) {
      runJobChunks(job->itemCount, job->chunkSize, job->fn, job->userData, job->nextIndex);
      if (job->activeWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        std::lock_guard<std::mutex> lock(mutex_);
        doneCv_.notify_all();
      }
    }
  }
}
#endif

void ThreadPool::parallelFor(size_t itemCount, size_t minGrain, RangeCallback fn, void* userData) {
  if (itemCount == 0 || fn == nullptr) {
    return;
  }

  const size_t grain = std::max<size_t>(1u, minGrain);
#ifdef __EMSCRIPTEN__
  (void)grain;
  fn(0, itemCount, userData);
#else
  if (workerCount_ == 0 || itemCount <= grain || t_inThreadPoolExecution) {
    fn(0, itemCount, userData);
    return;
  }

  std::lock_guard<std::mutex> dispatchLock(dispatchMutex_);
  const size_t totalThreads = workerCount_ + 1u;
  const size_t targetChunks = totalThreads * 4u;
  const size_t dynamicChunk = (itemCount + targetChunks - 1u) / targetChunks;
  const size_t chunkSize = std::max(grain, dynamicChunk);
  const size_t numChunks = (itemCount + chunkSize - 1u) / chunkSize;
  if (numChunks <= 1u) {
    fn(0, itemCount, userData);
    return;
  }

  ActiveJob job;
  job.fn = fn;
  job.userData = userData;
  job.itemCount = itemCount;
  job.chunkSize = chunkSize;
  job.activeWorkers.store(workerCount_, std::memory_order_relaxed);

  {
    std::lock_guard<std::mutex> lock(mutex_);
    currentJob_ = &job;
    ++generation_;
    cv_.notify_all();
  }

  {
    ScopedExecGuard execGuard;
    runJobChunks(itemCount, chunkSize, fn, userData, job.nextIndex);
  }

  if (job.activeWorkers.load(std::memory_order_acquire) != 0) {
    std::unique_lock<std::mutex> lock(mutex_);
    doneCv_.wait(lock, [&]() { return job.activeWorkers.load(std::memory_order_acquire) == 0; });
    currentJob_ = nullptr;
  } else {
    std::lock_guard<std::mutex> lock(mutex_);
    currentJob_ = nullptr;
  }
#endif
}

}  // namespace iota::core
