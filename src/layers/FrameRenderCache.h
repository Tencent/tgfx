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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include "tgfx/core/Image.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class ColorSpace;
class Layer;

/**
 * Identifies a filtered layer evaluation within one raster scale of a frame.
 */
struct FrameLayerKey {
  const Layer* layer = nullptr;
  uint32_t renderFlags = 0;
  const ColorSpace* colorSpace = nullptr;
  float scale = 1.0f;
};

struct FrameLayerResult {
  std::shared_ptr<Image> image = nullptr;
  Matrix imageMatrix = {};
};

/**
 * Holds the tile rectangles and shared filtered-layer results for one raster scale of a frame.
 * Cross-pass state such as background snapshots and 3D fragment sequences belongs to
 * CrossPassCache; this cache only shares filter evaluation across tiles at one raster scale. The
 * cache lives while the frame's tile tasks are being recorded and is not retained across frames.
 * Built fragment processors own the texture proxies they sample.
 */
class FrameRenderCache {
 public:
  void addTileRect(const Rect& worldRect);

  const std::vector<Rect>& getTileRects() const {
    return tileRects;
  }

  const FrameLayerResult* findLayerResult(const FrameLayerKey& key) const;

  void setLayerResult(const FrameLayerKey& key, const FrameLayerResult& result);

 private:
  struct LayerEntry {
    FrameLayerKey key = {};
    FrameLayerResult result = {};
  };

  std::vector<Rect> tileRects = {};
  std::vector<LayerEntry> layerResults = {};
};
}  // namespace tgfx
