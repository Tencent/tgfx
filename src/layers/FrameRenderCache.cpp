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

#include "FrameRenderCache.h"
#include "core/utils/Types.h"

namespace tgfx {

bool FrameRenderCache::IsWindowInvariant(const LayerFilter* filter) {
  if (filter == nullptr) {
    return false;
  }
  switch (Types::Get(filter)) {
    case Types::LayerFilterType::BlendFilter:
    case Types::LayerFilterType::ColorMatrixFilter:
    case Types::LayerFilterType::MonoNoiseFilter:
    case Types::LayerFilterType::DuoNoiseFilter:
    case Types::LayerFilterType::MultiNoiseFilter:
    case Types::LayerFilterType::TextureFilter:
      return true;
    default:
      return false;
  }
}

void FrameRenderCache::addTileRect(const Rect& worldRect) {
  if (worldRect.isEmpty()) {
    return;
  }
  for (const auto& rect : tileRects) {
    if (rect.contains(worldRect)) {
      return;
    }
  }
  for (auto it = tileRects.begin(); it != tileRects.end();) {
    if (worldRect.contains(*it)) {
      it = tileRects.erase(it);
    } else {
      ++it;
    }
  }
  tileRects.push_back(worldRect);
}

const FrameLayerResult* FrameRenderCache::findLayerResult(const FrameLayerKey& key) const {
  for (const auto& entry : layerResults) {
    if (entry.key.layer == key.layer && entry.key.renderFlags == key.renderFlags &&
        entry.key.colorSpace == key.colorSpace && entry.key.scale == key.scale) {
      return &entry.result;
    }
  }
  return nullptr;
}

void FrameRenderCache::setLayerResult(const FrameLayerKey& key, const FrameLayerResult& result) {
  for (auto& entry : layerResults) {
    if (entry.key.layer == key.layer && entry.key.renderFlags == key.renderFlags &&
        entry.key.colorSpace == key.colorSpace && entry.key.scale == key.scale) {
      entry.result = result;
      return;
    }
  }
  layerResults.push_back({key, result});
}

}  // namespace tgfx
