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
#include <limits>
#include <list>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "tgfx/core/Rect.h"

namespace tgfx {
/**
 * Tile represents a single slot of an atlas together with the grid cell it currently renders.
 */
class Tile {
 public:
  /**
   * Index of the atlas in the cache.
   */
  size_t sourceIndex = 0;
  /**
   * The tile's x-coordinate in the atlas grid.
   */
  int sourceX = 0;
  /**
   * The tile's y-coordinate in the atlas grid.
   */
  int sourceY = 0;
  /**
   * The tile's x-coordinate in its rasterization grid.
   */
  int tileX = 0;
  /**
   * The tile's y-coordinate in its rasterization grid.
   */
  int tileY = 0;
  /**
   * True once a rasterization task was created for this tile since the pool handed it out. A tile
   * the screen draws with the flag clear was never drawn, so its slot still holds whatever the
   * driver had in it.
   */
  bool rasterized = false;

  /**
   * Returns the source rectangle of the tile in the atlas.
   */
  Rect getSourceRect(int tileSize) const {
    return Rect::MakeXYWH(sourceX * tileSize, sourceY * tileSize, tileSize, tileSize);
  }

  /**
   * Returns the rectangle of the tile in its rasterization grid.
   */
  Rect getTileRect(int tileSize, const Rect* clipRect = nullptr) const {
    auto result = Rect::MakeXYWH(tileX * tileSize, tileY * tileSize, tileSize, tileSize);
    if (clipRect != nullptr && !result.intersect(*clipRect)) {
      return Rect::MakeEmpty();
    }
    return result;
  }
};

/**
 * Returns the tree level whose tiles cover (tileSize / 2, tileSize] screen pixels at the given
 * zoom scale. The zoom scale must be greater than zero.
 */
int GetTileLevel(float zoomScale);

/**
 * Returns the scale from layer space to the rasterization grid of the given tree level.
 */
float GetTileRasterScale(int level);

/**
 * Returns true if the raster scale is exactly the raster scale of a tree level, i.e. a power of
 * two, and stores that level in level if it is not nullptr.
 */
bool IsTileLevelScale(float rasterScale, int* level = nullptr);

/**
 * The maximum number of fallback levels the pool keeps above the current zoom scale. Each level
 * adds a quarter of the tiles of the previous one, so the deepest window costs 1.328 times the
 * tiles of the finest level; a pool that cannot hold the whole window keeps fewer.
 */
static constexpr int MAX_TREE_LEVEL_COUNT = 4;

/**
 * Returns how many times the tiles of the finest fallback level are needed to cover the viewport
 * with the finest levelCount levels, i.e. 1 + 1/4 + ... .
 */
float TreeLevelCoverageFactor(int levelCount);

/**
 * Returns the number of tiles the finest levelCount fallback levels need for a viewport that needs
 * treeTileCount tiles for its finest level. A levelCount of 0 returns 0.
 */
size_t TreeLevelTileCount(int levelCount, size_t treeTileCount);

/**
 * Returns how many fallback levels fit in a pool of totalTileCount slots that must also cover
 * gridDemand grid tiles, from MAX_TREE_LEVEL_COUNT down to 0. A level that does not fit is dropped
 * from the coarsest end, because the grid always has to be drawn while a missing fallback only
 * makes the next zoom rasterize on the spot.
 */
int ComputeTreeLevelCount(size_t totalTileCount, size_t gridDemand, size_t treeTileCount);

/**
 * TileKey identifies a tile in the pool by its cell and the scale it was rasterized at. Tiles of
 * the current zoom scale use the quantized zoom scale the display list renders with, and tiles of a
 * tree level use GetTileRasterScale(). When the zoom scale is exactly a level's raster scale, both
 * produce the same float, so the two roles share one key and one tile. The scale must come from
 * one of those two sources: any other float risks a key that matches nothing.
 */
struct TileKey {
  int32_t tileX = 0;
  int32_t tileY = 0;
  float rasterScale = 0.0f;

  bool operator==(const TileKey& other) const {
    return tileX == other.tileX && tileY == other.tileY && rasterScale == other.rasterScale;
  }
};

struct TileKeyHash {
  size_t operator()(const TileKey& key) const;
};

/**
 * TilePool indexes every cached tile in one table with one LRU list, whatever role the tile plays
 * for the current frame. A frame looks up and touches the tiles it needs before it asks the pool
 * for free slots, and holds them until it is drawn, so eviction never reaches them.
 */
class TilePool {
 public:
  TilePool() = default;
  TilePool(const TilePool&) = delete;
  TilePool& operator=(const TilePool&) = delete;

  /**
   * Returns the tile for the key without changing its LRU position, or nullptr if there is none.
   */
  std::shared_ptr<Tile> find(const TileKey& key) const;

  /**
   * Adds a tile as the most recently used one. The key must not be in the pool yet.
   */
  void insert(const TileKey& key, std::shared_ptr<Tile> tile);

  /**
   * Marks the tile as the most recently used one. Does nothing if the key is missing.
   */
  void touch(const TileKey& key);

  /**
   * Removes the tile from the pool and returns it, or returns nullptr if the key is missing.
   */
  std::shared_ptr<Tile> erase(const TileKey& key);

  /**
   * Removes up to count tiles and returns them. Tiles at a scale that is neither currentScale nor a
   * tree level's raster scale go first, because only a return to that exact zoom scale can show
   * them again; the rest follow in least recently used order. Tiles that are referenced outside
   * the pool are in use by the current frame and stay in the pool.
   */
  std::vector<std::shared_ptr<Tile>> evict(size_t count, float currentScale);

  /**
   * Sets the coarsest tree level whose tiles eviction never removes; a level above the coarsest pins
   * nothing. The three coarsest levels cost a page-sized rasterization each, so keeping them means a
   * deep zoom-out finds them already drawn instead of paying for them again.
   */
  void setPinnedMinLevel(int level) {
    pinnedMinLevel = level;
  }

  /**
   * Removes every tile and returns them.
   */
  std::vector<std::shared_ptr<Tile>> clear();

  size_t size() const {
    return lru.size();
  }

  /**
   * Returns the keys ordered from the most to the least recently used.
   */
  const std::list<TileKey>& keys() const {
    return lru;
  }

 private:
  struct Entry {
    std::shared_ptr<Tile> tile = nullptr;
    std::list<TileKey>::iterator lruIterator = {};
  };

  std::unordered_map<TileKey, Entry, TileKeyHash> entries = {};
  std::list<TileKey> lru = {};
  // Tree levels at or above this one never leave the pool through eviction.
  int pinnedMinLevel = std::numeric_limits<int>::max();

  void evictFromTail(size_t count, float currentScale, bool staleOnly,
                     std::vector<std::shared_ptr<Tile>>* tiles);
};

/**
 * BlankTileSet remembers the cells whose rasterization produced no draw call, so they can be
 * filled with the background color instead of taking an atlas slot. Marks are grouped by the
 * raster scale of their tiles and must be erased whenever the content under them may have changed.
 */
class BlankTileSet {
 public:
  bool contains(const TileKey& key) const;

  /**
   * Adds a mark. Once the set is full, the largest scale other than currentScale is dropped first,
   * because the current frame looks up the marks of currentScale.
   */
  void insert(const TileKey& key, float currentScale);

  /**
   * Erases the marks of one raster scale whose cells intersect the rectangle, given in the
   * rasterization grid of that scale.
   */
  void eraseUnderRect(float rasterScale, const Rect& rect, int tileSize);

  /**
   * Drops the marks of every scale that is neither currentScale nor a tree level's raster scale.
   * Only a return to that exact zoom scale would read them again, and a zoom gesture passes through
   * many such scales.
   */
  void dropStaleScales(float currentScale);

  /**
   * Returns the raster scales that hold marks.
   */
  std::vector<float> scales() const;

  void clear() {
    cellsByScale.clear();
    count = 0;
  }

  size_t size() const {
    return count;
  }

  void setMaxCount(size_t limit) {
    maxCount = limit;
  }

 private:
  using CellSet = std::unordered_set<int64_t>;

  std::unordered_map<float, CellSet> cellsByScale = {};
  size_t count = 0;
  size_t maxCount = std::numeric_limits<size_t>::max();

  void dropScaleForSpace(float currentScale);
};
}  // namespace tgfx
