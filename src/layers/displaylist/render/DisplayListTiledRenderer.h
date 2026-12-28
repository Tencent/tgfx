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

#include <vector>
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/tile/TileDrawExecutor.h"
#include "layers/displaylist/render/tile/TileStorage.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class DrawTask;
struct TileRange;

class DisplayListTiledRenderer : public DisplayListRenderer {
 public:
  RenderMode renderMode() const override {
    return RenderMode::Tiled;
  }

  explicit DisplayListTiledRenderer(const TileRenderOptions* options);

  bool hasPendingWork() const override;

  bool hasCachedContent() const {
    return storage.hasCachedContent();
  }

  int treeLevelCount() const {
    return storage.treeLevelCount();
  }

  int maxTreeLevel() const;

  int fallbackLevelCount() const;

 private:
  std::vector<Rect> onRender(Surface* surface, bool autoClear,
                             const std::vector<Rect>& dirtyRegions) override;

  void handleOptionChanges();

  void resetCaches();

  void updateMousePosition();

  TileStorage storage;
  TileDrawExecutor drawExecutor;
  bool needsMoreFrames = false;
  Color lastBackgroundColor = Color::Transparent();
  int lastTileSize = 256;
  TileUpdateMode lastTileUpdateMode = TileUpdateMode::Immediate;
  int lastMaxTileCount = 0;
};
}  // namespace tgfx
