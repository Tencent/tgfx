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

#include "layers/displaylist/render/tile/TileStorage.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "layers/TilePool.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
static constexpr int MAX_ATLAS_SIZE = 4096;
static constexpr size_t BLANK_MARKS_PER_TILE = 4;

static size_t CountViewportTiles(int width, int height, float tileSize) {
  auto countX = static_cast<size_t>(FloatCeilToInt(static_cast<float>(width) / tileSize) + 2);
  auto countY = static_cast<size_t>(FloatCeilToInt(static_cast<float>(height) / tileSize) + 2);
  return countX * countY;
}

static void GetAtlasGridSize(int tileCount, int* countX, int* countY) {
  *countX = FloatCeilToInt(sqrtf(static_cast<float>(tileCount)));
  *countY = FloatCeilToInt(static_cast<float>(tileCount) / static_cast<float>(*countX));
}

TileStorage::TileStorage(const TileRenderOptions* options)
    : tilePool(std::make_unique<TilePool>()), blankTiles(std::make_unique<BlankTileSet>()) {
  renderOptions = options;
  DEBUG_ASSERT(renderOptions != nullptr);
}

TileStorage::~TileStorage() = default;

void TileStorage::clear() {
  tilePool->clear();
  blankTiles->clear();
  atlasSurfaces.clear();
  totalTileCount = 0;
  emptyTiles.clear();
}

bool TileStorage::hasCachedContent() const {
  return !atlasSurfaces.empty() || tilePool->size() > 0;
}

bool TileStorage::matchesTarget(const Surface* target) const {
  if (atlasSurfaces.empty() || atlasSurfaces.front() == nullptr || target == nullptr) {
    return false;
  }
  const auto& surface = atlasSurfaces.front();
  // renderFlags does not change the output pixels, but atlas surfaces must follow the target's
  // caching and threading constraints as well.
  return surface->getContext() == target->getContext() &&
         surface->renderFlags() == target->renderFlags() &&
         ColorSpace::Equals(surface->colorSpace().get(), target->colorSpace().get());
}

int TileStorage::createAtlas(const Surface* target, int width, int height) {
  auto surface = Surface::Make(target->getContext(), width, height, ColorType::RGBA_8888, 1, false,
                               target->renderFlags(), target->colorSpace());
  if (surface == nullptr) {
    return -1;
  }
  atlasSurfaces.push_back(std::move(surface));
  return static_cast<int>(atlasSurfaces.size() - 1);
}

Surface* TileStorage::atlas(size_t index) const {
  return index < atlasSurfaces.size() ? atlasSurfaces[index].get() : nullptr;
}

int TileStorage::createAtlasTiles(const Surface* renderSurface, int countX, int countY,
                                  int requestCountX, int requestCountY,
                                  std::vector<std::shared_ptr<Tile>>* renderTiles) {
  auto surfaceIndex = createAtlas(renderSurface, countX * renderOptions->tileSize,
                                  countY * renderOptions->tileSize);
  if (surfaceIndex < 0) {
    return -1;
  }
  for (int y = 0; y < countY; ++y) {
    for (int x = 0; x < countX; ++x) {
      auto tile = std::make_shared<Tile>();
      tile->sourceIndex = static_cast<size_t>(surfaceIndex);
      tile->sourceX = x;
      tile->sourceY = y;
      if (renderTiles != nullptr && x < requestCountX && y < requestCountY) {
        renderTiles->push_back(std::move(tile));
      } else {
        emptyTiles.push_back(std::move(tile));
      }
    }
  }
  return surfaceIndex;
}

bool TileStorage::recycle(const TileKey& key) {
  if (auto recycled = tilePool->erase(key)) {
    emptyTiles.push_back(std::move(recycled));
    return true;
  }
  return false;
}

void TileStorage::returnFreeTiles(std::vector<std::shared_ptr<Tile>> tiles) {
  emptyTiles.insert(emptyTiles.end(), tiles.begin(), tiles.end());
}

void TileStorage::updateCapacity(const Surface* renderSurface) {
  DEBUG_ASSERT(renderSurface != nullptr);
  auto width = renderSurface->width();
  auto height = renderSurface->height();
  if (totalTileCount > 0 && width == lastViewportWidth && height == lastViewportHeight) {
    return;
  }
  lastViewportWidth = width;
  lastViewportHeight = height;
  auto tileSize = static_cast<float>(renderOptions->tileSize);
  // A tree tile of the viewport's level covers more than half a tile size on screen.
  auto treeTiles = CountViewportTiles(width, height, tileSize * 0.5f);
  auto viewportTiles = CountViewportTiles(width, height, tileSize);
  // Immediate keeps no fallback level, so reserving room for the tree levels there only lets the
  // current-scale tiles grow into slots nothing will ever use.
  auto keepsFallbacks = renderOptions->tileUpdateMode != TileUpdateMode::Immediate;
  auto total = keepsFallbacks ? 2 * treeTiles + viewportTiles : viewportTiles;
  auto maxTilesPerAtlas = static_cast<size_t>(maxTileCountPerAtlas(renderSurface->getContext()));
  if (maxTilesPerAtlas > 0) {
    auto atlasCount = (total + maxTilesPerAtlas - 1) / maxTilesPerAtlas;
    total = atlasCount * maxTilesPerAtlas;
  }
  if (renderOptions->maxTileCount > 0 && maxTilesPerAtlas > 0) {
    // Atlases are whole, so the limit is rounded down to them before it caps the capacity.
    auto cap =
        static_cast<size_t>(renderOptions->maxTileCount) / maxTilesPerAtlas * maxTilesPerAtlas;
    // A limit below the viewport tile demand would leave cells without a tile, so the viewport wins.
    total = std::max(std::min(total, cap), viewportTiles);
  }
  totalTileCount = static_cast<int>(total);
  // The viewport tiles are what draws this frame, so the fallback levels only get the slots they do not need.
  // The pool does not split the slots any further: whatever the current frame needs is touched and
  // held before it allocates, so eviction only reaches the tiles it does not need.
  auto viewportDemand = std::min(viewportTiles, total);
  treeLevels = keepsFallbacks ? ComputeTreeLevelCount(total, viewportDemand, treeTiles) : 0;
  // Immediate keeps no fallback level by design, so only the modes that want them report a pool
  // too small to hold them.
  if (keepsFallbacks && (viewportTiles > total || treeLevels < MAX_TREE_LEVEL_COUNT)) {
    LOGI(
        "TileStorage::updateCapacity() %dx%d limits the pool to %zu tiles, %zu for viewport tiles "
        "and "
        "%d fallback level(s).",
        width, height, total, viewportDemand, treeLevels);
  }
  blankTiles->setMaxCount(BLANK_MARKS_PER_TILE * total);
}

std::vector<std::shared_ptr<Tile>> TileStorage::getFreeTiles(const Surface* renderSurface,
                                                             size_t tileCount) {
  std::vector<std::shared_ptr<Tile>> tiles = {};
  tiles.reserve(tileCount);
  while (emptyTiles.size() < tileCount && createEmptyTiles(renderSurface)) {
  }
  auto emptyCount = std::min(tileCount, emptyTiles.size());
  tiles.insert(tiles.end(), emptyTiles.end() - static_cast<std::ptrdiff_t>(emptyCount),
               emptyTiles.end());
  emptyTiles.resize(emptyTiles.size() - emptyCount);
  if (tiles.size() < tileCount) {
    // The pool only evicts once no free slot is left and the capacity is reached, so the tiles of
    // an earlier zoom scale stay as long as there is room for them. The tiles this frame needs are
    // held by its tasks and coverages, so they are never handed out here.
    auto evicted = tilePool->evict(tileCount - tiles.size());
    tiles.insert(tiles.end(), evicted.begin(), evicted.end());
  }
  for (auto& tile : tiles) {
    tile->rasterized = false;
    tile->drawn = false;
  }
  return tiles;
}

std::vector<std::shared_ptr<Tile>> TileStorage::createViewportTiles(const Surface* renderSurface,
                                                                    int startX, int startY,
                                                                    int endX, int endY,
                                                                    bool useFallback) {
  if (useFallback && !atlasSurfaces.empty()) {
    return {};
  }
  return createContinuousTiles(renderSurface, endX - startX, endY - startY);
}

std::vector<std::shared_ptr<Tile>> TileStorage::createContinuousTiles(const Surface* renderSurface,
                                                                      int requestCountX,
                                                                      int requestCountY) {
  DEBUG_ASSERT(renderSurface != nullptr);
  auto context = renderSurface->getContext();
  auto tileCount = nextSurfaceTileCount(context);
  if (tileCount <= 0) {
    return {};
  }
  auto requestCount = requestCountX * requestCountY;
  if (tileCount < requestCount) {
    return {};
  }
  int countX = 0;
  int countY = 0;
  GetAtlasGridSize(tileCount, &countX, &countY);
  if (countX < requestCountX) {
    countX = requestCountX;
    countY = FloatCeilToInt(static_cast<float>(tileCount) / static_cast<float>(countX));
  } else if (countY < requestCountY) {
    countY = requestCountY;
    countX = FloatCeilToInt(static_cast<float>(tileCount) / static_cast<float>(countY));
  }
  auto maxAtlasSize = std::min(context->gpu()->limits()->maxTextureDimension2D, MAX_ATLAS_SIZE);
  if (countX * renderOptions->tileSize > maxAtlasSize ||
      countY * renderOptions->tileSize > maxAtlasSize) {
    return {};
  }
  auto emptyCount = countX * countY - requestCount;
  emptyTiles.reserve(emptyTiles.size() + static_cast<size_t>(emptyCount));
  std::vector<std::shared_ptr<Tile>> renderTiles = {};
  renderTiles.reserve(static_cast<size_t>(requestCount));
  if (createAtlasTiles(renderSurface, countX, countY, requestCountX, requestCountY, &renderTiles) <
      0) {
    return {};
  }
  return renderTiles;
}

bool TileStorage::createEmptyTiles(const Surface* renderSurface) {
  DEBUG_ASSERT(renderSurface != nullptr);
  auto context = renderSurface->getContext();
  auto tileCount = nextSurfaceTileCount(context);
  if (tileCount <= 0) {
    return false;
  }
  int countX = 0;
  int countY = 0;
  GetAtlasGridSize(tileCount, &countX, &countY);
  emptyTiles.reserve(emptyTiles.size() + static_cast<size_t>(countX * countY));
  if (createAtlasTiles(renderSurface, countX, countY, 0, 0, nullptr) < 0) {
    return false;
  }
  return !emptyTiles.empty();
}

int TileStorage::nextSurfaceTileCount(Context* context) const {
  DEBUG_ASSERT(context != nullptr);
  int surfaceTileCount = 0;
  for (auto& surface : atlasSurfaces) {
    auto tileCountX = surface->width() / renderOptions->tileSize;
    auto tileCountY = surface->height() / renderOptions->tileSize;
    surfaceTileCount += tileCountX * tileCountY;
  }
  if (surfaceTileCount >= totalTileCount) {
    return 0;
  }
  auto maxPerAtlas = maxTileCountPerAtlas(context);
  return std::min(totalTileCount - surfaceTileCount, maxPerAtlas);
}

int TileStorage::maxTileCountPerAtlas(Context* context) const {
  auto maxTextureSize = std::min(context->gpu()->limits()->maxTextureDimension2D, MAX_ATLAS_SIZE);
  return (maxTextureSize / renderOptions->tileSize) * (maxTextureSize / renderOptions->tileSize);
}
}  // namespace tgfx
