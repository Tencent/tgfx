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
#include "layers/TilePool.h"

namespace tgfx {
namespace {
using LogClock = std::chrono::steady_clock;

constexpr double SLOW_TASK_MS = 2.0;

// Tree levels are small positive numbers, so a fixed table covers every level a frame can draw.
constexpr int MAX_LEVEL_SLOTS = 32;

struct FrameCounters {
  // Set once the [TileBackdropBlend] line of this frame is printed, so a document-wide flag does
  // not spam a line per tile.
  bool loggedBlendSubtree = false;
  // Same for [TileBackdropMask].
  bool loggedMask = false;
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
  int evicted = 0;
  int fresh = 0;
  int drawnByLevel[MAX_LEVEL_SLOTS] = {};
};

FrameCounters& CurrentFrame() {
  thread_local FrameCounters frame = {};
  return frame;
}

void AddDrawnLevel(FrameCounters& frame, int treeLevel) {
  if (treeLevel < 0 || treeLevel >= MAX_LEVEL_SLOTS) {
    return;
  }
  ++frame.drawnByLevel[treeLevel];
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

void TilePerformanceLog::CountRequiredBase(int treeLevel) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.required;
  ++frame.reqBase;
  AddDrawnLevel(frame, treeLevel);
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

void TilePerformanceLog::CountRequiredTree(int treeLevel) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  ++frame.required;
  ++frame.reqTree;
  AddDrawnLevel(frame, treeLevel);
}

void TilePerformanceLog::CountOptional(bool grid, bool base, bool drawn, int treeLevel) {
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
  if (drawn) {
    AddDrawnLevel(frame, treeLevel);
  } else {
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

void TilePerformanceLog::CountEvicted(int count) {
  if (!TILE_PERF_LOG_ENABLED || count <= 0) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  frame.evicted += count;
}

void TilePerformanceLog::CountFresh(int count) {
  if (!TILE_PERF_LOG_ENABLED || count <= 0) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  frame.fresh += count;
}

void TilePerformanceLog::LogInvalidate(float zoomScale, bool cameraMoved, int dirtyRects,
                                       float dirtyWidth, float dirtyHeight, bool currentCovers,
                                       int baseLevel, int levelCount, const int* patched,
                                       const int* erased, int stale, int covered) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  int patchedCounts[MAX_TREE_LEVEL_COUNT] = {};
  int erasedCounts[MAX_TREE_LEVEL_COUNT] = {};
  for (int i = 0; i < levelCount && i < MAX_TREE_LEVEL_COUNT; ++i) {
    patchedCounts[i] = patched[i];
    erasedCounts[i] = erased[i];
  }
  LOGI(
      "[TileInvalidate] f=%llu zoom=%.4f cam=%d rects=%d dirty=%.0fx%.0f covers=%d base=%d "
      "levels=%d | patch=%d/%d/%d/%d erase=%d/%d/%d/%d stale=%d covered=%d",
      static_cast<unsigned long long>(frame.index), static_cast<double>(zoomScale),
      cameraMoved ? 1 : 0, dirtyRects, static_cast<double>(dirtyWidth),
      static_cast<double>(dirtyHeight), currentCovers ? 1 : 0, baseLevel, levelCount,
      patchedCounts[0], patchedCounts[1], patchedCounts[2], patchedCounts[3], erasedCounts[0],
      erasedCounts[1], erasedCounts[2], erasedCounts[3], stale, covered);
}

void TilePerformanceLog::LogDirty(const char* name, int depth, const char* reason, float x, float y,
                                  float width, float height, const char* rootName,
                                  int rootChildren) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[TileDirty] name=%s depth=%d reason=%s rect=%.0f,%.0f %.0fx%.0f root=%s rn=%d",
       name == nullptr ? "" : name, depth, reason == nullptr ? "" : reason, static_cast<double>(x),
       static_cast<double>(y), static_cast<double>(width), static_cast<double>(height),
       rootName == nullptr ? "" : rootName, rootChildren);
}

void TilePerformanceLog::LogDirtyCause(const char* name, int layerType, const char* reason) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[TileDirtyCause] name=%s type=%d reason=%s", name == nullptr ? "" : name, layerType,
       reason == nullptr ? "" : reason);
}

void TilePerformanceLog::LogShapePath(const char* name, int layerType, int verbs, int points,
                                      float width, float height) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[TileShapePath] name=%s type=%d verbs=%d points=%d bounds=%.1fx%.1f",
       name == nullptr ? "" : name, layerType, verbs, points, static_cast<double>(width),
       static_cast<double>(height));
}

void TilePerformanceLog::LogImageUpdate(const char* name, int oldWidth, int oldHeight, int newWidth,
                                        int newHeight) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[TileDirtyImage] name=%s old=%dx%d new=%dx%d", name == nullptr ? "" : name, oldWidth,
       oldHeight, newWidth, newHeight);
}

void TilePerformanceLog::LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                                 uint32_t rtSwitches, double captureMs, bool base,
                                 bool readTileBackdrop, uint64_t draws, int atlasIndex,
                                 int origin) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active || ms < SLOW_TASK_MS) {
    return;
  }
  LOGI(
      "[TilePerfTile] f=%llu lvl=%d scale=%.4f tile=%d,%d ms=%.2f rt=%u draw=%llu atlas=%d "
      "cap=%.2f "
      "base=%d read=%d origin=%d",
      static_cast<unsigned long long>(frame.index), treeLevel, static_cast<double>(rasterScale),
      tileX, tileY, ms, rtSwitches, static_cast<unsigned long long>(draws), atlasIndex, captureMs,
      base ? 1 : 0, readTileBackdrop ? 1 : 0, origin);
}

void TilePerformanceLog::LogAtlas(int index, int width, int height, int tiles) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI("[TileAtlas] f=%llu idx=%d size=%dx%d tiles=%d",
       static_cast<unsigned long long>(frame.index), index, width, height, tiles);
}

void TilePerformanceLog::LogCapture(bool required, int rects, int width, int height,
                                    float rasterScale, double ms, uint64_t draws) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  int level = 0;
  if (IsTileLevelScale(rasterScale, &level)) {
    LOGI("[TileCapture] f=%llu kind=%s rects=%d size=%dx%d scale=%.4f draw=%llu ms=%.2f lvl=%d",
         static_cast<unsigned long long>(frame.index), required ? "req" : "opt", rects, width,
         height, static_cast<double>(rasterScale), static_cast<unsigned long long>(draws), ms,
         level);
  } else {
    LOGI("[TileCapture] f=%llu kind=%s rects=%d size=%dx%d scale=%.4f draw=%llu ms=%.2f lvl=g",
         static_cast<unsigned long long>(frame.index), required ? "req" : "opt", rects, width,
         height, static_cast<double>(rasterScale), static_cast<unsigned long long>(draws), ms);
  }
}

void TilePerformanceLog::LogBackdrop(float rasterScale, int tiles, int optional, int needed,
                                     int readable, int outside, int overlap, int offscreen,
                                     float overshoot, const char* reason) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active || needed == 0) {
    return;
  }
  LOGI(
      "[TileBackdrop] f=%llu scale=%.4f tiles=%d opt=%d needed=%d readable=%d "
      "miss=outside:%d,overlap:%d,offscreen:%d over=%.0f reason=%s",
      static_cast<unsigned long long>(frame.index), static_cast<double>(rasterScale), tiles,
      optional, needed, readable, outside, overlap, offscreen, static_cast<double>(overshoot),
      reason);
}

void TilePerformanceLog::LogBackdropBlendSubtree(const char* name, int depth, int blendMode,
                                                 bool passThroughBackground, bool canPassThrough,
                                                 float width, float height) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active || frame.loggedBlendSubtree) {
    return;
  }
  frame.loggedBlendSubtree = true;
  LOGI(
      "[TileBackdropBlend] f=%llu name=%s depth=%d blend=%d passThrough=%d canPass=%d "
      "size=%.0fx%.0f",
      static_cast<unsigned long long>(frame.index), name == nullptr ? "" : name, depth, blendMode,
      passThroughBackground ? 1 : 0, canPassThrough ? 1 : 0, static_cast<double>(width),
      static_cast<double>(height));
}

void TilePerformanceLog::LogBackdropMask(const char* name, int maskType, bool readable, float width,
                                         float height) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active || frame.loggedMask) {
    return;
  }
  frame.loggedMask = true;
  LOGI("[TileBackdropMask] f=%llu name=%s type=%d readable=%d size=%.0fx%.0f",
       static_cast<unsigned long long>(frame.index), name == nullptr ? "" : name, maskType,
       readable ? 1 : 0, static_cast<double>(width), static_cast<double>(height));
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
  char levels[160] = {};
  int levelsLength = 0;
  for (int level = 0; level < MAX_LEVEL_SLOTS; ++level) {
    if (frame.drawnByLevel[level] == 0) {
      continue;
    }
    auto written =
        std::snprintf(levels + levelsLength, sizeof(levels) - static_cast<size_t>(levelsLength),
                      levelsLength == 0 ? "L%d=%d" : ",L%d=%d", level, frame.drawnByLevel[level]);
    if (written <= 0 || static_cast<size_t>(levelsLength + written) >= sizeof(levels)) {
      break;
    }
    levelsLength += written;
  }
  LOGI(
      "[TilePerf] f=%llu t=%lld zoom=%.4f mode=%d surf=%dx%d tile=%d budget=%d lim=%.4f/%d "
      "rt=%u/%d starve=%d | tasks=%d req=%d reqB=%d reqG=%d reqT=%d grid=%d/%d base=%d/%d "
      "tree=%d/%d drop=%d read=%d pool=%d/%d evict=%d new=%d lvl=%s | ms cap=%.2f tiles=%.2f "
      "total=%.2f",
      static_cast<unsigned long long>(frame.index), static_cast<long long>(timestamp),
      static_cast<double>(info.zoomScale), info.updateMode, info.surfaceWidth, info.surfaceHeight,
      info.tileSize, info.budgetEnabled ? 1 : 0, static_cast<double>(info.budgetTimeMs),
      info.budgetRTSwitches, info.rtSwitches, info.budgetRTSwitches, info.starveFrames, tasks,
      frame.required, frame.reqBase, frame.reqGrid, frame.reqTree, frame.gridDrawn,
      frame.gridPicked, frame.baseDrawn, frame.basePicked, frame.treeDrawn, frame.treePicked,
      frame.dropped, frame.readTiles, info.poolSize, info.poolCapacity, frame.evicted, frame.fresh,
      levels, info.captureMs, info.tilesMs, totalMs);
  frame.active = false;
}

}  // namespace tgfx
