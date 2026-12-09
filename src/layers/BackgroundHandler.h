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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
#include "layers/BackgroundSnapshotMap.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

class BackgroundCapturer;
class BackgroundSource;
class Canvas;
class DrawArgs;
class Image;
class Layer;
class LayerStyle;
class Surface;
struct LayerStyleSource;

/**
 * Whether a background style drawn through a surface-backed offscreen reads its backdrop from the
 * surfaces it draws through instead of the capture pass. The capture pass composes the parent
 * backdrop with the offscreen's own pixels through its sub background source, so the tile path
 * composes the same levels from the innermost offscreen out to the tile.
 */
static constexpr bool TILE_BACKDROP_OFFSCREEN_SCOPE = true;

/**
 * Strategy for rendering Background-sourced LayerStyles.
 *   - BackgroundCapturer: samples the bg surface into a snapshot map during the capture pass.
 *   - BackgroundConsumer: blits matched snapshots back during the consume pass.
 *   - NoOp: skips Background-sourced styles (intermediate artifacts, 3D subtrees).
 * The active handler lives on DrawArgs::backgroundHandler.
 */
class BackgroundHandler {
 public:
  virtual ~BackgroundHandler() = default;

  static BackgroundHandler* NoOp();

  // Dispatches a background-sourced style through args.backgroundHandler, or NoOp if null.
  static void DispatchOrSkip(const DrawArgs& args, Canvas* canvas, Layer* layer, float alpha,
                             LayerStyle* style, const LayerStyleSource* source);

  virtual void drawBackgroundStyle(const DrawArgs& args, Canvas* canvas, Layer* layer, float alpha,
                                   LayerStyle* style, const LayerStyleSource* source) = 0;

  // Returns this handler as a BackgroundCapturer pointer, or nullptr if it is not one.
  // Replaces isCapturer() + static_cast with a single type-safe query that the compiler enforces.
  virtual BackgroundCapturer* asCapturer() {
    return nullptr;
  }

  /**
   * A background blur whose radius, measured in the pixels of the tile it is drawn into, is at or
   * below this value moves an edge by about 10/255 at most (the neighbour weight of a gaussian with
   * sigma 0.4 is 0.044), so drawing it costs a pass and a texture for a change that is hard to see
   * at a normal zoom.
   */
  static constexpr float NegligibleBlurRadius = 0.4f;

  /**
   * Whether background blurs no larger than NegligibleBlurRadius are skipped. Enabled by default;
   * the tests switch it off to compare the picture and the cost with and without the skip.
   */
  static bool IsSkippingNegligibleBlur();

  /**
   * Sets whether background blurs no larger than NegligibleBlurRadius are skipped.
   */
  static void SetSkippingNegligibleBlur(bool enabled);

  /**
   * Returns true if drawing the style at the given density barely changes the picture, so the
   * capture pass, the consume pass and the style source creation can all leave it out. The density
   * must be the one the consumer draws with, which the capturer derives with
   * consumerContentScale(). Every caller has to use this one function, because a style that is
   * captured but not consumed (or the other way round) unbalances the snapshot queue.
   */
  static bool IsNegligibleBackgroundStyle(const LayerStyle* style, float densityScale);

  /**
   * Converts the content scale seen by this handler into the one the consumer draws with. They
   * differ only when the capture surface was down-sampled.
   */
  virtual float consumerContentScale(float contentScale) const {
    return contentScale;
  }

  // Returns true when descendants of `layer` should render onto a real Surface so a sub
  // background source can sample them back. Capturer returns true only when `layer` actually has
  // descendant background-sourced styles AND a GPU context is available; Consumer returns the same
  // when it draws a tile that reads its own pixels, so it can read that surface back instead of
  // going through a capture; NoOp always returns false.
  virtual bool needsSurface(Layer* /*layer*/) const {
    return false;
  }

  // Builds a sub-handler bound to a Surface-backed sub bg source. `localToWorld` maps the
  // layer's local space to root device; `localToSurface` maps it to the sub surface's pixels.
  // Returns nullptr when the parent handler does not need rebinding for this offscreen subtree
  // (e.g. Consumer, which is canvas-matrix independent), letting the caller keep the parent.
  virtual std::unique_ptr<BackgroundHandler> createSubHandler(
      Surface* /*surface*/, const DrawArgs& /*parentArgs*/, const Rect& /*localBounds*/,
      const Matrix& /*localToWorld*/, const Matrix& /*localToSurface*/) const {
    return nullptr;
  }

  /**
   * Pushes the surface the following draws render into, so a tile-backed consumer composes its
   * backdrop from that surface plus the surfaces around it. `localToSurface` maps the owning
   * layer's local space to the new surface, and `parentFromLocal` maps it to the surface the
   * parent level draws into. A nullptr surface marks a recording whose pixels cannot be read back.
   */
  virtual void pushBackdropSurface(Surface* /*surface*/, const Matrix& /*localToSurface*/,
                                   const Matrix& /*parentFromLocal*/) {
  }

  /**
   * Undoes the matching pushBackdropSurface().
   */
  virtual void popBackdropSurface() {
  }

  // Returns the narrowed renderRects this sub-handler should use, or nullptr when the caller
  // should keep the parent's renderRects. Only meaningful on handlers produced by
  // createSubHandler; the base class default returns nullptr.
  virtual const std::vector<Rect>* renderRects() const {
    return nullptr;
  }

  // Returns the rects the layer style sources are recorded against during this pass, or nullptr
  // when they follow renderRects. Only a capture pass narrows its draw, but the sources it caches
  // are reused outside those rects, so it records them against the whole captured area instead.
  // Belongs to the pass rather than to DrawArgs so that a recording which deliberately clears
  // renderRects to stay complete cannot inherit it by accident. Base class returns nullptr.
  virtual const std::vector<Rect>* styleSourceRects() const {
    return nullptr;
  }

  // Returns the index of the last child in parent's children list that should be traversed
  // during the capture pass, or -1 if no children need traversal. BackgroundCapturer overrides
  // this to skip children after the last one with background styles.
  virtual int lastCaptureChildIndex(const Layer* /*parent*/) const;

  // Returns a previously cached LayerStyleSource for the given layer, or nullptr if none. Capture
  // and consume passes walk the same tree, so the source built in capture is reused in consume —
  // avoiding redundant content/contour source recordings. Default implementation returns nullptr so
  // NoOp handlers don't engage caching.
  virtual const LayerStyleSource* getCachedLayerStyleSource(Layer* /*layer*/) const {
    return nullptr;
  }

  // Whether this handler will cache a LayerStyleSource for `layer`. Used by Layer::drawDirectly
  // to decide if `cacheLayerStyleSource` should be called.
  virtual bool canCacheLayerStyleSource(Layer* /*layer*/) const {
    return false;
  }

  // Takes ownership of `source` and caches it under `layer`, returning the raw pointer to the
  // cached entry. Precondition: canCacheLayerStyleSource(layer) returned true.
  virtual const LayerStyleSource* cacheLayerStyleSource(
      Layer* /*layer*/, std::unique_ptr<LayerStyleSource> /*source*/) {
    return nullptr;
  }

  // During the capture pass, a subtree that sits before a later bg-style sibling must draw all
  // descendants so their content appears on the bg source surface. drawChildren wraps each such
  // child draw in begin/endForceDrawChildren. Non-capturing handlers default to no-ops, so
  // callers can invoke these unconditionally.
  virtual void beginForceDrawChildren() {
  }
  virtual void endForceDrawChildren() {
  }
};

class BackgroundCapturer : public BackgroundHandler {
 public:
  BackgroundCapturer(BackgroundSnapshotMap* snapshots, std::shared_ptr<BackgroundSource> source,
                     const std::vector<Rect>* styleSourceRects)
      : snapshots(snapshots), bgSource(std::move(source)), _styleSourceRects(styleSourceRects) {
  }

  void drawBackgroundStyle(const DrawArgs& args, Canvas* canvas, Layer* layer, float alpha,
                           LayerStyle* style, const LayerStyleSource* source) override;

  float consumerContentScale(float contentScale) const override;

  BackgroundCapturer* asCapturer() override {
    return this;
  }

  bool needsSurface(Layer* layer) const override;

  std::unique_ptr<BackgroundHandler> createSubHandler(Surface* surface, const DrawArgs& parentArgs,
                                                      const Rect& localBounds,
                                                      const Matrix& localToWorld,
                                                      const Matrix& localToSurface) const override;

  const std::vector<Rect>* renderRects() const override {
    return _renderRects.empty() ? nullptr : &_renderRects;
  }

  const std::vector<Rect>* styleSourceRects() const override {
    return _styleSourceRects;
  }

  int lastCaptureChildIndex(const Layer* parent) const override;

  const LayerStyleSource* getCachedLayerStyleSource(Layer* layer) const override;

  bool canCacheLayerStyleSource(Layer* layer) const override;

  const LayerStyleSource* cacheLayerStyleSource(Layer* layer,
                                                std::unique_ptr<LayerStyleSource> source) override;

  void beginForceDrawChildren() override {
    ++_forcedCaptureDepth;
  }
  void endForceDrawChildren() override {
    --_forcedCaptureDepth;
  }

  // Runs a capture pass: replays captureRoot onto bgSource's canvas, populating snapshots. The
  // replay walks the tree exactly once with renderRects set to the rects the capture actually
  // samples, so drawChildren culls each child whose renderBounds are empty or do not intersect any
  // of them. A captureRoot outside a display list has no render bounds, so its replay is not
  // culled.
  // styleSourceRects covers the whole captured area: the layer style sources it caches are reused
  // outside those cull rects, so they are recorded against this wider set instead.
  // alpha is the draw alpha of the consume pass: both sides push and read the same snapshots only
  // when a style is visible at the same alpha, so the replay must see the same value.
  static void Run(Layer* captureRoot, const DrawArgs& baseArgs,
                  std::shared_ptr<BackgroundSource> bgSource, BackgroundSnapshotMap* snapshots,
                  const std::vector<Rect>& renderRects, const std::vector<Rect>& styleSourceRects,
                  float alpha);

  // Exposes the snapshot map this capturer writes into, so per-fragment Sub3DCapturers spawned
  // by 3D subtrees can append their composed-backdrop entries to the same map under the same
  // (Layer, LayerStyle) keys that the consume pass will read back.
  BackgroundSnapshotMap* snapshotMap() const {
    return snapshots;
  }

  // Records the matrix that maps layer-local coordinates into the capture canvas space: world
  // space on the main surface, or the downsampled background-source pixel space during capture.
  // The offscreen content path records the layer into a canvas whose matrix starts at the
  // layer-local origin, so drawBackgroundStyle() cannot recover the layer's world placement
  // from canvas->getMatrix() there and uses this matrix instead. Set by the offscreen content
  // path right before the layer subtree is recorded.
  void setCaptureWorldMatrix(std::optional<Matrix> worldMatrix) {
    _captureWorldMatrix = std::move(worldMatrix);
  }

  const std::optional<Matrix>& captureWorldMatrix() const {
    return _captureWorldMatrix;
  }

 private:
  bool isForcedCapture() const {
    return _forcedCaptureDepth > 0;
  }

  std::unique_ptr<BackgroundCapturer> buildSubCapturer(
      const DrawArgs& parentArgs, std::shared_ptr<BackgroundSource> subSource) const;

  BackgroundSnapshotMap* snapshots = nullptr;
  std::shared_ptr<BackgroundSource> bgSource = nullptr;
  std::vector<Rect> _renderRects;
  const std::vector<Rect>* _styleSourceRects = nullptr;
  int _forcedCaptureDepth = 0;
  std::optional<Matrix> _captureWorldMatrix = std::nullopt;
};

class BackgroundConsumer : public BackgroundHandler {
 public:
  // A null snapshots pointer means the capture pass was skipped (picture-canvas path, no GPU
  // context). In that case the consumer synthesizes backdrops on the fly via
  // Layer::synthesizeBackgroundImage. When snapshots is non-null (surface path) the map is
  // authoritative — a miss there indicates a capture-side coverage bug, so we silently skip
  // rather than masking it with synthesis.
  // shareStyleOutput: the display list enables this only when the background color is fully
  // opaque (which is what makes SrcOver compositing of the cached output match the style's own
  // Src draw), the frame renders through multiple passes, and those passes cover compact render
  // rects, since that is when caching pays for its rasterization.
  BackgroundConsumer(BackgroundSnapshotMap* snapshots, bool shareStyleOutput)
      : snapshots(snapshots), shareStyleOutput(shareStyleOutput) {
  }

  // The surface the style reads its backdrop from, so a style can take the pixels already drawn
  // there instead of a captured snapshot. It is the tile at the root and the innermost
  // surface-backed offscreen inside a subtree; the scopes around it supply the pixels outside it.
  struct TileBackdrop {
    Surface* surface = nullptr;
  };

  void setTileBackdrop(const TileBackdrop& backdrop) {
    tileBackdrop = backdrop;
  }

  bool needsSurface(Layer* layer) const override;

  void pushBackdropSurface(Surface* surface, const Matrix& localToSurface,
                           const Matrix& parentFromLocal) override;

  void popBackdropSurface() override;

  /**
   * Why a background style cannot read its backdrop from the tile it is drawn into.
   */
  enum class TileBackdropFit {
    /** Every pixel the style samples lies in the tile and carries no earlier background output. */
    Readable,
    /** The style samples content outside the tile, which only a captured backdrop holds. */
    Outside,
    /** The style samples the output of a background style drawn earlier in the tile, which a
     * captured backdrop does not contain. */
    Overlap,
  };

  /**
   * Returns why layer cannot read its backdrop from the tile. Every pixel the style samples,
   * widened by the blur range, must lie inside the tile, and none of them may carry the output of a
   * background style drawn earlier in the tile. drawnBounds holds the bounds of those earlier
   * styles in global coordinates, in draw order.
   */
  static TileBackdropFit TileBackdropFitFor(const Layer* layer, const Rect& globalRect,
                                            const std::vector<Rect>& drawnBounds,
                                            float* overshoot = nullptr);

  /**
   * Returns true when layer can read its backdrop from the tile, i.e. TileBackdropFitFor() reports
   * TileBackdropFit::Readable.
   */
  static bool CanReadTileBackdrop(const Layer* layer, const Rect& globalRect,
                                  const std::vector<Rect>& drawnBounds);

  void drawBackgroundStyle(const DrawArgs& args, Canvas* canvas, Layer* layer, float alpha,
                           LayerStyle* style, const LayerStyleSource* source) override;

  const LayerStyleSource* getCachedLayerStyleSource(Layer* layer) const override;

 private:
  // One surface-backed offscreen on the path, kept so a style can compose the pixels outside its
  // own surface from the levels around it. The drawn bounds belong to the surface, so a style
  // drawn into an offscreen must not count as an overlap for the outer surface.
  struct BackdropScope {
    Surface* surface = nullptr;
    Matrix localToSurface = Matrix::I();
    Matrix parentFromLocal = Matrix::I();
    std::vector<Rect> drawnBounds = {};
  };

  // Copies the pixels the style samples into a detached image laid out like a captured snapshot:
  // the layer's content rect in style space.
  std::shared_ptr<Image> makeTileBackdrop(const DrawArgs& args, Canvas* canvas,
                                          const Rect& contentBounds, float contentScale,
                                          Point* offset) const;

  BackgroundSnapshotMap* snapshots = nullptr;
  bool shareStyleOutput = false;
  std::optional<TileBackdrop> tileBackdrop = std::nullopt;
  // One entry per surface-backed offscreen currently being drawn through.
  std::vector<BackdropScope> backdropScopes = {};
  // Bounds of the background styles drawn so far into the current surface, in global coordinates.
  std::vector<Rect> drawnBackdropBounds = {};
  // Per-consumer read cursors: each (Layer, LayerStyle) entry list is consumed in dispatch order
  // through this map, so a shared snapshot map can be consumed by multiple consumers (e.g. one
  // per tile in tiled rendering) without cursors interfering.
  std::unordered_map<BackgroundSnapshotKey, std::size_t, BackgroundSnapshotKeyHash> readCursors;
};

}  // namespace tgfx
