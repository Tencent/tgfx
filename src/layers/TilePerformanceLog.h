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
  // The part of tilesMs spent capturing single tiles, and the slowest tile of the frame.
  double tileCaptureMs = 0.0;
  double worstTileMs = 0.0;
  // The continuous level batch of the frame: how many tiles it covered and what it cost.
  int levelBatchTiles = 0;
  double levelBatchMs = 0.0;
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
   * Appends a [TilePerfConfig] line once per process, so every recording states which experiment
   * switches it ran with.
   * @param levelSurface whether the continuous level surface path is enabled.
   * @param readBackdrop whether its batch skips the capture pass.
   * @param maxArea the largest continuous surface it may allocate, in pixels.
   */
  static void LogConfig(bool levelSurface, bool readBackdrop, double maxArea);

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
   * Counts the capture a single tile did for itself, in milliseconds.
   */
  static void CountTileCaptureMs(double ms);

  /**
   * Counts the slowest tile of the frame.
   */
  static void CountWorstTile(double ms);

  /**
   * Counts the continuous level batch of the frame.
   * @param tiles the number of tiles it covered.
   * @param ms the time its draw and split took, in milliseconds.
   */
  static void CountLevelBatch(int tiles, double ms);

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
   * @param draws the draw calls the tile recorded.
   * @param atlasIndex the index of the tile atlas surface the tile was drawn into.
   */
  static void LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                      uint32_t rtSwitches, double captureMs, bool base, bool readTileBackdrop,
                      uint64_t draws, int atlasIndex);

  /**
   * Appends a [TileStyleSource] line for a layer whose style sources took long enough to matter,
   * split by the recording it spent its time in.
   * @param name the layer's name.
   * @param children the number of children it recorded.
   * @param geometryMs the part spent recording its geometry.
   * @param contourMs the part spent recording its content contour.
   * @param contentMs the part spent recording its content.
   * @param capture whether this ran in the background capture pass.
   */
  static void LogStyleSource(const char* name, int children, double geometryMs, double contourMs,
                             double contentMs, bool capture);

  /**
   * Appends a [TileLevelBatch] line when a frame draws its coarsest fallback batch into one
   * continuous surface.
   * @param level the tree level of the batch.
   * @param cells the number of tiles it covered.
   * @param surfaceWidth the width of the surface it drew into, in pixels.
   * @param surfaceHeight the height of the surface it drew into, in pixels.
   * @param ms the time the draw and the split took, in milliseconds.
   */
  static void LogLevelBatch(int level, int cells, int surfaceWidth, int surfaceHeight, double ms);

  /**
   * Appends a [TileLevelSurface] line for the coarsest fallback batch of a frame, describing the
   * continuous surface that would replace drawing its tiles one by one.
   * @param level the tree level of the batch.
   * @param cells the number of tiles the batch rasterizes.
   * @param surfaceWidth the width the continuous surface would need, in pixels.
   * @param surfaceHeight the height the continuous surface would need, in pixels.
   * @param fill the percentage of that surface the tiles actually cover.
   * @param needed whether the batch draws a background style at all.
   * @param readable whether every one of them could read the continuous surface.
   * @param outside whether one of them samples past it.
   * @param overlap whether one of them samples an earlier style's output.
   * @param reason the offscreen condition that rejected the batch, or "none".
   * @param planReadable whether the continuous surface alone would serve the batch: every style
   * fits inside it and none draws through a layer-filter or 3D offscreen.
   */
  static void LogLevelSurface(int level, int cells, int surfaceWidth, int surfaceHeight, float fill,
                              int needed, int readable, int outside, int overlap,
                              const char* reason, int planReadable);

  /**
   * Appends a [TileLayerSplit] line for a layer whose direct draw took long enough to matter,
   * splitting the time into building its style sources and drawing its content.
   * @param name the layer's name.
   * @param sourceMs the part spent building and caching the layer style sources.
   * @param contentMs the part spent drawing the content and its styles.
   * @param capture true when the draw ran in the background capture pass.
   */
  static void LogSlowLayerSplit(const char* name, double sourceMs, double contentMs, bool capture);

  /**
   * Appends a [TileCaptureSlow] line for a capture that took long enough to matter, broken down by
   * phase, so the reason a capture stalls can be read straight from the log.
   * @param rasterScale the scale the capture renders at.
   * @param totalMs the time the whole capture took, in milliseconds.
   * @param walkMs the part spent walking the tree for the styles it serves.
   * @param sourceMs the part spent creating the background surface.
   * @param runMs the part spent replaying the layer tree into it.
   * @param surfaceWidth the width of the background surface, in pixels.
   * @param surfaceHeight the height of the background surface, in pixels.
   * @param surfaceScale the density the background surface renders at.
   */
  static void LogCaptureSlow(float rasterScale, double totalMs, double walkMs, double sourceMs,
                             double runMs, int surfaceWidth, int surfaceHeight, float surfaceScale);

  /**
   * Appends a [TileSlowLayer] line for a layer whose draw took long enough to matter, so a slow
   * capture can be traced to the layer it spent its time in.
   * @param name the layer's name.
   * @param ms the time the layer's draw took, in milliseconds.
   * @param capture true when the draw ran in the background capture pass.
   * @param width the width of its render bounds, in global coordinates.
   * @param height the height of its render bounds, in global coordinates.
   */
  static void LogSlowLayer(const char* name, double ms, bool capture, float width, float height);

  /**
   * Appends a [TileAtlas] line whenever the tiled renderer allocates a new tile atlas surface, so a
   * one-off slow tile can be matched against the atlas it had to bring up.
   * @param index the index of the new surface in the tile surface list.
   * @param width the width of the atlas, in pixels.
   * @param height the height of the atlas, in pixels.
   * @param tiles the number of tiles the atlas holds.
   */
  static void LogAtlas(int index, int width, int height, int tiles);

  /**
   * Appends a [TileCapture] line for one background capture call.
   * @param required true for the bulk capture of the required tasks of one scale.
   * @param rects the number of rects captured.
   * @param width the width of their union, in surface pixels.
   * @param height the height of their union, in surface pixels.
   * @param rasterScale the scale the capture renders at.
   * @param ms the time the capture took, in milliseconds.
   * @param draws the draw calls the capture recorded.
   */
  static void LogCapture(bool required, int rects, int width, int height, float rasterScale,
                         double ms, uint64_t draws);

  /**
   * Appends a [TileBackdrop] line with what the tile path would have done for the tiles of one
   * raster scale that the frame still sends through the capture pass.
   * @param rasterScale the scale the tiles are rasterized with.
   * @param tiles the number of tiles the capture pass serves at this scale.
   * @param optional the number of them that the budget could have dropped.
   * @param needed the number of them that draw a background style at all.
   * @param readable the number of those that could read every backdrop from the tile.
   * @param outside the number of them whose style samples content outside the tile.
   * @param overlap the number of them whose style samples an earlier background style's output.
   * @param offscreen the number of them whose style is drawn through an offscreen subtree or from
   * another style position.
   * @param overshoot how far past the tile the largest rejected sampling area reaches, in pixels.
   * @param reason the offscreen condition that rejected the most of them.
   */
  static void LogBackdrop(float rasterScale, int tiles, int optional, int needed, int readable,
                          int outside, int overlap, int offscreen, float overshoot,
                          const char* reason);

  /**
   * Appends a [TileBackdropBlend] line the first time a frame rejects the tile path because a
   * subtree holds a blend mode, so the reason can be checked against the layer that set it.
   * @param name the layer's name.
   * @param depth its distance from the root, 0 being the root.
   * @param blendMode its blend mode.
   * @param passThroughBackground its passThroughBackground flag.
   * @param canPassThrough whether it can pass its background through to its children.
   * @param width the width of its render bounds, in global coordinates.
   * @param height the height of its render bounds, in global coordinates.
   */
  static void LogBackdropBlendSubtree(const char* name, int depth, int blendMode,
                                      bool passThroughBackground, bool canPassThrough, float width,
                                      float height);

  /**
   * Appends a [TileBackdropMask] line the first time a frame meets a masked layer, so the mask types
   * a document uses can be checked against the rule that decides whether the tile path may read.
   * @param name the masked layer's name.
   * @param maskType its LayerMaskType value: 0 alpha, 1 contour, 2 luminance, 3-5 the inverted ones.
   * @param readable whether the tile path is allowed to read through this mask.
   * @param width the width of its render bounds, in global coordinates.
   * @param height the height of its render bounds, in global coordinates.
   */
  static void LogBackdropMask(const char* name, int maskType, bool readable, float width,
                              float height);

  /**
   * Appends the [TilePerf] line of the current frame and resets its counters. Does nothing when no
   * frame is active.
   * @param info the environment of the frame.
   */
  static void EndFrame(const TilePerfFrameInfo& info);
};

}  // namespace tgfx
