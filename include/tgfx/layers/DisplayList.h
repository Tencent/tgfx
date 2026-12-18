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

#include <chrono>
#include <deque>
#include <unordered_map>
#include "tgfx/core/Surface.h"
#include "tgfx/layers/Layer.h"

namespace tgfx {
class RootLayer;
class Tile;
class TilePool;
class BlankTileSet;
class DrawTask;
struct BackgroundSnapshotMap;
struct CrossPassCache;
struct RenderBudget;
struct TreeLevelCoverage;

/**
 * RenderMode defines the different modes of rendering a DisplayList.
 */
enum class RenderMode {
  /**
   * Direct rendering mode. In this mode, the display list is rendered directly to the target
   * surface without any caching or optimization.
   */
  Direct,

  /**
   * Partial rendering mode. In this mode, only the dirty regions of the display list are rendered
   * to the target surface. This can improve performance when only a small part of the display list
   * changes. However, enabling partial rendering may cause some blending issues, since all layers
   * are first drawn onto a cached surface before being composited onto the target surface. Partial
   * rendering also requires extra memory (equal to the size of the target surface) to cache the
   * previous frame. This is the default rendering mode.
   */
  Partial,

  /**
   * Tiled rendering mode. In this mode, the display list is split into tiles, and each tile is
   * cached separately. This improves performance by redrawing only the parts of the display list
   * that have changed, and also enables efficient scrolling and zooming using contentOffset and
   * zoomScale. Only the portions of tiles that overlap dirty regions are redrawn, not the entire
   * tile. Tiles reached only by dirty regions outside the viewport are invalidated instead of
   * redrawn; they are rasterized again once the viewport reaches them. Whenever possible, adjacent
   * tiles are combined into a single draw call to reduce the total number of draw calls. Performance is similar to partial rendering when the viewport isn’t
   * zoomed or scrolled, though tiled rendering uses a bit more memory. However, for zooming and
   * scrolling, tiled rendering is much more efficient than partial rendering.
   */
  Tiled
};

/**
 * TileUpdateMode defines how missing tiles are produced in tiled rendering mode when the
 * zoomScale changes or when the viewport scrolls into uncached regions. A missing tile either
 * shows a fallback, which is a coarser rendering of the same content prepared ahead of time or the
 * tile of an earlier zoom scale, and is therefore still usable after the zoom changes, or is
 * rasterized at the current zoomScale. A frame with nothing left to rasterize prepares fallbacks
 * for later zoom instead.
 *
 * TileUpdateMode::Smooth and TileUpdateMode::Fast trade memory for zoom smoothness by keeping up to
 * four fallback levels above the current zoom scale; see setTileSize() for how much memory that
 * reserves.
 */
enum class TileUpdateMode {
  /**
   * Missing tiles are rasterized at the current zoomScale, and no fallback is prepared ahead of
   * time. This produces the highest visual fidelity but may cause frame drops during heavy zoom or
   * pan. A tile cached at another scale still shows in place of one the time budget did not reach.
   * This is the default mode.
   */
  Immediate,

  /**
   * A missing tile shows the fallback covering it as a temporary stand-in, which produces brief
   * zoom blur. While the viewport moves, the budget sharpens those fallbacks one step at a time and
   * no exact tile is rasterized; the tiles at the current zoomScale start filling in once the
   * viewport stops, at most setMaxTilesRefinedPerFrame() per frame to keep the frame rate stable.
   * An area no fallback covers yet is rasterized within the same frame, so the screen always shows
   * content. While the pool is still preparing fallbacks for a later zoom, hasContentChanged() keeps
   * returning true so a caller that renders on demand finishes that work.
   */
  Smooth,

  /**
   * Same as Smooth, except that rasterizing an area no fallback covers yet comes out of the same
   * setMaxTilesRefinedPerFrame() budget as the refinement, so a zoom that uncovers more cells than
   * the budget allows leaves those cells with what covers them, an earlier zoom scale's tiles or
   * the background color. This keeps the frame rate stable during heavy zoom or pan at the cost of
   * longer-lasting blur or background-colored regions.
   */
  Fast
};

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
   * Sets the integer multiplier used for zoom scale precision. Resets all cached rendering state,
   * including tiles, pending redraws, partial-cache surfaces and surface caches, because the
   * quantized zoom scale and the keys derived from it may change.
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
  RenderMode renderMode() const {
    return _renderMode;
  }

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
  int tileSize() const {
    return _tileSize;
  }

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
  int maxTileCount() const {
    return _maxTileCount;
  }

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
   * or setting one while the limit was 0, resets the tile pool and atlases so the smaller capacity
   * takes effect immediately; raising the limit or setting it to 0 keeps existing atlases.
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
  TileUpdateMode tileUpdateMode() const {
    return _tileUpdateMode;
  }

  /**
   * Sets the tile update mode used in tiled rendering mode.
   */
  void setTileUpdateMode(TileUpdateMode mode) {
    if (_tileUpdateMode == mode) {
      return;
    }
    _tileUpdateMode = mode;
    // The capacity depends on the mode: Immediate keeps no fallback level, so nothing reserves room
    // for one.
    totalTileCount = 0;
  }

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
  int maxTilesRefinedPerFrame() const {
    return _maxTilesRefinedPerFrame;
  }

  /**
   * Sets the maximum number of tiles processed per frame in tiled rendering mode. The budget covers
   * both the missing tiles at the current zoomScale and the fallbacks prepared for a later zoom. A
   * value of 0 disables refinement, so a tile stays at the fallback it was drawn with and the tiled
   * loop stops asking for frames once the viewport is covered.
   */
  void setMaxTilesRefinedPerFrame(int count) {
    _maxTilesRefinedPerFrame = count;
  }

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
  float tileTimeBudget() const {
    return _tileTimeBudget;
  }

  /**
   * Sets the time budget, in microseconds, for rasterizing tiles in one frame of tiled rendering.
   * Once it expires, the frame stops after the block of tiles it is drawing, leaves the rest to a
   * later frame, and keeps showing the coarser levels already cached. Inside a tile, a subtree
   * cache that would have to be rebuilt is replaced by the cached size nearest to it, which leaves
   * that tile to be rasterized again later. A zero budget disables both behaviors.
   * @param microseconds The time budget in microseconds, or a non-positive value to disable it.
   */
  void setTileTimeBudget(float microseconds) {
    auto budget = microseconds > 0.0f ? microseconds : 0.0f;
    if (_tileTimeBudget == budget) {
      return;
    }
    _tileTimeBudget = budget;
    _hasContentChanged = true;
  }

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
  RenderMode _renderMode = RenderMode::Partial;
  int _tileSize = 256;
  int _maxTileCount = 0;
  TileUpdateMode _tileUpdateMode = TileUpdateMode::Immediate;
  int _maxTilesRefinedPerFrame = 5;
  float _tileTimeBudget = 0.0f;
  int64_t _minFallbackScaleInt = 0;
  int _subtreeCacheMaxSize = 0;
  bool _showDirtyRegions = false;
  bool _hasContentChanged = false;
  bool hasZoomBlurTiles = false;
  int64_t lastZoomScaleInt = 1000;
  Point lastContentOffset = {};
  Point mousePosition = {};
  int totalTileCount = 0;
  int lastViewportWidth = 0;
  int lastViewportHeight = 0;
  int treeLevelCount = 0;
  std::vector<std::shared_ptr<Surface>> surfaceCaches = {};
  std::unique_ptr<TilePool> tilePool;
  std::unique_ptr<BlankTileSet> blankTiles;
  std::vector<std::shared_ptr<Tile>> emptyTiles = {};
  // Tiles drawn with subtree caches borrowed after the budget ran out; they are redrawn exactly
  // next frame while the screen keeps showing the borrowed result.
  struct ExactRedraw {
    std::shared_ptr<Tile> tile = nullptr;
    float rasterScale = 0.0f;
  };
  std::vector<ExactRedraw> pendingExactRedraws = {};
  // Consecutive frames in which optional tile work was selected but the budget skipped all of it.
  int budgetStarveFrames = 0;
  // Smoothed measured cost of a base tile at each tree level, used to estimate the next one.
  std::unordered_map<int, double> baseCostUs = {};
  std::deque<std::vector<Rect>> lastDirtyRegions = {};

  std::vector<Rect> renderDirect(Surface* surface, bool autoClear) const;

  std::vector<Rect> renderPartial(Surface* surface, bool autoClear,
                                  const std::vector<Rect>& dirtyRegions);

  std::vector<Rect> renderTiled(Surface* surface, bool autoClear,
                                const std::vector<Rect>& dirtyRegions);

  /**
   * Returns the coarsest tree level fallback tiles may use, following minFallbackScale().
   */
  int maxTreeLevel() const;

  /**
   * Returns how many of the pool's fallback levels minFallbackScale() leaves for the current zoom
   * scale, from the viewport's level up.
   */
  int fallbackLevelCount() const;

  void checkTileCount(Surface* renderSurface);

  std::vector<DrawTask> invalidateTiles(const std::vector<Rect>& dirtyRegions,
                                        const std::vector<Rect>& dirtyRects,
                                        const Rect& viewportRect);

  void invalidateCachedTiles(const std::vector<Rect>& dirtyRegions,
                             const std::vector<Rect>& dirtyRects, const Rect& viewportRect,
                             std::vector<DrawTask>* tileTasks);

  void invalidateBlankTiles(const std::vector<Rect>& dirtyRegions);

  void recycleCurrentTileTasks(const std::vector<DrawTask>& tileTasks);

  void recycleBlankTiles(const DrawTask& task);

  std::vector<DrawTask> collectScreenTasks(const Surface* surface,
                                           const std::vector<Rect>& dirtyRects,
                                           std::vector<DrawTask>* tileTasks,
                                           std::vector<Rect>* skippedRects);

  size_t rasterizeTreeTiles(const Surface* surface, const std::vector<std::pair<int, int>>& cells,
                            TreeLevelCoverage* coverage, std::vector<DrawTask>* tileTasks,
                            bool base = false, bool required = false);

  std::vector<std::shared_ptr<Tile>> getFreeTiles(const Surface* renderSurface, size_t tileCount);

  std::vector<std::shared_ptr<Tile>> createContinuousTiles(const Surface* renderSurface,
                                                           int requestCountX, int requestCountY);

  bool createEmptyTiles(const Surface* renderSurface);

  int nextSurfaceTileCount(Context* context) const;

  int getMaxTileCountPerAtlas(Context* context) const;

  bool drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                    RenderBudget* renderBudget, bool* borrowedCache) const;

  /**
   * Captures the backdrops the given tasks draw their background styles from. A capture serves
   * every tile of one raster scale, so the tasks must share rasterScale, which is also the scale
   * they are captured with. Returns a cache holding only the rects the layer style sources are
   * recorded against when no task has a background style.
   */
  std::unique_ptr<CrossPassCache> captureTaskBackgrounds(Surface* surface,
                                                         const std::vector<DrawTask>& tileTasks,
                                                         const std::vector<size_t>& taskIndices,
                                                         float rasterScale) const;

  struct BackgroundFootprint {
    Rect rect = Rect::MakeEmpty();
    const Layer* layer = nullptr;
    float alpha = 1.0f;
    float scale = 1.0f;
  };

  size_t footprintCountFor(const DrawTask& task,
                           const std::vector<BackgroundFootprint>& footprints) const;
  size_t footprintCountForRect(const Rect& tileRect, const Matrix& inverseViewMatrix,
                               float rasterScale,
                               const std::vector<BackgroundFootprint>& footprints) const;

  std::vector<Rect> drawTileTasks(
      const std::vector<DrawTask>& tileTasks, Surface* surface, float zoomScale, double budgetUs,
      std::chrono::steady_clock::time_point budgetStart,
      const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
      std::vector<DrawTask>* droppedTasks, bool hasBackgroundStyle,
      const std::vector<BackgroundFootprint>& footprints);

  /**
   * Collects what the screen shows from the tiles the pool holds now: the exact tile of each cell,
   * or the finest coarser level still cached. Used after the budget dropped part of the frame.
   */
  bool getScreenGridRange(const Surface* surface, float zoomScale, Rect* renderRect, int* startX,
                          int* startY, int* endX, int* endY) const;

  std::vector<DrawTask> assembleScreenTasks(const Surface* surface,
                                            std::vector<Rect>* skippedRects);

  void drawScreenTasks(std::vector<DrawTask> screenTasks, std::vector<Rect> skippedRects,
                       Surface* surface, bool autoClear) const;

  void renderDirtyRegions(Canvas* canvas, std::vector<Rect> dirtyRegions);

  Matrix getViewMatrix() const;

  void resetCaches();

  bool drawRootLayer(Surface* surface, const Rect& drawRect, const Matrix& viewMatrix,
                     bool autoClear, CrossPassCache* crossPassCache, bool storeStyleSources = false,
                     RenderBudget* renderBudget = nullptr, bool* borrowedCache = nullptr) const;

  std::vector<Rect> collectBackgroundFootprints(const Rect& worldBounds) const;

  static void collectBackgroundFootprints(const Layer* layer, const Rect& bounds, bool clipped,
                                          bool covered, std::vector<Rect>* footprints, float alpha);

  static void collectBackgroundFootprintEntries(const Layer* layer, const Rect& bounds,
                                                bool clipped, bool covered,
                                                std::vector<BackgroundFootprint>* entries,
                                                float alpha, float scale);

  std::vector<BackgroundFootprint> collectFrameFootprints(
      const std::vector<DrawTask>& tileTasks) const;

  static std::vector<Rect> narrowCullRects(const std::vector<Rect>& footprints,
                                           const std::vector<Rect>& captureRects);

  static void mergeCullRects(std::vector<Rect>* rects);

  static std::vector<Rect> buildCullRects(const std::vector<Rect>& footprints,
                                          const std::vector<Rect>& captureRects);

  std::vector<Rect> computeCaptureCullRects(const std::vector<Rect>& worldRects,
                                            const Matrix& pixelToWorld) const;

  static bool HasVisibleBackgroundStyle(const Layer* layer, const Rect& unionRect,
                                        const std::vector<Rect>& rects, float scale);

  static bool HasVisibleOwnBackgroundStyle(const Layer* layer, float alpha, float scale);

  enum class BackgroundCaptureStatus {
    Empty,
    Failed,
    Captured,
  };

  BackgroundCaptureStatus captureBackgroundsInto(Surface* surface,
                                                 const std::vector<Rect>& renderRects,
                                                 const Matrix& viewMatrix,
                                                 CrossPassCache* cache) const;

  /**
   * Captures the backdrop the background styles sample. `renderRects` are in the surface pixels of
   * `viewMatrix`, which maps the layer space to those pixels; a tile passes its own raster scale so
   * the snapshot density matches the tile it is drawn into. The layers drawn are culled to the
   * footprints those styles sample inside it. The returned cache carries the snapshots and 3D
   * fragment sequences for this raster-scale capture; consume passes at the same scale reuse both.
   */
  std::unique_ptr<CrossPassCache> captureBackgrounds(Surface* surface,
                                                     const std::vector<Rect>& renderRects,
                                                     const Matrix& viewMatrix) const;

  std::vector<Rect> makeStyleSourceRects(const std::vector<Rect>& renderRects,
                                         const Matrix& viewMatrix) const;

  void updateMousePosition();
};
}  // namespace tgfx
