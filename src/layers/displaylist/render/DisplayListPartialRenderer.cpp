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

#include "layers/displaylist/render/DisplayListPartialRenderer.h"
#include <vector>
#include "core/utils/Log.h"
#include "layers/CrossPassCache.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListDirectRenderer.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
void DisplayListPartialRenderer::resetCaches() {
  cachedSurface = nullptr;
}

std::vector<Rect> DisplayListPartialRenderer::onRender(Surface* surface, bool autoClear,
                                                       const std::vector<Rect>& dirtyRegions) {
  const auto& context = renderParams();
  if (context.zoomScalePrecisionChanged || context.zoomScalePrecision != lastZoomScalePrecision ||
      context.backgroundColor != lastBackgroundColor) {
    resetCaches();
  }
  lastZoomScalePrecision = context.zoomScalePrecision;
  lastBackgroundColor = context.backgroundColor;
  auto gpuContext = surface->getContext();
  auto width = surface->width();
  auto height = surface->height();
  auto renderFlags = surface->renderFlags();
  auto colorSpace = surface->colorSpace();
  // renderFlags only changes cache generation and async execution, not the pixels, but the cached
  // surface must still be created with the target's flags to honor those caller constraints.
  auto matches = cachedSurface != nullptr && cachedSurface->getContext() == gpuContext &&
                 cachedSurface->width() == width && cachedSurface->height() == height &&
                 cachedSurface->renderFlags() == renderFlags &&
                 ColorSpace::Equals(cachedSurface->colorSpace().get(), colorSpace.get());
  auto cacheChanged = !matches;
  if (!matches) {
    cachedSurface = Surface::Make(gpuContext, width, height, ColorType::RGBA_8888, 1, false,
                                  renderFlags, colorSpace);
  }
  auto partialCache = cachedSurface;
  if (partialCache == nullptr) {
    LOGE("DisplayListPartialRenderer::onRender: Failed to create partial cache surface.");
    return DisplayListDirectRenderer::RenderDirect(context, surface, autoClear);
  }
  auto viewMatrix = getViewMatrix();
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  std::vector<Rect> renderRects = {};
  if (cacheChanged || lastZoomScaleInt != context.zoomScaleInt ||
      lastContentOffset != context.contentOffset) {
    renderRects = {surfaceRect};
    lastZoomScaleInt = context.zoomScaleInt;
    lastContentOffset = context.contentOffset;
  } else {
    renderRects = MapDirtyRegions(dirtyRegions, viewMatrix, true, &surfaceRect);
  }
  // Pass the full rect list so each replay is scoped to a single rect; otherwise Layers in the
  // gaps between scattered dirty regions get skipped.
  std::unique_ptr<CrossPassCache> crossPassCache = nullptr;
  if (hasBackgroundStyle()) {
    crossPassCache = BackgroundHelper::Capture(context, surface, renderRects, viewMatrix);
  }
  auto canvas = surface->getCanvas();
  for (auto& drawRect : renderRects) {
    drawRootLayer(partialCache.get(), drawRect, viewMatrix, true, crossPassCache.get(), false,
                  nullptr, nullptr);
  }
  AutoCanvasRestore restore(canvas);
  canvas->resetMatrix();
  Paint paint = {};
  paint.setAntiAlias(false);
  if (autoClear) {
    paint.setBlendMode(BlendMode::Src);
  }
  static SamplingOptions sampling(FilterMode::Nearest);
  canvas->drawImage(partialCache->makeImageSnapshot(), sampling, &paint);
  return renderRects;
}
}  // namespace tgfx
