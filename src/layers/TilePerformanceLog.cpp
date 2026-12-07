/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "layers/TilePerformanceLog.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>

namespace tgfx {
namespace {
using LogClock = std::chrono::steady_clock;

constexpr const char* DEFAULT_LOG_PATH = ".codebuddy/designs/analysis12071049.log";
constexpr const char* LOG_SWITCH_ENV = "TGFX_TILE_PERF_LOG";
constexpr const char* LOG_PATH_ENV = "TGFX_TILE_PERF_LOG_PATH";
constexpr double SLOW_TASK_MS = 2.0;

struct FrameCounters {
  bool active = false;
  uint64_t index = 0;
  LogClock::time_point start = {};
  int required = 0;
  int gridPicked = 0;
  int gridDrawn = 0;
  int basePicked = 0;
  int baseDrawn = 0;
  int treePicked = 0;
  int treeDrawn = 0;
  int dropped = 0;
};

FrameCounters& CurrentFrame() {
  thread_local FrameCounters frame = {};
  return frame;
}

std::mutex& LogMutex() {
  static std::mutex mutex = {};
  return mutex;
}

std::ofstream& LogStream() {
  static std::ofstream stream = {};
  return stream;
}

std::atomic<bool>& EnabledFlag() {
  static std::atomic<bool> enabled = {false};
  return enabled;
}

std::atomic<uint64_t>& FrameCounter() {
  static std::atomic<uint64_t> counter = {0};
  return counter;
}

std::string& CurrentPath() {
  static std::string path = {};
  return path;
}

std::once_flag& EnvironmentOnce() {
  static std::once_flag once = {};
  return once;
}

bool OpenFile(const std::string& path) {
  std::error_code error = {};
  auto parent = std::filesystem::path(path).parent_path();
  if (!parent.empty()) {
    std::filesystem::create_directories(parent, error);
  }
  std::lock_guard<std::mutex> lock(LogMutex());
  auto& stream = LogStream();
  if (stream.is_open()) {
    stream.close();
  }
  stream.open(path, std::ios::out | std::ios::app);
  return stream.is_open();
}

void WriteLine(const char* line) {
  std::lock_guard<std::mutex> lock(LogMutex());
  auto& stream = LogStream();
  if (!stream.is_open()) {
    return;
  }
  stream << line << '\n';
  stream.flush();
}

bool SwitchFromEnvironment() {
  const char* value = std::getenv(LOG_SWITCH_ENV);
  if (value == nullptr || value[0] == '\0') {
    return false;
  }
  return !(value[0] == '0' && value[1] == '\0');
}

void InitFromEnvironment() {
  const char* path = std::getenv(LOG_PATH_ENV);
  CurrentPath() = path != nullptr && path[0] != '\0' ? std::string(path) : DEFAULT_LOG_PATH;
  if (!SwitchFromEnvironment()) {
    return;
  }
  EnabledFlag().store(OpenFile(CurrentPath()));
}
}  // namespace

bool TilePerformanceLog::Enabled() {
  std::call_once(EnvironmentOnce(), InitFromEnvironment);
  return EnabledFlag().load();
}

void TilePerformanceLog::SetEnabled(bool enable, const std::string& path) {
  std::call_once(EnvironmentOnce(), InitFromEnvironment);
  if (!enable) {
    EnabledFlag().store(false);
    std::lock_guard<std::mutex> lock(LogMutex());
    if (LogStream().is_open()) {
      LogStream().close();
    }
    return;
  }
  auto target = path;
  if (target.empty()) {
    target = CurrentPath().empty() ? std::string(DEFAULT_LOG_PATH) : CurrentPath();
  }
  if (!OpenFile(target)) {
    EnabledFlag().store(false);
    return;
  }
  CurrentPath() = target;
  EnabledFlag().store(true);
}

void TilePerformanceLog::BeginFrame() {
  if (!Enabled()) {
    return;
  }
  auto& frame = CurrentFrame();
  frame = {};
  frame.active = true;
  frame.index = ++FrameCounter();
  frame.start = LogClock::now();
}

void TilePerformanceLog::CancelFrame() {
  CurrentFrame().active = false;
}

void TilePerformanceLog::CountRequired() {
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.required;
}

void TilePerformanceLog::CountOptional(bool grid, bool base, bool drawn) {
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  if (grid) {
    ++frame.gridPicked;
    if (drawn) {
      ++frame.gridDrawn;
    }
  } else if (base) {
    ++frame.basePicked;
    if (drawn) {
      ++frame.baseDrawn;
    }
  } else {
    ++frame.treePicked;
    if (drawn) {
      ++frame.treeDrawn;
    }
  }
  if (!drawn) {
    ++frame.dropped;
  }
}

void TilePerformanceLog::LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                                 uint32_t rtSwitches, double captureMs, bool base) {
  auto& frame = CurrentFrame();
  if (!frame.active || ms < SLOW_TASK_MS) {
    return;
  }
  char buffer[256] = {};
  std::snprintf(buffer, sizeof(buffer),
                "[TilePerfTile] f=%llu lvl=%d scale=%.4f tile=%d,%d ms=%.2f rt=%u cap=%.2f base=%d",
                static_cast<unsigned long long>(frame.index), treeLevel,
                static_cast<double>(rasterScale), tileX, tileY, ms, rtSwitches, captureMs,
                base ? 1 : 0);
  WriteLine(buffer);
}

void TilePerformanceLog::EndFrame(const TilePerfFrameInfo& info) {
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  const auto totalMs =
      std::chrono::duration<double, std::milli>(LogClock::now() - frame.start).count();
  const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
  const auto tasks = frame.required + frame.gridPicked + frame.basePicked + frame.treePicked;
  char buffer[512] = {};
  std::snprintf(
      buffer, sizeof(buffer),
      "[TilePerf] f=%llu t=%lld zoom=%.4f mode=%d surf=%dx%d tile=%d budget=%d lim=%.4f/%d "
      "rt=%u/%d starve=%d | tasks=%d req=%d grid=%d/%d base=%d/%d tree=%d/%d drop=%d | ms "
      "cap=%.2f tiles=%.2f total=%.2f",
      static_cast<unsigned long long>(frame.index), static_cast<long long>(timestamp),
      static_cast<double>(info.zoomScale), info.updateMode, info.surfaceWidth, info.surfaceHeight,
      info.tileSize, info.budgetEnabled ? 1 : 0, static_cast<double>(info.budgetTimeMs),
      info.budgetRTSwitches, info.rtSwitches, info.budgetRTSwitches, info.starveFrames, tasks,
      frame.required, frame.gridDrawn, frame.gridPicked, frame.baseDrawn, frame.basePicked,
      frame.treeDrawn, frame.treePicked, frame.dropped, info.captureMs, info.tilesMs, totalMs);
  WriteLine(buffer);
  frame.active = false;
}

}  // namespace tgfx
