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

#include "layers/displaylist/render/DisplayListRenderer.h"

namespace tgfx {
class DisplayListPartialRenderer : public DisplayListRenderer {
 public:
  RenderMode renderMode() const override {
    return RenderMode::Partial;
  }

  DisplayListPartialRenderer() = default;

 private:
  std::vector<Rect> onRender(Surface* surface, bool autoClear,
                             const std::vector<Rect>& dirtyRegions) override;

  void resetCaches();

  std::shared_ptr<Surface> cachedSurface = nullptr;
  int64_t lastZoomScaleInt = 1000;
  Point lastContentOffset = {};
  int lastZoomScalePrecision = 1000;
  Color lastBackgroundColor = Color::Transparent();
};
}  // namespace tgfx
