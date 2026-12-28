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

#include "SubtreeCache.h"
#include <utility>
#include "core/images/TextureImage.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ResourceCache.h"

namespace tgfx {

void SubtreeCache::addCache(int longEdge, const std::shared_ptr<TextureProxy>& textureProxy,
                            const Matrix& imageMatrix,
                            const std::shared_ptr<ColorSpace>& colorSpace) {
  if (textureProxy == nullptr) {
    return;
  }
  const auto& textureKey = textureProxy->getUniqueKey();
  if (textureKey.empty()) {
    return;
  }
  cacheEntries[longEdge] = CacheEntry{textureKey, imageMatrix, colorSpace};
}

static bool HasTexture(Context* context, const UniqueKey& key) {
  return context->proxyProvider()->findProxy(key) != nullptr ||
         context->resourceCache()->hasUniqueResource(key);
}

bool SubtreeCache::hasCache(Context* context, int longEdge) const {
  auto it = cacheEntries.find(longEdge);
  return context && it != cacheEntries.end() && HasTexture(context, it->second.textureKey);
}

int SubtreeCache::findNearest(Context* context, int longEdge) const {
  if (context == nullptr) {
    return 0;
  }
  int nearest = 0;
  for (const auto& [edge, entry] : cacheEntries) {
    // A larger size draws sharper, so it wins over any smaller one.
    bool closer = nearest == 0 || (edge >= longEdge && (nearest < longEdge || edge < nearest)) ||
                  (edge < longEdge && nearest < longEdge && edge > nearest);
    if (closer && HasTexture(context, entry.textureKey)) {
      nearest = edge;
    }
  }
  return nearest;
}

std::shared_ptr<Image> SubtreeCache::getImage(Context* context, int longEdge,
                                              Matrix* drawingMatrix) const {
  if (context == nullptr) {
    return nullptr;
  }
  auto it = cacheEntries.find(longEdge);
  if (it == cacheEntries.end()) {
    return nullptr;
  }
  auto proxy = context->proxyProvider()->findOrWrapTextureProxy(it->second.textureKey);
  auto image = TextureImage::Wrap(std::move(proxy), it->second.colorSpace);
  if (image && drawingMatrix != nullptr) {
    *drawingMatrix = it->second.imageMatrix;
  }
  return image;
}
}  // namespace tgfx
