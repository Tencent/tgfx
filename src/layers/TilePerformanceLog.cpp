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

namespace tgfx {
namespace {
using LogClock = std::chrono::steady_clock;

constexpr double SLOW_TASK_MS = 2.0;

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
  double tileCaptureMs = 0.0;
  double worstTileMs = 0.0;
  int levelBatchTiles = 0;
  double levelBatchMs = 0.0;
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

void TilePerformanceLog::LogConfig(bool levelSurface, bool readBackdrop, double maxArea) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  LOGI("[TilePerfConfig] levelSurface=%d readBackdrop=%d maxArea=%.0f log=%d", levelSurface ? 1 : 0,
       readBackdrop ? 1 : 0, maxArea, TILE_PERF_LOG_ENABLED ? 1 : 0);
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

void TilePerformanceLog::CountTileCaptureMs(double ms) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  frame.tileCaptureMs += ms;
}

void TilePerformanceLog::CountWorstTile(double ms) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  frame.worstTileMs = std::max(frame.worstTileMs, ms);
}

void TilePerformanceLog::CountLevelBatch(int tiles, double ms) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  frame.levelBatchTiles += tiles;
  frame.levelBatchMs += ms;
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
                                 bool readTileBackdrop, uint64_t draws, int atlasIndex) {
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
      "base=%d read=%d",
      static_cast<unsigned long long>(frame.index), treeLevel, static_cast<double>(rasterScale),
      tileX, tileY, ms, rtSwitches, static_cast<unsigned long long>(draws), atlasIndex, captureMs,
      base ? 1 : 0, readTileBackdrop ? 1 : 0);
}

void TilePerformanceLog::LogStyleSource(const char* name, int children, double geometryMs,
                                        double contourMs, double contentMs, bool capture) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI("[TileStyleSource] f=%llu cap=%d name=%s children=%d geo=%.2f contour=%.2f content=%.2f",
       static_cast<unsigned long long>(frame.index), capture ? 1 : 0, name == nullptr ? "" : name,
       children, geometryMs, contourMs, contentMs);
}

void TilePerformanceLog::LogLevelBatch(int level, int cells, int surfaceWidth, int surfaceHeight,
                                       double ms) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI("[TileLevelBatch] f=%llu lvl=%d cells=%d surf=%dx%d ms=%.2f",
       static_cast<unsigned long long>(frame.index), level, cells, surfaceWidth, surfaceHeight, ms);
}

void TilePerformanceLog::LogLevelSurface(int level, int cells, int surfaceWidth, int surfaceHeight,
                                         float fill, int needed, int readable, int outside,
                                         int overlap, const char* reason, int planReadable) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI(
      "[TileLevelSurface] f=%llu lvl=%d cells=%d surf=%dx%d fill=%.0f%% needed=%d readable=%d "
      "outside=%d overlap=%d reason=%s plan=%d",
      static_cast<unsigned long long>(frame.index), level, cells, surfaceWidth, surfaceHeight,
      static_cast<double>(fill), needed, readable, outside, overlap, reason, planReadable);
}

void TilePerformanceLog::LogSlowLayerSplit(const char* name, double sourceMs, double contentMs,
                                           bool capture) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI("[TileLayerSplit] f=%llu cap=%d name=%s src=%.2f content=%.2f",
       static_cast<unsigned long long>(frame.index), capture ? 1 : 0, name == nullptr ? "" : name,
       sourceMs, contentMs);
}

void TilePerformanceLog::LogCaptureSlow(float rasterScale, double totalMs, double walkMs,
                                        double sourceMs, double runMs, int surfaceWidth,
                                        int surfaceHeight, float surfaceScale) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI(
      "[TileCaptureSlow] f=%llu scale=%.4f total=%.2f walk=%.2f src=%.2f run=%.2f "
      "surface=%dx%d density=%.3f",
      static_cast<unsigned long long>(frame.index), static_cast<double>(rasterScale), totalMs,
      walkMs, sourceMs, runMs, surfaceWidth, surfaceHeight, static_cast<double>(surfaceScale));
}

void TilePerformanceLog::LogSlowLayer(const char* name, double ms, bool capture, float width,
                                      float height) {
  if (!TILE_PERF_LOG_ENABLED) {
    return;
  }
  auto& frame = CurrentFrame();
  if (!frame.active) {
    return;
  }
  LOGI("[TileSlowLayer] f=%llu cap=%d name=%s size=%.0fx%.0f ms=%.2f",
       static_cast<unsigned long long>(frame.index), capture ? 1 : 0, name == nullptr ? "" : name,
       static_cast<double>(width), static_cast<double>(height), ms);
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
  LOGI("[TileCapture] f=%llu kind=%s rects=%d size=%dx%d scale=%.4f draw=%llu ms=%.2f",
       static_cast<unsigned long long>(frame.index), required ? "req" : "opt", rects, width, height,
       static_cast<double>(rasterScale), static_cast<unsigned long long>(draws), ms);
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
  LOGI(
      "[TilePerf] f=%llu t=%lld zoom=%.4f mode=%d surf=%dx%d tile=%d budget=%d lim=%.4f/%d "
      "rt=%u/%d starve=%d | tasks=%d req=%d reqB=%d reqG=%d reqT=%d grid=%d/%d base=%d/%d "
      "tree=%d/%d drop=%d read=%d | ms cap=%.2f tiles=%.2f total=%.2f "
      "| capt=%.2f batch=%d/%.2f worst=%.2f",
      static_cast<unsigned long long>(frame.index), static_cast<long long>(timestamp),
      static_cast<double>(info.zoomScale), info.updateMode, info.surfaceWidth, info.surfaceHeight,
      info.tileSize, info.budgetEnabled ? 1 : 0, static_cast<double>(info.budgetTimeMs),
      info.budgetRTSwitches, info.rtSwitches, info.budgetRTSwitches, info.starveFrames, tasks,
      frame.required, frame.reqBase, frame.reqGrid, frame.reqTree, frame.gridDrawn,
      frame.gridPicked, frame.baseDrawn, frame.basePicked, frame.treeDrawn, frame.treePicked,
      frame.dropped, frame.readTiles, info.captureMs, info.tilesMs, totalMs, frame.tileCaptureMs,
      frame.levelBatchTiles, frame.levelBatchMs, frame.worstTileMs);
  frame.active = false;
}

}  // namespace tgfx
