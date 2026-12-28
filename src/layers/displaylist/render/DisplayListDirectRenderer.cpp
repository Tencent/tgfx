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

#include "layers/displaylist/render/DisplayListDirectRenderer.h"
#include "layers/CrossPassCache.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
std::vector<Rect> DisplayListDirectRenderer::RenderDirect(
    const DisplayListRenderParams& renderParams, Surface* surface, bool autoClear) {
  DisplayListDirectRenderer renderer;
  return renderer.render(renderParams, surface, autoClear, {});
}

std::vector<Rect> DisplayListDirectRenderer::onRender(Surface* surface, bool autoClear,
                                                      const std::vector<Rect>&) {
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  std::unique_ptr<CrossPassCache> crossPassCache = nullptr;
  if (hasBackgroundStyle()) {
    crossPassCache =
        BackgroundHelper::Capture(renderParams(), surface, {surfaceRect}, getViewMatrix());
  }
  DrawRootLayerOptions options = {};
  options.autoClear = autoClear;
  options.crossPassCache = crossPassCache.get();
  drawRootLayer(surface, surfaceRect, getViewMatrix(), options);
  // Returning an empty list avoids a perpetual hasContentChanged() when dirty-region display is on;
  // the whole surface is redrawn every frame anyway.
  return {};
}
}  // namespace tgfx
