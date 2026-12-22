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

#include <cstdint>
#include <memory>
#include <vector>
#include "layers/TilePool.h"
#include "layers/displaylist/render/tile/TileRenderOptions.h"
#include "tgfx/layers/DisplayListTypes.h"

namespace tgfx {
class BlankTileSet;
class Context;
class Surface;

class TileStorage {
 public:
  explicit TileStorage(const TileRenderOptions* options);
  ~TileStorage();

  void clear();

  bool hasCachedContent() const;

  bool matchesTarget(const Surface* target) const;

  void resetCapacity() {
    totalTileCount = 0;
  }

  int treeLevelCount() const {
    return treeLevels;
  }

  void updateCapacity(const Surface* renderSurface);

  bool recycle(const TileKey& key);

  std::vector<std::shared_ptr<Tile>> getFreeTiles(const Surface* renderSurface, size_t tileCount);

  std::vector<std::shared_ptr<Tile>> createViewportTiles(const Surface* renderSurface, int startX,
                                                         int startY, int endX, int endY,
                                                         bool useFallback);

  Surface* atlas(size_t index) const;

  const std::vector<std::shared_ptr<Surface>>& atlases() const {
    return atlasSurfaces;
  }

  const TileRenderOptions* options() const {
    return renderOptions;
  }

  TilePool* pool() const {
    return tilePool.get();
  }

  BlankTileSet* blankTileSet() const {
    return blankTiles.get();
  }

  std::vector<std::shared_ptr<Tile>>& emptyTileList() {
    return emptyTiles;
  }

  const std::vector<std::shared_ptr<Tile>>& emptyTileList() const {
    return emptyTiles;
  }

  int tileCapacity() const {
    return totalTileCount;
  }

 private:
  std::unique_ptr<TilePool> tilePool = nullptr;
  std::unique_ptr<BlankTileSet> blankTiles = nullptr;
  std::vector<std::shared_ptr<Tile>> emptyTiles = {};
  int totalTileCount = 0;
  int createAtlas(const Surface* target, int width, int height);

  int createAtlasTiles(const Surface* renderSurface, int countX, int countY, int requestCountX,
                       int requestCountY, std::vector<std::shared_ptr<Tile>>* renderTiles);

  std::vector<std::shared_ptr<Tile>> createContinuousTiles(const Surface* renderSurface,
                                                           int requestCountX, int requestCountY);

  bool createEmptyTiles(const Surface* renderSurface);

  int nextSurfaceTileCount(Context* context) const;

  int maxTileCountPerAtlas(Context* context) const;

  const TileRenderOptions* renderOptions = nullptr;
  std::vector<std::shared_ptr<Surface>> atlasSurfaces = {};
  int lastViewportWidth = 0;
  int lastViewportHeight = 0;
  int treeLevels = 0;
};
}  // namespace tgfx
