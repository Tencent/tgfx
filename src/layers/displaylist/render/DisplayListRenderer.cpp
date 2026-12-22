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

#include "layers/displaylist/render/DisplayListRenderer.h"
#include "gpu/DrawingManager.h"
#include "layers/BackgroundHandler.h"
#include "layers/BackgroundSnapshotMap.h"
#include "layers/CrossPassCache.h"
#include "layers/DrawArgs.h"
#include "layers/RootLayer.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/ZoomScaleUtils.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
Matrix DisplayListRenderer::getViewMatrix() const {
  auto& params = renderParams();
  auto viewMatrix = Matrix::MakeScale(currentZoomScale());
  viewMatrix.postTranslate(params.contentOffset.x, params.contentOffset.y);
  return viewMatrix;
}

float DisplayListRenderer::currentZoomScale() const {
  auto& params = renderParams();
  return ToZoomScaleFloat(params.zoomScaleInt, params.zoomScalePrecision);
}

bool DisplayListRenderer::hasBackgroundStyle() const {
  return renderParams().root->hasBackgroundStyle(1.0f);
}

const Rect& DisplayListRenderer::rootRenderBounds() const {
  return renderParams().root->renderBounds;
}

bool DisplayListRenderer::drawRootLayer(const DisplayListRenderParams& renderParams,
                                        Surface* surface, const Rect& drawRect,
                                        const Matrix& viewMatrix, bool autoClear,
                                        CrossPassCache* crossPassCache, bool storeStyleSources,
                                        RenderBudget* renderBudget, bool* borrowedCache) const {
  DEBUG_ASSERT(surface != nullptr);
  auto canvas = surface->getCanvas();
  auto gpuContext = surface->getContext();
  AutoCanvasRestore autoRestore(canvas);
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  bool fullScreen = drawRect == surfaceRect;
  if (!fullScreen) {
    canvas->clipRect(drawRect, false);
  }
  if (autoClear) {
    canvas->clear();
  }
  canvas->setMatrix(viewMatrix);
  DrawArgs args(gpuContext);
  DEBUG_ASSERT(viewMatrix.invertible());
  Matrix inverse = Matrix::I();
  viewMatrix.invert(&inverse);
  auto renderRect = MapZoomRectToWorld(drawRect, inverse);
  std::vector<Rect> renderRectsVec = {renderRect};
  args.renderRects = &renderRectsVec;
  args.dstColorSpace = surface->colorSpace();
  args.subtreeCacheMaxSize = renderParams.subtreeCacheMaxSize;
  args.renderBudget = renderBudget;
  args.borrowedCache = borrowedCache;
  // Draw background color before the layer tree. This ensures backgroundColor is only rendered
  // through the DisplayList::render() path, not when calling Layer::draw() directly.
  canvas->drawColor(renderParams.backgroundColor, BlendMode::SrcOver);
  // Consume pass: replay snapshots produced by the capture pass. When there is no capture for
  // this scale, snapshots is null and we fall back to NoOp, which makes background-sourced styles
  // silently no-op — matching the contour / 3D subtree semantics.
  // SrcOver compositing of the shared style output matches the style's own Src draw only over
  // an opaque backdrop, and caching only pays off when the frame renders through multiple
  // passes, so sharing is gated on both.
  auto* capture = crossPassCache != nullptr
                      ? crossPassCache->captureForScale(viewMatrix.getMaxScale())
                      : nullptr;
  BackgroundSnapshotMap* snapshots = nullptr;
  if (capture != nullptr) {
    snapshots = capture->snapshots.get();
    args.fragmentSequences = &capture->fragmentSequences;
  }
  // A cache can exist for another raster scale while this scale has no capture. Treat that case as
  // a surface path with no snapshots so styles are skipped rather than synthesized.
  BackgroundConsumer consumer(snapshots, snapshots != nullptr &&
                                             renderParams.backgroundColor.isOpaque() &&
                                             snapshots->multiPass && snapshots->styleShareCompact);
  consumer.setPassScale(viewMatrix.getMaxScale());
  if (storeStyleSources) {
    consumer.setStoreStyleSources(true);
  }
  args.backgroundHandler = snapshots != nullptr ? &consumer : BackgroundHandler::NoOp();
  // The clear and the background color above must not count as content.
  auto drawingManager = gpuContext->drawingManager();
  auto drawMark = drawingManager->drawMark();
  renderParams.root->drawLayer(args, surface->getCanvas(), 1.0f, BlendMode::SrcOver);
  return drawingManager->hasDrawnSince(drawMark);
}

bool DisplayListRenderer::drawRootLayer(Surface* surface, const Rect& drawRect,
                                        const Matrix& viewMatrix, bool autoClear,
                                        CrossPassCache* crossPassCache, bool storeStyleSources,
                                        RenderBudget* renderBudget, bool* borrowedCache) const {
  return drawRootLayer(renderParams(), surface, drawRect, viewMatrix, autoClear, crossPassCache,
                       storeStyleSources, renderBudget, borrowedCache);
}
}  // namespace tgfx
