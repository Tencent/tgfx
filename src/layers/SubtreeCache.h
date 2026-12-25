/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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
#include <unordered_map>
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/layers/Layer.h"

namespace tgfx {
class ColorSpace;
class Context;
class Image;

class SubtreeCache {
 public:
  explicit SubtreeCache(int maxSize, Layer::StaticLevel level = Layer::StaticLevel::Filtered)
      : _maxSize(maxSize), _level(level) {
  }

  int maxSize() const {
    return _maxSize;
  }

  Layer::StaticLevel level() const {
    return _level;
  }

  // Whether the cached content draws a foreground after the styles, set when the cache is built
  // at the Content level.
  bool hasForeground = false;

  // Stable until the cached stage changes. Outer effects can change getBounds() every frame.
  Rect bounds = {};

  void addCache(int longEdge, UniqueKey textureKey, const Matrix& imageMatrix,
                const std::shared_ptr<ColorSpace>& colorSpace);

  bool hasCache(Context* context, int longEdge) const;

  /**
   * Returns the long edge of the best cached size for longEdge: the smallest cached size not below
   * longEdge, or the largest cached size below it when none is, or 0 if no size is cached.
   */
  int findNearest(Context* context, int longEdge) const;

  std::shared_ptr<Image> getImage(Context* context, int longEdge, Matrix* drawingMatrix) const;

 private:
  struct CacheEntry {
    UniqueKey textureKey = {};
    Matrix imageMatrix = {};
    std::shared_ptr<ColorSpace> colorSpace = nullptr;
  };
  int _maxSize = 0;
  Layer::StaticLevel _level = Layer::StaticLevel::Filtered;
  std::unordered_map<int, CacheEntry> cacheEntries = {};
};
}  // namespace tgfx
