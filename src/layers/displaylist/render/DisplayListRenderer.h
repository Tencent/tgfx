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

#include <cstdint>
#include <vector>
#include "tgfx/core/Color.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/layers/DisplayListTypes.h"

namespace tgfx {
class RootLayer;
class Surface;
struct CrossPassCache;
struct RenderBudget;

/**
 * The shared configuration a DisplayListRenderer reads during a frame.
 */
struct DisplayListRenderParams {
  RootLayer* root = nullptr;
  Color backgroundColor = Color::Transparent();
  int64_t zoomScaleInt = 1000;
  int zoomScalePrecision = 1000;
  Point contentOffset = {};
  int subtreeCacheMaxSize = 0;
};

struct DrawRootLayerOptions {
  bool autoClear = true;
  CrossPassCache* crossPassCache = nullptr;
  bool storeStyleSources = false;
  RenderBudget* renderBudget = nullptr;
  bool* borrowedCache = nullptr;
};

/**
 * Base class for the render strategies DisplayList uses for each RenderMode.
 */
class DisplayListRenderer {
 public:
  virtual ~DisplayListRenderer() = default;

  virtual RenderMode renderMode() const = 0;

  /**
   * Renders one frame and returns the dirty rectangles it redrew, in surface pixels. A renderer
   * that redraws the whole surface may return an empty list.
   */
  std::vector<Rect> render(const DisplayListRenderParams& renderParams, Surface* surface,
                           bool autoClear, const std::vector<Rect>& dirtyRegions) {
    params = renderParams;
    return onRender(surface, autoClear, dirtyRegions);
  }

  virtual bool hasPendingWork() const {
    return false;
  }

 protected:
  int64_t lastZoomScaleInt = 1000;

  // The precision lastZoomScaleInt is quantized at.
  int lastZoomScalePrecision = 1000;

  Point lastContentOffset = {};

  Point mousePosition = {};

  const DisplayListRenderParams& renderParams() const {
    return params;
  }

  Matrix getViewMatrix() const;

  float currentZoomScale() const;

  bool hasBackgroundStyle() const;

  const Rect& rootRenderBounds() const;

  bool drawRootLayer(Surface* surface, const Rect& drawRect, const Matrix& viewMatrix,
                     const DrawRootLayerOptions& options) const;

  virtual std::vector<Rect> onRender(Surface* surface, bool autoClear,
                                     const std::vector<Rect>& dirtyRegions) = 0;

 private:
  friend class DisplayList;
  friend class TileDrawExecutor;

  void inheritViewportState(const DisplayListRenderer& previous) {
    lastZoomScaleInt = previous.lastZoomScaleInt;
    lastZoomScalePrecision = previous.lastZoomScalePrecision;
    lastContentOffset = previous.lastContentOffset;
    mousePosition = previous.mousePosition;
  }

  bool drawRootLayer(const DisplayListRenderParams& renderParams, Surface* surface,
                     const Rect& drawRect, const Matrix& viewMatrix,
                     const DrawRootLayerOptions& options) const;

  DisplayListRenderParams params = {};
};
}  // namespace tgfx
