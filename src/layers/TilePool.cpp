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

#include "TilePool.h"
#include <cmath>
#include <cstring>
#include <functional>
#include "core/utils/Log.h"

namespace tgfx {
int GetTileLevel(float zoomScale) {
  DEBUG_ASSERT(zoomScale > 0.0f);
  return std::ilogb(1.0f / zoomScale);
}

float GetTileRasterScale(int level) {
  // The level can be negative, which rules out a bit shift.
  return std::ldexp(1.0f, -level);
}

bool IsTileLevelScale(float rasterScale, int* level) {
  if (!(rasterScale > 0.0f)) {
    return false;
  }
  int exponent = 0;
  // A power of two 2^-L is 0.5 * 2^(1-L), and no other value has a mantissa of exactly 0.5.
  if (std::frexp(rasterScale, &exponent) != 0.5f) {
    return false;
  }
  if (level != nullptr) {
    *level = 1 - exponent;
  }
  return true;
}

float TreeLevelCoverageFactor(int levelCount) {
  // Covering the viewport with the levels L to L+k takes 1 + 1/4 + ... of the tiles of level L.
  static constexpr float Coverage[MAX_TREE_LEVEL_COUNT] = {1.0f, 1.25f, 1.3125f, 1.328125f};
  if (levelCount <= 0 || levelCount > MAX_TREE_LEVEL_COUNT) {
    return 0.0f;
  }
  return Coverage[levelCount - 1];
}

size_t TreeLevelTileCount(int levelCount, size_t treeTileCount) {
  return static_cast<size_t>(
      std::ceil(TreeLevelCoverageFactor(levelCount) * static_cast<float>(treeTileCount)));
}

int ComputeTreeLevelCount(size_t totalTileCount, size_t gridDemand, size_t treeTileCount) {
  for (int levels = MAX_TREE_LEVEL_COUNT; levels > 0; --levels) {
    if (gridDemand + TreeLevelTileCount(levels, treeTileCount) <= totalTileCount) {
      return levels;
    }
  }
  return 0;
}

static bool IsStaleScale(float rasterScale, float currentScale) {
  return rasterScale != currentScale && !IsTileLevelScale(rasterScale);
}

static size_t CombineHash(size_t seed, size_t value) {
  return seed ^ (value + static_cast<size_t>(0x9e3779b9u) + (seed << 6) + (seed >> 2));
}

size_t TileKeyHash::operator()(const TileKey& key) const {
  uint32_t scaleBits = 0;
  std::memcpy(&scaleBits, &key.rasterScale, sizeof(scaleBits));
  size_t hash = std::hash<int32_t>()(key.tileX);
  hash = CombineHash(hash, std::hash<int32_t>()(key.tileY));
  return CombineHash(hash, std::hash<uint32_t>()(scaleBits));
}

std::shared_ptr<Tile> TilePool::find(const TileKey& key) const {
  auto result = entries.find(key);
  return result != entries.end() ? result->second.tile : nullptr;
}

void TilePool::insert(const TileKey& key, std::shared_ptr<Tile> tile) {
  DEBUG_ASSERT(entries.find(key) == entries.end());
  lru.push_front(key);
  entries[key] = {std::move(tile), lru.begin()};
}

void TilePool::touch(const TileKey& key) {
  auto result = entries.find(key);
  if (result == entries.end()) {
    return;
  }
  lru.splice(lru.begin(), lru, result->second.lruIterator);
}

std::shared_ptr<Tile> TilePool::erase(const TileKey& key) {
  auto result = entries.find(key);
  if (result == entries.end()) {
    return nullptr;
  }
  lru.erase(result->second.lruIterator);
  auto tile = std::move(result->second.tile);
  entries.erase(result);
  return tile;
}

std::vector<std::shared_ptr<Tile>> TilePool::evict(size_t count, float currentScale) {
  std::vector<std::shared_ptr<Tile>> tiles = {};
  evictFromTail(count, currentScale, true, &tiles);
  evictFromTail(count, currentScale, false, &tiles);
  return tiles;
}

void TilePool::evictFromTail(size_t count, float currentScale, bool staleOnly,
                             std::vector<std::shared_ptr<Tile>>* tiles) {
  auto iterator = lru.end();
  while (iterator != lru.begin() && tiles->size() < count) {
    --iterator;
    if (staleOnly && !IsStaleScale(iterator->rasterScale, currentScale)) {
      continue;
    }
    // The resident level is the coarsest content the display can fall back to, so its tiles stay.
    if (residentScale > 0.0f && iterator->rasterScale == residentScale) {
      continue;
    }
    auto result = entries.find(*iterator);
    DEBUG_ASSERT(result != entries.end());
    if (result->second.tile.use_count() > 1) {
      continue;
    }
    tiles->push_back(std::move(result->second.tile));
    entries.erase(result);
    iterator = lru.erase(iterator);
  }
}

std::vector<std::shared_ptr<Tile>> TilePool::clear() {
  std::vector<std::shared_ptr<Tile>> tiles = {};
  tiles.reserve(entries.size());
  for (auto& item : entries) {
    tiles.push_back(std::move(item.second.tile));
  }
  entries.clear();
  lru.clear();
  return tiles;
}

static int64_t PackCell(int32_t tileX, int32_t tileY) {
  return static_cast<int64_t>((static_cast<uint64_t>(static_cast<uint32_t>(tileX)) << 32) |
                              static_cast<uint32_t>(tileY));
}

bool BlankTileSet::contains(const TileKey& key) const {
  auto result = cellsByScale.find(key.rasterScale);
  return result != cellsByScale.end() && result->second.count(PackCell(key.tileX, key.tileY)) > 0;
}

void BlankTileSet::insert(const TileKey& key, float currentScale) {
  if (count >= maxCount) {
    dropScaleForSpace(currentScale);
  }
  if (cellsByScale[key.rasterScale].insert(PackCell(key.tileX, key.tileY)).second) {
    count++;
  }
}

void BlankTileSet::dropScaleForSpace(float currentScale) {
  auto dropped = cellsByScale.end();
  for (auto iter = cellsByScale.begin(); iter != cellsByScale.end(); ++iter) {
    if (iter->first == currentScale) {
      continue;
    }
    if (dropped == cellsByScale.end() || iter->second.size() > dropped->second.size()) {
      dropped = iter;
    }
  }
  if (dropped == cellsByScale.end()) {
    dropped = cellsByScale.find(currentScale);
  }
  if (dropped != cellsByScale.end()) {
    count -= dropped->second.size();
    cellsByScale.erase(dropped);
  }
}

void BlankTileSet::dropStaleScales(float currentScale) {
  for (auto iter = cellsByScale.begin(); iter != cellsByScale.end();) {
    if (IsStaleScale(iter->first, currentScale)) {
      count -= iter->second.size();
      iter = cellsByScale.erase(iter);
    } else {
      ++iter;
    }
  }
}

void BlankTileSet::eraseUnderRect(float rasterScale, const Rect& rect, int tileSize) {
  auto group = cellsByScale.find(rasterScale);
  if (group == cellsByScale.end() || rect.isEmpty()) {
    return;
  }
  auto& cells = group->second;
  auto tileSizeFloat = static_cast<float>(tileSize);
  auto startX = static_cast<int64_t>(std::floor(rect.left / tileSizeFloat));
  auto startY = static_cast<int64_t>(std::floor(rect.top / tileSizeFloat));
  auto endX = static_cast<int64_t>(std::ceil(rect.right / tileSizeFloat));
  auto endY = static_cast<int64_t>(std::ceil(rect.bottom / tileSizeFloat));
  auto before = cells.size();
  if (static_cast<uint64_t>((endX - startX) * (endY - startY)) > before) {
    for (auto iter = cells.begin(); iter != cells.end();) {
      auto tileX = static_cast<int32_t>(static_cast<uint64_t>(*iter) >> 32);
      auto tileY = static_cast<int32_t>(static_cast<uint32_t>(*iter));
      if (tileX >= startX && tileX < endX && tileY >= startY && tileY < endY) {
        iter = cells.erase(iter);
      } else {
        ++iter;
      }
    }
  } else {
    for (auto tileY = startY; tileY < endY; ++tileY) {
      for (auto tileX = startX; tileX < endX; ++tileX) {
        cells.erase(PackCell(static_cast<int32_t>(tileX), static_cast<int32_t>(tileY)));
      }
    }
  }
  count -= before - cells.size();
  if (cells.empty()) {
    cellsByScale.erase(group);
  }
}

std::vector<float> BlankTileSet::scales() const {
  std::vector<float> result = {};
  result.reserve(cellsByScale.size());
  for (auto& item : cellsByScale) {
    result.push_back(item.first);
  }
  return result;
}
}  // namespace tgfx
