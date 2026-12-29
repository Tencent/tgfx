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
class TextureProxy;

class SubtreeCache {
 public:
  SubtreeCache(int maxSize, Layer::StaticLevel level, const Rect& bounds)
      : _maxSize(maxSize), _level(level), _bounds(bounds) {
  }

  int maxSize() const {
    return _maxSize;
  }

  Layer::StaticLevel level() const {
    return _level;
  }

  // Outer effects can change the layer bounds while the cached stage stays static.
  const Rect& bounds() const {
    return _bounds;
  }

  void addCache(int longEdge, const std::shared_ptr<TextureProxy>& textureProxy,
                const Matrix& imageMatrix, const std::shared_ptr<ColorSpace>& colorSpace);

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
  const int _maxSize;
  const Layer::StaticLevel _level;
  const Rect _bounds;
  std::unordered_map<int, CacheEntry> cacheEntries = {};
};
}  // namespace tgfx
