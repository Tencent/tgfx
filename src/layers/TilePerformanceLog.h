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
#include "tgfx/core/Rect.h"

namespace tgfx {

/**
 * Set to true to print the temporary performance log of tiled rendering to the console. The log
 * adds a [TilePerf] line per tiled frame and a [TilePerfTile] line for every slow tile, which the
 * caller can copy out of the console and process afterwards. Set it back to false once the
 * performance experiment ends.
 */
static constexpr bool TILE_PERF_LOG_ENABLED = true;

/**
 * One tiled frame reported to the performance log. Counters of the tiles the frame drew or dropped
 * are kept by the logger itself, so callers only fill the environment that explains them.
 */
struct TilePerfFrameInfo {
  const void* displayList = nullptr;
  const void* root = nullptr;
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
 * Temporary performance log of the tiled renderer, printed through LOGI so it shows up in the
 * console. Switched by TILE_PERF_LOG_ENABLED; while it is false every call returns immediately and
 * the compiler removes the work around it.
 */
class TilePerformanceLog {
 public:
  /**
   * Returns true when the log is enabled.
   */
  static bool Enabled();

  /**
   * Starts the counters of a tiled frame. Does nothing while the log is disabled.
   */
  static void BeginFrame();

  /**
   * Drops the counters of a frame that leaves the tiled path before drawing any tile.
   */
  static void CancelFrame();

  /**
   * Counts a required coarsest-level base tile.
   */
  static void CountRequiredBase();

  /**
   * Counts a required tile rasterized at the current zoom scale, which is a grid patch or a
   * continuous tile.
   */
  static void CountRequiredGrid();

  /**
   * Counts a required tile rasterized at a tree level scale, which is a fallback patch.
   */
  static void CountRequiredTree();

  /**
   * Counts an optional tile and whether the budget let it draw.
   * @param grid true for a grid tile, false for a tree tile.
   * @param base true for a coarsest-level tree tile.
   * @param drawn true when the tile was drawn, false when it was dropped.
   */
  static void CountOptional(bool grid, bool base, bool drawn);

  /**
   * Counts a tile that read its backdrop from its own pixels instead of a capture.
   * @param read true when the tile used its own pixels.
   */
  static void CountTileBackdrop(bool read);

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
   * @param readTileBackdrop true when the tile read its backdrops from its own pixels.
   */
  static void LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                      uint32_t rtSwitches, double captureMs, bool base, bool readTileBackdrop);

  /**
   * Appends a [TileCapture] line for one background capture call.
   * @param required true for the bulk capture of the required tasks of one scale.
   * @param rects the number of rects captured.
   * @param width the width of their union, in surface pixels.
   * @param height the height of their union, in surface pixels.
   * @param rasterScale the scale the capture renders at.
   * @param ms the time the capture took, in milliseconds.
   */
  static void LogCapture(bool required, int rects, int width, int height, float rasterScale,
                         double ms);

  /**
   * Appends a [DirtyLayer] line when a layer invalidates its content or transform, so a frame with
   * required dirty patches can be traced back to the layers that caused them.
   * @param kind "content" or "transform".
   * @param name the layer name, or an empty string.
   * @param bounds the layer render bounds, in global coordinates.
   * @param layer the layer address, for grouping repeated invalidations of the same layer.
   * @param root the root layer address, which links the line to the display list it belongs to.
   */
  static void LogLayerInvalidation(const char* kind, const char* name, const Rect& bounds,
                                   const void* layer, const void* root);

  /**
   * Appends a [DirtyFrame] line with the number and union of the dirty regions a frame received.
   * @param regions the number of dirty regions.
   * @param unionRect the union of the regions, in layer coordinates.
   * @param displayList the display list that rendered the frame.
   * @param root the root layer address of that display list.
   */
  static void LogDirtyFrame(int regions, const Rect& unionRect, const void* displayList,
                            const void* root);

  /**
   * Appends the [TilePerf] line of the current frame and resets its counters. Does nothing when no
   * frame is active.
   * @param info the environment of the frame.
   */
  static void EndFrame(const TilePerfFrameInfo& info);
};

}  // namespace tgfx
