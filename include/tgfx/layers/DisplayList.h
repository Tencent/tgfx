/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <deque>
#include <memory>
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayListTypes.h"
#include "tgfx/layers/Layer.h"

namespace tgfx {
class RootLayer;
class DisplayListRenderer;
struct DisplayListRenderParams;
struct TileRenderOptions;

/**
 * DisplayList represents a collection of layers can be drawn to a Surface. Note: All layers in the
 * display list are not thread-safe and should only be accessed from a single thread.
 */
class DisplayList {
 public:
  DisplayList();

  virtual ~DisplayList();

  /**
   * Returns the root layer of the display list. Note: The root layer cannot be added to another
   * layer. Therefore, properties like alpha, blendMode, position, matrix, visibility, scrollRect,
   * and mask have no effect on the root layer since it will never have a parent.
   */
  Layer* root() const;

  /**
   * Returns the current scale factor applied to the layer tree. This factor determines how much the
   * layer tree is scaled during rendering. Adjusting the zoomScale to scale the layer tree is more
   * efficient than applying a matrix directly, as it avoids invalidating the layer tree's internal
   * caches. The default value is 1.0f.
   */
  float zoomScale() const;

  /**
   * Sets the scale factor for the layer tree. This factor determines how much the layer tree is
   * scaled during rendering. Adjusting the zoomScale to scale the layer tree is more efficient than
   * applying a matrix directly, as it avoids invalidating the layer tree's internal caches. The
   * default value is 1.0f.
   */
  void setZoomScale(float zoomScale);

  /**
   * Returns the integer multiplier used for zoom scale precision. This value determines the
   * smallest step by which the zoom scale can change. For example, a precision of 100 means the
   * zoom scale can be adjusted in increments of 0.01 (1/100). Internally, the zoom scale is stored
   * as an integer. The precision is used to convert the zoom scale to an integer as follows:
   * - When zooming in (scale >= 1.0), the scale is multiplied by the precision.
   * - When zooming out (scale < 1.0), the reciprocal of the scale is multiplied by the precision.
   * The default precision is 1000, allowing zoom scale adjustments in steps of 0.001f.
   */
  int zoomScalePrecision() const {
    return _zoomScalePrecision;
  }

  /**
   * Sets the integer multiplier used for zoom scale precision. The quantized zoom scale is updated
   * immediately. Cached rendering state is invalidated on the next render when the precision or
   * effective zoom scale changes; tiles cached at the previous zoom scale may remain available as
   * fallbacks until evicted.
   */
  void setZoomScalePrecision(int precision);

  /**
   * Returns the current content offset of the layer tree after applying the zoomScale. This offset
   * determines how far the origin of the layer tree is shifted relative to the surface's origin.
   * Adjusting the contentOffset to move the layer tree is more efficient than applying a matrix
   * directly, as it avoids invalidating the layer tree's internal caches. The default value is
   * (0, 0).
   */
  const Point& contentOffset() const {
    return _contentOffset;
  }

  /**
   * Sets the content offset of the layer tree after applying the zoomScale. This offset determines
   * how far the origin of the layer tree is shifted relative to the surface's origin. Adjusting the
   * contentOffset to move the layer tree is more efficient than applying a matrix directly, as it
   * avoids invalidating the layer tree's internal caches. The default value is (0, 0).
   * Note: The provided values are rounded to the nearest integer pixels internally to ensure
   * pixel-perfect alignment across different rendering modes.
   */
  void setContentOffset(float offsetX, float offsetY);

  /**
   * Returns the current render mode of the display list. The render mode determines how the display
   * list is rendered to the target surface. The default render mode is RenderMode::Partial.
   */
  RenderMode renderMode() const;

  /**
   * Sets the render mode of the display list. The render mode determines how the display list is
   * rendered to the target surface. The default render mode is RenderMode::Partial.
   */
  void setRenderMode(RenderMode renderMode);

  /**
   * Returns the tile size used in tiled rendering mode. This setting is ignored in other render
   * modes. It specifies the width and height of each tile when rendering the display list in tiled
   * mode. The tile size must be between 16 and 2048 pixels and should be a power of two. The
   * default is 256 pixels.
   */
  int tileSize() const;

  /**
   * Sets the size of the tiles used in tiled rendering mode.
   *
   * The tile pool derives its capacity from the surface instead of taking a tile count: a viewport
   * needs roughly one tile per tile-sized cell plus up to four fallback levels above it, so a fixed
   * count either wastes memory on small surfaces or runs out on large ones. The demand is rounded
   * up to whole atlases (up to 4096x4096 RGBA each, 64 MB), which reserves about this much for the
   * default 256 pixel tile when all four levels fit:
   *
   *    surface            reserved tile memory
   *    1080x2400 (phone)  192 MB
   *    1600x900           128 MB
   *    3840x2160 (4K)     384 MB
   *    7680x4320 (8K)     1280 MB
   *
   * A smaller tile needs more slots for the same viewport and a larger one needs fewer, so the
   * reserved amount changes with this value: 128 pixels reserves about 128 MB for a phone-sized
   * surface and 512 pixels about 256 MB. Changing this value or the surface size recomputes the
   * capacity, so set it before rendering rather than per frame.
   *
   * TileUpdateMode::Immediate keeps no fallback level, so it reserves about a third of the amounts
   * in the table; setMaxTileCount() lowers them further.
   */
  void setTileSize(int tileSize);

  /**
   * Returns the maximum number of tiles the pool may allocate, or 0 when the pool sizes itself from
   * the surface.
   */
  int maxTileCount() const;

  /**
   * Sets the maximum number of tiles the pool may allocate. A value of 0, the default, keeps the
   * capacity derived from the surface: the viewport plus up to four fallback levels above it, whose
   * memory setTileSize() lists.
   *
   * The limit is a ceiling, not a quota: a count above the computed capacity changes nothing, and
   * one below what covering the viewport needs is raised to it. The fallback levels are what give
   * way, from the coarsest level down. Tiles and atlases are allocated whole, so the count is
   * rounded down to atlases: a 4096x4096 atlas holds 256 tiles of the default size, so a limit of
   * 300 means one atlas. In tiled rendering, setting a finite limit lower than the previous one,
   * or setting one while the limit was 0, resets the tile pool and atlases on the next render so
   * the smaller capacity takes effect; raising the limit or setting it to 0 keeps existing
   * atlases.
   *
   * The count is in tiles, so the memory it bounds depends on tileSize(); an atlas of the default
   * size takes 64 MB.
   */
  void setMaxTileCount(int count);

  /**
   * Returns the current tile update mode. This setting only applies in tiled rendering mode and
   * controls how missing tiles are produced when the zoomScale changes. The default is
   * TileUpdateMode::Immediate.
   */
  TileUpdateMode tileUpdateMode() const;

  /**
   * Sets the tile update mode used in tiled rendering mode.
   */
  void setTileUpdateMode(TileUpdateMode mode);

  /**
   * Returns the per-frame budget for rasterizing missing tiles. This setting only applies in
   * tiled rendering mode and is ignored when tileUpdateMode() is TileUpdateMode::Immediate. While
   * the viewport stays still, the budget rasterizes the missing tiles and prepares fallbacks for
   * later zoom. While it zooms or pans, the budget instead sharpens the displayed fallbacks one
   * step at a time, coarse first. Areas nothing covers yet are rasterized with the coarsest level:
   * TileUpdateMode::Smooth does that without spending the budget, while TileUpdateMode::Fast spends
   * it, so the areas the budget does not reach keep the background. Higher values fill the screen
   * faster during zoom and pan at the cost of per-frame GPU load; lower values prioritize stable
   * frame rate.
   */
  int maxTilesRefinedPerFrame() const;

  /**
   * Sets the maximum number of tiles processed per frame in tiled rendering mode. The budget covers
   * both the missing tiles at the current zoomScale and the fallbacks prepared for a later zoom. A
   * value of 0 disables refinement, so a tile stays at the fallback it was drawn with and the tiled
   * loop stops asking for frames once the viewport is covered.
   */
  void setMaxTilesRefinedPerFrame(int count);

  /**
   * Returns the smallest scale fallback tiles are rasterized at in tiled rendering mode. Zero means
   * no limit. The default value is 0.
   */
  float minFallbackScale() const;

  /**
   * Sets the smallest scale fallback tiles are rasterized at in tiled rendering mode. Fallback tiles
   * coarser than this are not rasterized, because one covers a large area of the layer tree and
   * costs nearly as much as the whole tree. This bounds the cost of preparing fallbacks; it does not
   * keep the screen from showing a coarser tile that was cached earlier. The scale is rounded to
   * zoomScalePrecision(). Zero or a negative value removes the limit.
   * @param scale The smallest fallback raster scale, or a non-positive value to remove the limit.
   */
  void setMinFallbackScale(float scale);

  /**
   * Returns the time budget, in microseconds, for rasterizing tiles in one frame of tiled
   * rendering. Zero means no limit. The default value is 0.
   */
  float tileTimeBudget() const;

  /**
   * Sets the time budget, in microseconds, for rasterizing tiles in one frame of tiled rendering.
   * Once it expires, the frame stops after the block of tiles it is drawing, leaves the rest to a
   * later frame, and keeps showing the coarser levels already cached. Inside a tile, a subtree
   * cache that would have to be rebuilt is replaced by the cached size nearest to it, which leaves
   * that tile to be rasterized again later. A zero budget disables both behaviors.
   * @param microseconds The time budget in microseconds, or a non-positive value to disable it.
   */
  void setTileTimeBudget(float microseconds);

  /**
   * Returns the background color of the display list. The background is an infinite rectangle that
   * covers the entire display area and is drawn using the SrcOver blend mode during rendering.
   * It is only drawn in the DisplayList::render() path, not when calling Layer::draw() directly.
   * The default value is transparent.
   */
  Color backgroundColor() const {
    return _backgroundColor;
  }

  /**
   * Sets the background color of the display list.
   */
  void setBackgroundColor(const Color& color);

  /**
   * Returns the maximum cache size (longest edge in pixels) for subtree caching. Default is 0
   * (disabled).
   *
   * When enabled, starting from the root layer, any static subtree (where neither the layer nor
   * its descendants have modified properties) whose rendered longest edge is smaller than maxSize
   * will be cached as a texture. The cache uses a mipmap-style scaling strategy, snapping to
   * power-of-2 fractions of maxSize (e.g., maxSize, maxSize/2, maxSize/4, ...) to minimize memory
   * waste. Once a subtree is cached, subsequent renders skip child traversal entirely, greatly
   * improving rendering performance. This optimization is particularly effective in zoom-out
   * scenarios where dense graphics are packed into a smaller screen area.
   */
  int subtreeCacheMaxSize() const {
    return _subtreeCacheMaxSize;
  }

  /**
   * Sets the maximum cache size (longest edge in pixels) for subtree caching. Default is 0 (disabled).
   */
  void setSubtreeCacheMaxSize(int maxSize);

  /**
   * Sets whether to show dirty regions during rendering. When enabled, the dirty regions will be
   * highlighted in the rendered output. This is useful for debugging to visualize which parts of
   * the display list are being updated. The default value is false.
   */
  void showDirtyRegions(bool show);

  /**
   * Returns true if the display list needs another rendering pass. Changed content is one reason,
   * but in tiled rendering mode this also stays true while fallback tiles are still being prepared
   * after a zoom or pan, even when no content changed. Use it to decide whether to render again; it
   * does not mean the pixels seen so far are stale, so it is not a signal to re-upload or invalidate
   * whatever consumed the previous frame.
   */
  bool hasContentChanged() const;

  /**
   * Renders the display list onto the given surface. The draws are recorded, so the caller submits
   * them as it presents the surface, typically once per frame with Context::flushAndSubmit(). Many
   * frames recorded into one submission can exceed what a driver takes in a single command buffer,
   * and a driver that drops that submission leaves the whole surface unpainted.
   * @param surface The surface to render the display list on.
   * @param autoClear If true, the surface will be cleared before rendering the display list.
   * Otherwise, the display list will be rendered over the existing content.
   */
  void render(Surface* surface, bool autoClear = true);

 private:
  std::shared_ptr<RootLayer> _root = nullptr;
  Color _backgroundColor = Color::Transparent();
  int64_t _zoomScaleInt = 1000;
  int _zoomScalePrecision = 1000;
  Point _contentOffset = {};
  int _subtreeCacheMaxSize = 0;
  bool _showDirtyRegions = false;
  bool _hasContentChanged = false;
  std::deque<std::vector<Rect>> lastDirtyRegions = {};
  std::unique_ptr<TileRenderOptions> tileOptions;
  std::unique_ptr<DisplayListRenderer> renderer;

  DisplayListRenderParams makeDisplayListRenderParams() const;

  void renderDirtyRegions(Canvas* canvas, std::vector<Rect> dirtyRegions);
};
}  // namespace tgfx
