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
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"

namespace tgfx {
namespace {
using LogClock = std::chrono::steady_clock;

constexpr double SLOW_TASK_MS = 2.0;

struct FrameCounters {
  bool active = false;
  uint64_t index = 0;
  LogClock::time_point start = {};
  int required = 0;
  int reqBase = 0;
  int reqGrid = 0;
  int reqTree = 0;
  int gridPicked = 0;
  int gridDrawn = 0;
  int basePicked = 0;
  int baseDrawn = 0;
  int treePicked = 0;
  int treeDrawn = 0;
  int dropped = 0;
  int readTiles = 0;
};

FrameCounters& CurrentFrame() {
  thread_local FrameCounters frame = {};
  return frame;
}

std::atomic<uint64_t>& FrameCounter() {
  static std::atomic<uint64_t> counter = {0};
  return counter;
}
}  // namespace

bool TilePerformanceLog::Enabled() {
  return TILE_PERF_LOG_ENABLED;
}

void TilePerformanceLog::BeginFrame() {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  frame = {};
  frame.active = true;
  frame.index = ++FrameCounter();
  frame.start = LogClock::now();
}

void TilePerformanceLog::CancelFrame() {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  CurrentFrame().active = false;
}

void TilePerformanceLog::CountRequiredBase() {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.required;
  ++frame.reqBase;
}

void TilePerformanceLog::CountRequiredGrid() {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.required;
  ++frame.reqGrid;
}

void TilePerformanceLog::CountRequiredTree() {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.required;
  ++frame.reqTree;
}

void TilePerformanceLog::CountOptional(bool grid, bool base, bool drawn) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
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

void TilePerformanceLog::CountTileBackdrop(bool read) {
  if (!TILE_PERF_LOG_ENABLED || !read) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.readTiles;
}

void TilePerformanceLog::LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                                 uint32_t rtSwitches, double captureMs, bool base,
                                 bool readTileBackdrop) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active || ms < SLOW_TASK_MS) {
    return;
  }
  LOGI(
      "[TilePerfTile] f=%llu lvl=%d scale=%.4f tile=%d,%d ms=%.2f rt=%u cap=%.2f base=%d "
      "read=%d",
      static_cast<unsigned long long>(frame.index), treeLevel, static_cast<double>(rasterScale),
      tileX, tileY, ms, rtSwitches, captureMs, base ? 1 : 0, readTileBackdrop ? 1 : 0);
}

void TilePerformanceLog::LogCapture(bool required, int rects, int width, int height,
                                    float rasterScale, double ms) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI("[TileCapture] f=%llu kind=%s rects=%d size=%dx%d scale=%.4f ms=%.2f",
       static_cast<unsigned long long>(frame.index), required ? "req" : "opt", rects, width, height,
       static_cast<double>(rasterScale), ms);
}

void TilePerformanceLog::LogLayerInvalidation(const char* kind, const char* name,
                                              const Rect& bounds, const void* layer,
                                              const void* root) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[DirtyLayer] kind=%s name=%s bounds=%.0f,%.0f,%.0f,%.0f layer=%p root=%p", kind, name,
       static_cast<double>(bounds.left), static_cast<double>(bounds.top),
       static_cast<double>(bounds.right), static_cast<double>(bounds.bottom), layer, root);
}

void TilePerformanceLog::LogDirtyFrame(int regions, const Rect& unionRect, const void* displayList,
                                       const void* root) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[DirtyFrame] regions=%d area=%dx%d bounds=%.0f,%.0f,%.0f,%.0f dl=%p root=%p", regions,
       FloatCeilToInt(unionRect.width()), FloatCeilToInt(unionRect.height()),
       static_cast<double>(unionRect.left), static_cast<double>(unionRect.top),
       static_cast<double>(unionRect.right), static_cast<double>(unionRect.bottom), displayList,
       root);
}

void TilePerformanceLog::EndFrame(const TilePerfFrameInfo& info) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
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
  LOGI(
      "[TilePerf] f=%llu t=%lld dl=%p root=%p zoom=%.4f mode=%d surf=%dx%d tile=%d budget=%d "
      "lim=%.4f/%d "
      "rt=%u/%d starve=%d | tasks=%d req=%d reqB=%d reqG=%d reqT=%d grid=%d/%d base=%d/%d "
      "tree=%d/%d drop=%d read=%d | ms cap=%.2f tiles=%.2f total=%.2f",
      static_cast<unsigned long long>(frame.index), static_cast<long long>(timestamp),
      info.displayList, info.root, static_cast<double>(info.zoomScale), info.updateMode,
      info.surfaceWidth, info.surfaceHeight, info.tileSize, info.budgetEnabled ? 1 : 0,
      static_cast<double>(info.budgetTimeMs), info.budgetRTSwitches, info.rtSwitches,
      info.budgetRTSwitches, info.starveFrames, tasks, frame.required, frame.reqBase, frame.reqGrid,
      frame.reqTree, frame.gridDrawn, frame.gridPicked, frame.baseDrawn, frame.basePicked,
      frame.treeDrawn, frame.treePicked, frame.dropped, frame.readTiles, info.captureMs,
      info.tilesMs, totalMs);
  frame.active = false;
}

}  // namespace tgfx
