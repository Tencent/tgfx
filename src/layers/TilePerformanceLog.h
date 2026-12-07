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

#pragma once

#include <cstdint>
#include <string>

namespace tgfx {

/**
 * One tiled frame reported to the performance log. Counters of the tiles the frame drew or dropped
 * are kept by the logger itself, so callers only fill the environment that explains them.
 */
struct TilePerfFrameInfo {
  float zoomScale = 1.0f;
  int updateMode = 0;
  bool budgetEnabled = false;
  float budgetTimeMs = 0.0f;
  int budgetRTSwitches = 0;
  uint32_t rtSwitches = 0;
  int starveFrames = 0;
  int surfaceWidth = 0;
  int surfaceHeight = 0;
  int tileSize = 0;
  double captureMs = 0.0;
  double tilesMs = 0.0;
};

/**
 * Temporary performance log of the tiled renderer. The log is off by default; turning it on appends
 * one [TilePerf] line per tiled frame with the work it recorded, and one [TilePerfTile] line for
 * every tile that costs more than the slow threshold. The switch is process wide, so a run turns it
 * on once, either through DisplayList::SetTilePerformanceLog() or by setting TGFX_TILE_PERF_LOG to a
 * non-zero value. The file path defaults to .codebuddy/designs/analysis12071049.log and can be
 * overridden with TGFX_TILE_PERF_LOG_PATH or the path argument. Logging stays compiled in and a
 * disabled log only costs one flag check per frame and per task.
 */
class TilePerformanceLog {
 public:
  /**
   * Returns true when the log is enabled. The environment variables are read once, on the first
   * call, so a later change to them has no effect.
   */
  static bool Enabled();

  /**
   * Starts or stops the log. Enabling opens the file in append mode, creating its directory when
   * needed; a file that cannot be opened leaves the log disabled. An empty path keeps the current
   * path, or the default when the log was never enabled before.
   * @param enabled true to start writing, false to close the current file.
   * @param path the file to append to, or empty for the default.
   */
  static void SetEnabled(bool enabled, const std::string& path = {});

  /**
   * Starts the counters of a tiled frame. Does nothing while the log is disabled.
   */
  static void BeginFrame();

  /**
   * Drops the counters of a frame that leaves the tiled path before drawing any tile.
   */
  static void CancelFrame();

  /**
   * Counts a tile that a frame had to draw, whether the budget made it optional or not.
   */
  static void CountRequired();

  /**
   * Counts an optional tile and whether the budget let it draw.
   * @param grid true for a grid tile, false for a tree tile.
   * @param base true for a coarsest-level tree tile.
   * @param drawn true when the tile was drawn, false when it was dropped.
   */
  static void CountOptional(bool grid, bool base, bool drawn);

  /**
   * Appends a [TilePerfTile] line for a tile whose draw is slow enough to matter.
   * @param treeLevel the tree level of the tile, or -1 for a grid tile.
   * @param rasterScale the scale the tile is rasterized with.
   * @param tileX the column of the tile in its raster grid.
   * @param tileY the row of the tile in its raster grid.
   * @param ms the time the tile took, in milliseconds.
   * @param rtSwitches the render target switches the tile recorded.
   * @param captureMs the part of the time spent capturing backgrounds, in milliseconds.
   * @param base true when the tile is a coarsest-level tree tile.
   */
  static void LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                      uint32_t rtSwitches, double captureMs, bool base);

  /**
   * Appends the [TilePerf] line of the current frame and resets its counters. Does nothing when no
   * frame is active.
   * @param info the environment of the frame.
   */
  static void EndFrame(const TilePerfFrameInfo& info);
};

}  // namespace tgfx
