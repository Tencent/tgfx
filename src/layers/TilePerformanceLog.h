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
  int poolSize = 0;
  int poolCapacity = 0;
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
   * @param treeLevel the tree level of the tile.
   */
  static void CountRequiredBase(int treeLevel);

  /**
   * Counts a required tile rasterized at the current zoom scale, which is a grid patch or a
   * continuous tile.
   */
  static void CountRequiredGrid();

  /**
   * Counts a required tile rasterized at a tree level scale, which is a fallback patch.
   * @param treeLevel the tree level of the tile.
   */
  static void CountRequiredTree(int treeLevel);

  /**
   * Counts an optional tile and whether the budget let it draw.
   * @param grid true for a grid tile, false for a tree tile.
   * @param base true for a coarsest-level tree tile.
   * @param drawn true when the tile was drawn, false when it was dropped.
   * @param treeLevel the tree level of the tile, or -1 for a grid tile.
   */
  static void CountOptional(bool grid, bool base, bool drawn, int treeLevel);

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
   * @param origin how the slot was obtained: 0 recycled, 1 evicted, 2 created for this frame.
   */
  static void LogTask(int treeLevel, float rasterScale, int tileX, int tileY, double ms,
                      uint32_t rtSwitches, double captureMs, bool base, bool readTileBackdrop,
                      uint64_t draws, int atlasIndex, int origin);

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
   * Counts the tiles the pool evicted to make room for the current frame, so a tile that is built
   * again and again can be told apart from one the dirty regions dropped.
   * @param count the number of tiles handed out by the eviction.
   */
  static void CountEvicted(int count);

  /**
   * Counts the tiles the frame took from atlas slots created for it, so a slow tile can be told
   * apart from one that reused a slot of an earlier frame.
   * @param count the number of slots created for the frame.
   */
  static void CountFresh(int count);

  /**
   * Appends a [TileInvalidate] line when the dirty regions of the frame reached the tile pool, so
   * the reason a fallback level is rebuilt can be told from the counters: a patched fallback tile
   * is rasterized again on the spot, an erased one is left to the next top-up.
   * @param zoomScale the zoom scale the frame renders with.
   * @param cameraMoved true when the zoom scale or the content offset differs from the last frame.
   * @param dirtyRects the number of dirty regions the frame reported.
   * @param dirtyWidth the width of their union, in screen pixels.
   * @param dirtyHeight the height of their union, in screen pixels.
   * @param currentCovers true when the tiles of the current scale cover the visible content.
   * @param baseLevel the tree level of the current scale, i.e. the first index of the arrays.
   * @param levelCount the number of fallback levels the frame keeps.
   * @param patched the number of fallback tiles rewritten in place, per level from baseLevel.
   * @param erased the number of fallback tiles dropped from the slot pool, per level from
   * baseLevel.
   * @param stale the number of dropped tiles whose scale is neither the current one nor a level.
   * @param covered the number of fallback tiles skipped because finer content covers them.
   */
  static void LogInvalidate(float zoomScale, bool cameraMoved, int dirtyRects, float dirtyWidth,
                            float dirtyHeight, bool currentCovers, int baseLevel, int levelCount,
                            const int* patched, const int* erased, int stale, int covered);

  /**
   * Appends a [TileDirty] line for every region a layer adds to the frame's dirty list, so the
   * region a [TileInvalidate] line reports can be traced back to the layer that produced it.
   * @param name the layer's name.
   * @param depth its distance from the root, 0 for a direct child of the root.
   * @param reason where the region comes from: contentOld or contentNew for a content change,
   * transform for a moved layer, childAdd or childRemove for a child list change.
   * @param x the left edge of the region, in layer space.
   * @param y the top edge of the region, in layer space.
   * @param width the width of the region.
   * @param height the height of the region.
   * @param rootName the name of the root's first child, which tells the display list apart.
   * @param rootChildren the number of children the root holds.
   */
  static void LogDirty(const char* name, int depth, const char* reason, float x, float y,
                       float width, float height, const char* rootName, int rootChildren);

  /**
   * Appends a [TileDirtyCause] line at the property setter that invalidates a layer's content, so
   * the source of the dirty region can be told apart: a new image, a rebuilt path, or a rebuilt
   * vector element list.
   * @param name the name of the layer the replaced property belongs to.
   * @param layerType the LayerType of that layer.
   * @param reason the setter that ran, such as patternImage, path or vectorContents.
   */
  static void LogDirtyCause(const char* name, int layerType, const char* reason);

  /**
   * Appends a [TileShapePath] line when a shape layer takes a new path, with the metrics of that
   * path, so a rebuild that produces the same geometry can be told from a real edit.
   * @param name the layer's name.
   * @param layerType the LayerType of the layer.
   * @param verbs the number of verbs in the new path, or -1 when the shape is not a simple path.
   * @param points the number of points in the new path, or -1 when the shape is not a simple path.
   * @param width the width of the new path bounds.
   * @param height the height of the new path bounds.
   */
  static void LogShapePath(const char* name, int layerType, int verbs, int points, float width,
                           float height);

  /**
   * Appends a [TileDirtyImage] line when an image layer replaces its image, so an image-driven
   * dirty region can be told from an edit the document made.
   * @param name the layer's name.
   * @param oldWidth the width of the previous image, or 0 when there was none.
   * @param oldHeight the height of the previous image, or 0 when there was none.
   * @param newWidth the width of the new image, or 0 when it was dropped.
   * @param newHeight the height of the new image, or 0 when it was dropped.
   */
  static void LogImageUpdate(const char* name, int oldWidth, int oldHeight, int newWidth,
                             int newHeight);

  /**
   * Appends the [TilePerf] line of the current frame and resets its counters. Does nothing when no
   * frame is active.
   * @param info the environment of the frame.
   */
  static void EndFrame(const TilePerfFrameInfo& info);
};

}  // namespace tgfx
