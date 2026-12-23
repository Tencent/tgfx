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

/**
 * Owns the tile pool, blank marks, atlas surfaces and capacity of the tiled renderer.
 */
class TileStorage {
 public:
  explicit TileStorage(const TileRenderOptions* options);
  ~TileStorage();

  // Clears cached tiles, blank marks and atlas surfaces.
  void clear();

  // Returns true if any tile or atlas surface is cached.
  bool hasCachedContent() const;

  // Returns true if the cached atlases were created for the target context, flags and color space.
  bool matchesTarget(const Surface* target) const;

  // Forces the next updateCapacity() to recompute the pool capacity.
  void resetCapacity() {
    totalTileCount = 0;
  }

  // Returns the number of retained fallback tree levels.
  int treeLevelCount() const {
    return treeLevels;
  }

  // Recomputes the pool capacity and fallback tree levels for the viewport.
  void updateCapacity(const Surface* renderSurface);

  // Removes a tile from the pool and returns its slot to the empty list.
  bool recycle(const TileKey& key);

  // Allocates or recycles up to tileCount tiles for reuse.
  std::vector<std::shared_ptr<Tile>> getFreeTiles(const Surface* renderSurface, size_t tileCount);

  // Allocates one continuous atlas for the viewport tiles. When useFallback is true and an atlas
  // already exists, returns an empty list so fallback levels keep their room.
  std::vector<std::shared_ptr<Tile>> createViewportTiles(const Surface* renderSurface, int startX,
                                                         int startY, int endX, int endY,
                                                         bool useFallback);

  // Returns the atlas surface at index, or nullptr when out of range.
  Surface* atlas(size_t index) const;

  // Returns all atlas surfaces.
  const std::vector<std::shared_ptr<Surface>>& atlases() const {
    return atlasSurfaces;
  }

  // Returns the render options owned by DisplayList.
  const TileRenderOptions* options() const {
    return renderOptions;
  }

  // Returns the tile pool shared by current-scale and fallback tree tiles.
  TilePool* pool() const {
    return tilePool.get();
  }

  // Returns the set of cells whose rasterization produced no draw call.
  BlankTileSet* blankTileSet() const {
    return blankTiles.get();
  }

  // Returns the reusable empty tile slots.
  const std::vector<std::shared_ptr<Tile>>& emptyTileList() const {
    return emptyTiles;
  }

  // Returns tiles to the reusable empty tile slots.
  void returnFreeTiles(std::vector<std::shared_ptr<Tile>> tiles);

  // Returns the total number of tile slots the pool may allocate.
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
