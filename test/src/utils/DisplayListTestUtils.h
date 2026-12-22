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

#include <algorithm>
#include <memory>
#include <vector>
#include "layers/CrossPassCache.h"
#include "layers/displaylist/ZoomScaleUtils.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/DisplayListTiledRenderer.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/layers/DisplayList.h"
#include "utils/TestUtils.h"

namespace tgfx {
TGFX_PRIVATE_ACCESS(
    inline DisplayListRenderParams TestRenderParams(const DisplayList& list) {
      DisplayListRenderParams params = {};
      params.root = list._root.get();
      params.backgroundColor = list._backgroundColor;
      params.zoomScaleInt = list._zoomScaleInt;
      params.zoomScalePrecision = list._zoomScalePrecision;
      params.contentOffset = list._contentOffset;
      params.subtreeCacheMaxSize = list._subtreeCacheMaxSize;
      return params;
    }

    inline Matrix TestViewMatrix(const DisplayList& list) {
      auto viewMatrix = Matrix::MakeScale(list.zoomScale());
      auto offset = list.contentOffset();
      viewMatrix.postTranslate(offset.x, offset.y);
      return viewMatrix;
    }

    inline std::vector<Rect>
        CollectBackgroundFootprints(const DisplayList& list, const Rect& worldBounds) {
          return BackgroundHelper::CollectFootprints(TestRenderParams(list), worldBounds);
        }

    inline std::vector<Rect>
        ComputeCaptureCullRects(const DisplayList& list, const std::vector<Rect>& worldRects,
                                const Matrix& pixelToWorld) {
          return BackgroundHelper::ComputeCaptureCullRects(TestRenderParams(list), worldRects,
                                                           pixelToWorld);
        }

    inline std::unique_ptr<CrossPassCache>
        CaptureBackgrounds(const DisplayList& list, Surface* surface,
                           const std::vector<Rect>& renderRects, const Matrix& viewMatrix) {
          return BackgroundHelper::Capture(TestRenderParams(list), surface, renderRects,
                                           viewMatrix);
        }

    inline BackgroundCaptureResult CaptureBackgroundsInto(const DisplayList& list, Surface* surface,
                                                          const std::vector<Rect>& renderRects,
                                                          const Matrix& viewMatrix,
                                                          CrossPassCache* cache) {
      return BackgroundHelper::CaptureInto(TestRenderParams(list), surface, renderRects, viewMatrix,
                                           cache);
    }

    inline bool DrawRootLayer(const DisplayList& list, Surface* surface, const Rect& drawRect,
                              const Matrix& viewMatrix, bool autoClear,
                              CrossPassCache* crossPassCache, bool storeStyleSources = false,
                              RenderBudget* renderBudget = nullptr, bool* borrowedCache = nullptr) {
      DrawRootLayerOptions options = {};
      options.autoClear = autoClear;
      options.crossPassCache = crossPassCache;
      options.storeStyleSources = storeStyleSources;
      options.renderBudget = renderBudget;
      options.borrowedCache = borrowedCache;
      return list.renderer != nullptr &&
             list.renderer->drawRootLayer(TestRenderParams(list), surface, drawRect, viewMatrix,
                                          options);
    }

    inline int MaxTreeLevel(const DisplayList& list) {
      return ComputeMaxTreeLevel(list.tileOptions->minFallbackScaleInt, list._zoomScalePrecision);
    }

    inline int FallbackLevelCount(const DisplayList& list) {
      auto baseLevel = GetTileLevel(ToZoomScaleFloat(list._zoomScaleInt, list._zoomScalePrecision));
      auto maxLevel = MaxTreeLevel(list);
      int tiledTreeLevelCount = 0;
      if (list.renderer != nullptr && list.renderer->renderMode() == RenderMode::Tiled) {
        tiledTreeLevelCount =
            static_cast<const DisplayListTiledRenderer*>(list.renderer.get())->treeLevelCount();
      }
      if (maxLevel >= baseLevel + tiledTreeLevelCount) {
        return tiledTreeLevelCount;
      }
      return std::max(maxLevel - baseLevel + 1, 0);
    })
}  // namespace tgfx
