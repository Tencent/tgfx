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

#include "layers/BackgroundHandler.h"
#include "layers/TilePool.h"
#include "layers/displaylist/render/DisplayListPartialRenderer.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/SolidLayer.h"
#include "tgfx/layers/layerstyles/BackgroundBlurStyle.h"
#include "utils/DisplayListTestUtils.h"
#include "utils/TestUtils.h"
#include "utils/TiledTestUtils.h"

namespace tgfx {

static TileKey Key(int tileX, float rasterScale = 1.0f) {
  return {tileX, 0, rasterScale};
}

static size_t CountTilesAtScale(const TilePool* pool, float rasterScale) {
  size_t count = 0;
  for (auto& key : pool->keys()) {
    if (key.rasterScale == rasterScale) {
      count++;
    }
  }
  return count;
}

// Counts the tiles of the tree levels, leaving out those of the current zoom scale when it is a
// level's raster scale itself.
static size_t CountLevelTiles(const TilePool* pool, float currentScale) {
  size_t count = 0;
  for (auto& key : pool->keys()) {
    if (key.rasterScale != currentScale && IsTileLevelScale(key.rasterScale)) {
      count++;
    }
  }
  return count;
}

// Counts the tiles of a scale a task rasterized, which is fewer than the pool lists while a budget
// is still cutting the frame.
static size_t CountDrawnTilesAtScale(const TilePool* pool, float rasterScale) {
  size_t count = 0;
  for (auto& key : pool->keys()) {
    if (key.rasterScale != rasterScale) {
      continue;
    }
    auto tile = pool->find(key);
    if (tile != nullptr && tile->ready) {
      count++;
    }
  }
  return count;
}

// Returns the coarsest level the pool holds a tile of, leaving out the tiles of the current zoom
// scale when it is a level's raster scale itself.
static int CoarsestLevelTile(const TilePool* pool, float currentScale) {
  int coarsest = -1;
  for (auto& key : pool->keys()) {
    int level = 0;
    if (key.rasterScale != currentScale && IsTileLevelScale(key.rasterScale, &level)) {
      coarsest = std::max(coarsest, level);
    }
  }
  return coarsest;
}

TGFX_TEST(TilePoolTest, LevelForZoomScale) {
  struct Sample {
    float zoomScale;
    int level;
  };
  Sample samples[] = {{4.0f, -2}, {2.0f, -1}, {1.0f, 0}, {0.7f, 0},
                      {0.5f, 1},  {0.02f, 5}, {0.01f, 6}};
  for (auto& sample : samples) {
    EXPECT_EQ(GetTileLevel(sample.zoomScale), sample.level) << sample.zoomScale;
    auto tilePixels = 256.0f * sample.zoomScale / GetTileRasterScale(sample.level);
    EXPECT_GT(tilePixels, 128.0f) << sample.zoomScale;
    EXPECT_LE(tilePixels, 256.0f) << sample.zoomScale;
  }
  EXPECT_EQ(GetTileRasterScale(-2), 4.0f);
  EXPECT_EQ(GetTileRasterScale(3), 0.125f);
}

TGFX_TEST(TilePoolTest, LevelScalesAreExactPowersOfTwo) {
  for (int level = -12; level <= 12; ++level) {
    int result = 0;
    EXPECT_TRUE(IsTileLevelScale(GetTileRasterScale(level), &result)) << level;
    EXPECT_EQ(result, level);
  }
  for (auto scale : {0.7f, 0.75f, 0.999f, 1.001f, 3.0f, 0.0f, -0.5f}) {
    EXPECT_FALSE(IsTileLevelScale(scale)) << scale;
  }
}

// The current zoom scale and a tree level share one key only if the quantized zoom scale is the
// level's raster scale bit for bit, whatever precision the display list uses.
TGFX_TEST(TilePoolTest, QuantizedZoomScaleMatchesLevelScale) {
  DisplayList displayList = {};
  for (int precision : {1, 3, 7, 10, 100, 999, 1000, 1001, 1024, 3000, 100000}) {
    displayList.setZoomScalePrecision(precision);
    for (int level = -6; level <= 6; ++level) {
      auto levelScale = GetTileRasterScale(level);
      displayList.setZoomScale(levelScale);
      EXPECT_EQ(displayList.zoomScale(), levelScale) << precision << " " << level;
      EXPECT_EQ(TileKeyHash()(Key(0, displayList.zoomScale())), TileKeyHash()(Key(0, levelScale)));
    }
  }
}

TGFX_TEST(TilePoolTest, KeysKeepScalesApart) {
  TilePool pool = {};
  auto exactTile = std::make_shared<Tile>();
  auto levelTile = std::make_shared<Tile>();
  auto negativeTile = std::make_shared<Tile>();
  pool.insert(Key(1, 0.7f), exactTile);
  pool.insert(Key(1, 1.0f), levelTile);
  pool.insert({-3, -5, GetTileRasterScale(-2)}, negativeTile);
  EXPECT_EQ(pool.find(Key(1, 0.7f)), exactTile);
  EXPECT_EQ(pool.find(Key(1, 1.0f)), levelTile);
  EXPECT_EQ(pool.find({-3, -5, 4.0f}), negativeTile);
  EXPECT_EQ(pool.find(Key(1, 0.5f)), nullptr);
  EXPECT_EQ(pool.size(), 3u);
}

TGFX_TEST(TilePoolTest, EvictsLeastRecentlyUsedFirst) {
  TilePool pool = {};
  pool.insert(Key(0, 0.5f), std::make_shared<Tile>());
  pool.insert(Key(1, 0.9f), std::make_shared<Tile>());
  pool.insert(Key(2, 0.7f), std::make_shared<Tile>());
  pool.insert(Key(3, 0.5f), std::make_shared<Tile>());
  pool.touch(Key(0, 0.5f));
  // From the least recently used: 1, then 2, then 3. The touched 0 stays, whatever scale it is at.
  pool.evict(1);
  EXPECT_EQ(pool.find(Key(1, 0.9f)), nullptr);
  pool.evict(1);
  EXPECT_EQ(pool.find(Key(2, 0.7f)), nullptr);
  pool.evict(1);
  EXPECT_EQ(pool.find(Key(3, 0.5f)), nullptr);
  EXPECT_NE(pool.find(Key(0, 0.5f)), nullptr);
  EXPECT_EQ(pool.size(), 1u);
}

TGFX_TEST(TilePoolTest, EvictsGridTilesBeforeLevelTiles) {
  TilePool pool = {};
  pool.insert(Key(0, 0.5f), std::make_shared<Tile>());
  pool.insert(Key(1, 0.7f), std::make_shared<Tile>());
  // The grid tile is more recent than the level tile and still goes first: a scale that is not a
  // tree level cannot serve as a fallback at another zoom scale.
  pool.touch(Key(1, 0.7f));
  auto evicted = pool.evict(1);
  EXPECT_EQ(evicted.size(), 1u);
  EXPECT_EQ(pool.find(Key(1, 0.7f)), nullptr);
  EXPECT_NE(pool.find(Key(0, 0.5f)), nullptr);
}

TGFX_TEST(TilePoolTest, EvictSkipsTilesInUse) {
  TilePool pool = {};
  auto inUse = std::make_shared<Tile>();
  auto leftoverInUse = std::make_shared<Tile>();
  pool.insert(Key(0), inUse);
  pool.insert(Key(1), std::make_shared<Tile>());
  pool.insert(Key(2, 0.7f), leftoverInUse);
  auto evicted = pool.evict(3);
  EXPECT_EQ(evicted.size(), 1u);
  EXPECT_EQ(pool.find(Key(0)), inUse);
  EXPECT_EQ(pool.find(Key(1)), nullptr);
  EXPECT_EQ(pool.find(Key(2, 0.7f)), leftoverInUse);
}

TGFX_TEST(TilePoolTest, EraseAndClearReturnTiles) {
  TilePool pool = {};
  auto tile = std::make_shared<Tile>();
  pool.insert(Key(0), tile);
  pool.insert(Key(1), std::make_shared<Tile>());
  pool.insert(Key(0, 0.5f), std::make_shared<Tile>());
  EXPECT_EQ(pool.erase(Key(0)), tile);
  EXPECT_EQ(pool.erase(Key(0)), nullptr);
  EXPECT_EQ(pool.clear().size(), 2u);
  EXPECT_EQ(pool.size(), 0u);
  EXPECT_TRUE(pool.keys().empty());
}

static std::shared_ptr<SolidLayer> MakeSolid(float width, float height, Color color) {
  auto layer = SolidLayer::Make();
  layer->setWidth(width);
  layer->setHeight(height);
  layer->setColor(color);
  return layer;
}

static uint32_t ReadPixel(const std::shared_ptr<Surface>& surface, int x, int y) {
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint32_t pixel = 0;
  EXPECT_TRUE(surface->readPixels(info, &pixel, x, y));
  return pixel;
}

static constexpr uint32_t OPAQUE_RED = 0xFF0000FFu;
static constexpr uint32_t OPAQUE_BLUE = 0xFFFF0000u;
static constexpr uint32_t OPAQUE_WHITE = 0xFFFFFFFFu;

TGFX_TEST_PRIVATE(TilePoolTest, ZoomWithoutBudgetFillsViewportFromTreeLevels) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());

  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 10, 10), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 500, 500), OPAQUE_RED);
  // A zero budget never rasterizes the exact tiles while the viewport is still, so nothing pending
  // can progress and the loop has to stop.
  EXPECT_FALSE(displayList->hasContentChanged());
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      EXPECT_EQ(CountTilesAtScale(pool, displayList->zoomScale()), 0u);
                      auto levelCount = CountLevelTiles(pool, displayList->zoomScale());
                      EXPECT_GT(levelCount, 0u);
                      // The second zoom reuses the absolute level 3 tiles rather than adding more.
                      displayList->setZoomScale(0.75f); displayList->render(surface.get());
                      EXPECT_EQ(CountLevelTiles(pool, displayList->zoomScale()), levelCount));
}

TGFX_TEST_PRIVATE(TilePoolTest, SwitchingToTiledInheritsZoomPrecision) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  for (int precision : {1, 100, 2000}) {
    auto displayList = std::make_unique<DisplayList>();
    displayList->setZoomScalePrecision(precision);
    displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
    displayList->render(surface.get());

    // The new tiled renderer must understand the inherited zoom scale as quantized at the same
    // precision, so this pan is not mistaken for a zoom change.
    displayList->setRenderMode(RenderMode::Tiled);
    displayList->setContentOffset(-100, 0);
    displayList->render(surface.get());
    TGFX_PRIVATE_ACCESS(auto& mousePosition = Tiled(displayList.get())->mousePosition;
                        EXPECT_TRUE(std::isfinite(mousePosition.x)) << precision;
                        EXPECT_FLOAT_EQ(mousePosition.x, 100.0f) << precision;
                        EXPECT_FLOAT_EQ(mousePosition.y, 0.0f) << precision);
  }
}

TGFX_TEST_PRIVATE(TilePoolTest, TargetRenderFlagsRebuildCaches) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto plainSurface = Surface::Make(context, 256, 256);
  auto asyncSurface =
      Surface::Make(context, 256, 256, false, 1, false, RenderFlags::DisableAsyncTask);
  ASSERT_NE(plainSurface, nullptr);
  ASSERT_NE(asyncSurface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->root()->addChild(MakeSolid(512, 512, Color::Red()));

  displayList->render(plainSurface.get());
  TGFX_PRIVATE_ACCESS(auto* partial =
                          static_cast<DisplayListPartialRenderer*>(displayList->renderer.get());
                      ASSERT_NE(partial->cachedSurface, nullptr);
                      EXPECT_EQ(partial->cachedSurface->renderFlags(), 0u));
  displayList->render(asyncSurface.get());
  EXPECT_EQ(ReadPixel(asyncSurface, 10, 10), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(partial->cachedSurface->renderFlags(),
                                static_cast<uint32_t>(RenderFlags::DisableAsyncTask)));

  displayList->setRenderMode(RenderMode::Tiled);
  displayList->render(plainSurface.get());
  TGFX_PRIVATE_ACCESS(auto& atlases = TiledStorage(displayList.get())->atlases();
                      ASSERT_FALSE(atlases.empty()); EXPECT_EQ(atlases.front()->renderFlags(), 0u));
  displayList->render(asyncSurface.get());
  EXPECT_EQ(ReadPixel(asyncSurface, 10, 10), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledStorage(displayList.get())->atlases().front()->renderFlags(),
                                static_cast<uint32_t>(RenderFlags::DisableAsyncTask)));
}

TGFX_TEST(TilePoolTest, LeavingTiledModeDropsPendingFallbackWork) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(1);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  ASSERT_TRUE(displayList->hasContentChanged());

  // The other modes never refine tiles, so the work the tiled frames left pending must not keep
  // asking for frames once they take over.
  displayList->setRenderMode(RenderMode::Direct);
  displayList->render(surface.get());
  EXPECT_FALSE(displayList->hasContentChanged());
}

TGFX_TEST_PRIVATE(TilePoolTest, FastModeLeavesUncoveredCellsToTheBackground) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  // Start at a zoom that is not a tree level's scale, so the tiles it leaves behind serve as a
  // fallback only where they still cover a cell.
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());

  displayList->setZoomScale(0.7f);
  // Away from the area the first frame drew, the tiles of 0.6 cover no cell either.
  displayList->setContentOffset(-1500, -1500);
  displayList->render(surface.get());
  // A zero budget leaves every cell without a tile, and Fast spends that budget on the coarsest
  // level, so it rasterizes none of them and they show the background instead. The Smooth mode
  // counterpart is covered by ZoomWithoutBudgetFillsViewportFromTreeLevels.
  EXPECT_EQ(ReadPixel(surface, 10, 10), OPAQUE_WHITE);
  EXPECT_EQ(ReadPixel(surface, 500, 500), OPAQUE_WHITE);
  // Fast leaves those cells to the background and the zero budget leaves the grid empty, so no
  // frame would ever change them and the loop has to stop.
  EXPECT_FALSE(displayList->hasContentChanged());
  // The tiles of 0.6 stay in the pool while it has room for a zoom back to them.
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      EXPECT_EQ(CountTilesAtScale(pool, displayList->zoomScale()), 0u);
                      EXPECT_EQ(CountLevelTiles(pool, displayList->zoomScale()), 0u);
                      EXPECT_EQ(pool->size(), 4u));
}

TGFX_TEST_PRIVATE(TilePoolTest, ZoomShowsGridTilesOfThePreviousScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setBackgroundColor(Color::White());
  auto layer = MakeSolid(4096, 4096, Color::Red());
  displayList->root()->addChild(layer);
  // Start at a zoom that is not a tree level's scale, so the tiles it leaves behind are no fallback
  // level of their own.
  displayList->setZoomScale(0.9f);
  displayList->render(surface.get());

  // Fast mode with no budget rasterizes nothing for the new zoom scale, so the grid tiles of the
  // previous one fill the cells they still cover, scaled to the new zoom.
  displayList->setZoomScale(1.5f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 10, 10), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 500, 500), OPAQUE_RED);

  // The dirty region covers the visible cells, so their missing grid tiles are drawn as mandatory
  // repairs even in Fast mode with no refinement budget.
  layer->setColor(Color::Blue());
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 10, 10), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 500, 500), OPAQUE_BLUE);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->size(), 4u));
}

TGFX_TEST_PRIVATE(TilePoolTest, PartialScaleFallbackFillsTheRestWithBackground) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  auto scale = displayList->zoomScale();
  TGFX_PRIVATE_ACCESS(ASSERT_NE(TiledPool(displayList.get())->find({0, 0, scale}), nullptr);
                      TiledPool(displayList.get())->erase({1, 0, scale}););

  // Prefill so a sub-cell part left unpainted keeps this color instead of the background.
  surface->getCanvas()->drawColor(Color::Green());
  // The visible rect straddles the right edge of the remaining tile of the earlier scale at screen
  // x = 287.667 (setContentOffset rounds -1418.667 to -1419). A fallback scale is only used when
  // its tiles cover a sub-cell completely, so the sub-cell spanning that edge falls back to the
  // background while the fully covered sub-cell to its left still shows the tile.
  displayList->setZoomScale(4.0f);
  displayList->setContentOffset(-1418.667f, 0);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 200, 100), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 270, 100), OPAQUE_WHITE);
}

TGFX_TEST_PRIVATE(TilePoolTest, SmoothPartialScaleCoverageRasterizesTheUncoveredPart) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(16);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  auto scale = displayList->zoomScale();
  TGFX_PRIVATE_ACCESS(ASSERT_NE(TiledPool(displayList.get())->find({0, 0, scale}), nullptr);
                      TiledPool(displayList.get())->erase({1, 0, scale}););

  // Prefill green so the uncovered part shows whether the base tile was rasterized in this frame.
  surface->getCanvas()->drawColor(Color::Green());
  // Same geometry as PartialScaleFallbackFillsTheRestWithBackground: the visible rect straddles the
  // right edge of the remaining tile of the earlier scale at screen x = 287.667.
  displayList->setZoomScale(4.0f);
  displayList->setContentOffset(-1418.667f, 0);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 270, 100), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 300, 100), OPAQUE_RED);
}

TGFX_TEST_PRIVATE(TilePoolTest, IdleMovingFrameRefinesOneGridTile) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 400, 400);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(4);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());

  // The initial 512 x 512 grid covers both viewports at the finest fallback level.
  displayList->setZoomScale(0.9f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(
      auto pool = TiledPool(displayList.get()); auto scale = displayList->zoomScale();
      EXPECT_EQ(CountTilesAtScale(pool, scale), 1u); displayList->setContentOffset(-1, 0);
      displayList->render(surface.get()); EXPECT_EQ(CountTilesAtScale(pool, scale), 2u);
      // A stationary frame must still respect its normal refinement limit.
      displayList->setMaxTilesRefinedPerFrame(1); displayList->render(surface.get());
      EXPECT_EQ(CountTilesAtScale(pool, scale), 3u));
}

TGFX_TEST_PRIVATE(TilePoolTest, BudgetRefinesFallbackIntoGridTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(1);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());

  displayList->setZoomScale(0.7f);
  // The grid fills first, then the fallback levels are topped up, so the frame count is open.
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
    EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  TGFX_PRIVATE_ACCESS(
      EXPECT_EQ(CountTilesAtScale(TiledPool(displayList.get()), displayList->zoomScale()), 4u));
}

TGFX_TEST_PRIVATE(TilePoolTest, FallbackLevelsFillAfterTheExactTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(2);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());

  displayList->setZoomScale(0.7f);
  size_t levelTiles = 0;
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
    EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
    // Once the grid is complete the remaining frames only top up the fallback levels, two tiles at
    // a time.
    TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                        auto zoomScale = displayList->zoomScale();
                        auto count = CountLevelTiles(pool, zoomScale); EXPECT_GE(count, levelTiles);
                        if (CountTilesAtScale(pool, zoomScale) == 4u) {
                          EXPECT_LE(count - levelTiles, 2u);
                        } levelTiles = count);
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  auto level = GetTileLevel(0.7f);
  // L+2 and L+1 are what the next zoom-in uses as its own L+3 and L+2, and they are filled whether
  // or not the idle fill goes all the way down to L.
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      EXPECT_EQ(CountTilesAtScale(pool, displayList->zoomScale()), 4u);
                      EXPECT_NE(pool->find({0, 0, GetTileRasterScale(level + 1)}), nullptr);
                      EXPECT_NE(pool->find({0, 0, GetTileRasterScale(level + 2)}), nullptr));
}

// The first frame fills the grid in one go. A platform that only renders while the content changes
// must still get the frames that prepare the fallback levels for the next zoom.
TGFX_TEST_PRIVATE(TilePoolTest, FirstFramePreparesFallbackLevels) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());
  EXPECT_TRUE(displayList->hasContentChanged());
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  auto level = GetTileLevel(1.0f);
  TGFX_PRIVATE_ACCESS(
      EXPECT_NE(TiledPool(displayList.get())->find({0, 0, GetTileRasterScale(level + 1)}), nullptr);
      EXPECT_NE(TiledPool(displayList.get())->find({0, 0, GetTileRasterScale(level + 2)}),
                nullptr));
}

TGFX_TEST_PRIVATE(TilePoolTest, FallbackLevelsKeepTheLoopAliveOnDirtyFrames) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(2);
  auto solid = MakeSolid(4096, 4096, Color::Red());
  displayList->root()->addChild(solid);
  displayList->render(surface.get());

  displayList->setZoomScale(0.7f);
  // Stop as soon as the grid is complete, with the fallback levels half filled.
  for (int i = 0; i < 20 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
    TGFX_PRIVATE_ACCESS(if (CountTilesAtScale(TiledPool(displayList.get()),
                                              displayList->zoomScale()) == 4u) { break; });
  }
  EXPECT_TRUE(displayList->hasContentChanged());

  // A frame that carries dirty work only reports the remaining chain; it must not stop the loop.
  solid->setColor(Color::Blue());
  displayList->render(surface.get());
  EXPECT_TRUE(displayList->hasContentChanged());

  for (int i = 0; i < 1000 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
}

TGFX_TEST_PRIVATE(TilePoolTest, ZoomChangeKeepsEarlierScalesWhileThereIsRoom) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(auto atlasCount = TiledStorage(displayList.get())->atlases().size();
                      EXPECT_EQ(TiledPool(displayList.get())->size(), 4u));
  for (auto zoomScale : {0.9f, 0.8f, 1.1f, 1.2f}) {
    displayList->setZoomScale(zoomScale);
    displayList->render(surface.get());
    EXPECT_EQ(ReadPixel(surface, 10, 10), OPAQUE_RED);
  }
  // The atlas still has free slots, so the tiles of every zoom scale stay, and zooming never
  // allocates another atlas.
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->size(), 20u);
                      EXPECT_EQ(TiledStorage(displayList.get())->atlases().size(), atlasCount));
}

TGFX_TEST_PRIVATE(TilePoolTest, ZoomingBackReusesTheEarlierTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  auto solid = MakeSolid(4096, 4096, Color::Red());
  displayList->root()->addChild(solid);
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  auto scale = displayList->zoomScale();
  std::shared_ptr<Tile> tile = nullptr;
  TGFX_PRIVATE_ACCESS(tile = TiledPool(displayList.get())->find({0, 0, scale}));
  ASSERT_NE(tile, nullptr);

  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  // A gesture that comes back to the earlier zoom finds its tiles where it left them.
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  EXPECT_EQ(displayList->zoomScale(), scale);
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find({0, 0, scale}), tile));

  // Content that changed while the zoom was elsewhere must not come back stale.
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  solid->setColor(Color::Blue());
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find({0, 0, scale}), nullptr));
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_BLUE);
}

TGFX_TEST_PRIVATE(TilePoolTest, FullPoolEvictsEarlierScalesFirst) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(64);
  // The viewport is all that is drawn, so the content only has to cover it at every step.
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  // Submit every frame like a renderer that presents, instead of batching hundreds of frames into
  // one command buffer, which a driver may drop as a whole.
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  // Zoom through scales that are not a level's raster scale until the pool is full. Each scale
  // keeps its grid, and the fallback levels around 1.0 stay because the eviction takes the earlier
  // scales first.
  float zoomScale = 1.0f;
  for (int step = 0; step < 80; ++step) {
    zoomScale += 0.003f;
    displayList->setZoomScale(zoomScale);
    for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
      displayList->render(surface.get());
      context->flushAndSubmit();
    }
    // Every step has to settle within the frame cap, or the pool never converges.
    ASSERT_FALSE(displayList->hasContentChanged()) << step;
  }
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(
      auto pool = TiledPool(displayList.get());
      EXPECT_EQ(pool->size(), static_cast<size_t>(TiledStorage(displayList.get())->tileCapacity()));
      EXPECT_EQ(CountTilesAtScale(pool, displayList->zoomScale()), 4u);
      EXPECT_NE(pool->find({0, 0, GetTileRasterScale(1)}), nullptr);
      EXPECT_NE(pool->find({0, 0, GetTileRasterScale(2)}), nullptr));
}

TGFX_TEST_PRIVATE(TilePoolTest, DirtyRegionInvalidatesTreeTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(0);
  auto layer = MakeSolid(4096, 4096, Color::Red());
  displayList->root()->addChild(layer);
  displayList->render(surface.get());
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);

  layer->setColor(Color::Blue());
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_BLUE);
}

TGFX_TEST_PRIVATE(TilePoolTest, EditDropsTheCoarsestLevelUntilAZoomNeedsIt) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());
  // At 0.7 the viewport level is 0, so the zoom frame rasterizes the coarsest level 3 at (0, 0).
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  TileKey coarsestKey = {0, 0, GetTileRasterScale(3)};
  TileKey finerKey = {0, 0, GetTileRasterScale(2)};
  TGFX_PRIVATE_ACCESS(EXPECT_NE(TiledPool(displayList.get())->find(coarsestKey), nullptr));
  // Settle the grid and the finer levels, which never include the coarsest one.
  displayList->setMaxTilesRefinedPerFrame(2);
  displayList->render(surface.get());
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  ASSERT_FALSE(displayList->hasContentChanged());
  TGFX_PRIVATE_ACCESS(EXPECT_NE(TiledPool(displayList.get())->find(finerKey), nullptr));

  // The edit only patches what is on screen. The coarsest level is dropped rather than patched, and
  // the idle frames that rebuild the finer levels leave it out.
  auto blue = MakeSolid(100, 100, Color::Blue());
  blue->setMatrix(Matrix::MakeTrans(200, 200));
  displayList->root()->addChild(blue);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 175, 175), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 100, 100), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find(coarsestKey), nullptr);
                      EXPECT_EQ(TiledPool(displayList.get())->find(finerKey), nullptr));
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find(coarsestKey), nullptr);
                      EXPECT_NE(TiledPool(displayList.get())->find(finerKey), nullptr));

  // A zoom that needs the coarsest level rasterizes it again, with the edit in it.
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setZoomScale(0.65f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 162, 162), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
}

// After a zoom the cells without a tile at the new scale show the finest fallback that covers them,
// here the tiles of 1.0 as level 0. An edit while those holes remain patches that fallback in place
// instead of dropping it, or the cells it covers would show the background until the grid fills in.
TGFX_TEST_PRIVATE(TilePoolTest, FastModeEditPatchesTheVisibleFallback) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->setMaxTilesRefinedPerFrame(64);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  // The zoom leaves the grid of 0.7 empty, and level 0 covers the whole viewport.
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);

  auto blue = MakeSolid(100, 100, Color::Blue());
  blue->setMatrix(Matrix::MakeTrans(200, 200));
  displayList->root()->addChild(blue);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 175, 175), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 100, 100), OPAQUE_RED);
}

// While a zoom has left holes in the current scale, the cells without a tile show a fallback, and
// the coarsest level is what pass 1 rasterizes for them. An edit patches that level in place: dropping
// it would make pass 1 rasterize the whole tile again on the next frame.
TGFX_TEST_PRIVATE(TilePoolTest, EditWhileZoomingPatchesTheCoarsestLevel) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());
  // At 0.7 the grid is empty and the coarsest level 3 at (0, 0) is what the viewport shows.
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
  std::shared_ptr<Tile> coarsestTile = nullptr;
  TGFX_PRIVATE_ACCESS(coarsestTile =
                          TiledPool(displayList.get())->find({0, 0, GetTileRasterScale(3)}));
  ASSERT_NE(coarsestTile, nullptr);

  auto blue = MakeSolid(100, 100, Color::Blue());
  blue->setMatrix(Matrix::MakeTrans(200, 200));
  displayList->root()->addChild(blue);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 175, 175), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 100, 100), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(
      EXPECT_EQ(TiledPool(displayList.get())->find({0, 0, GetTileRasterScale(3)}), coarsestTile));
}

// Content smaller than the viewport only gets tiles for the cells under it. Once those cells have
// their tiles, the edit frame drops the fallback levels instead of patching them, as it does when the
// content fills the viewport.
TGFX_TEST_PRIVATE(TilePoolTest, EditDropsFallbacksWhenSmallContentIsCovered) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(64);
  displayList->root()->addChild(MakeSolid(100, 100, Color::Red()));
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  ASSERT_FALSE(displayList->hasContentChanged());
  TileKey levelKey = {0, 0, GetTileRasterScale(1)};
  TGFX_PRIVATE_ACCESS(ASSERT_NE(TiledPool(displayList.get())->find(levelKey), nullptr));

  auto blue = MakeSolid(20, 20, Color::Blue());
  blue->setMatrix(Matrix::MakeTrans(10, 10));
  displayList->root()->addChild(blue);
  displayList->render(surface.get());
  context->flushAndSubmit();
  EXPECT_EQ(ReadPixel(surface, 20, 20), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 50, 50), OPAQUE_RED);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find(levelKey), nullptr));
}

TGFX_TEST_PRIVATE(TilePoolTest, DirtyRegionDropsTilesOutsideFallbackLevels) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  // Start at a zoom that is not a tree level's scale, so the tiles it leaves behind are no fallback
  // and no cell is covered.
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  auto leftoverScale = displayList->zoomScale();
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  // At 4.0 the fallback levels are -2 to 1, so the level 3 tile is out of range and the earlier
  // scale covers the visible cells without rasterizing tree levels.
  displayList->setZoomScale(4.0f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      EXPECT_NE(pool->find({0, 0, leftoverScale}), nullptr);
                      // The tiles of the earlier scale cover every visible cell, so no tree level
                      // has been rasterized for these zooms yet.
                      EXPECT_EQ(pool->find({0, 0, GetTileRasterScale(3)}), nullptr);
                      EXPECT_EQ(pool->find({0, 0, GetTileRasterScale(1)}), nullptr));

  auto blue = MakeSolid(20, 20, Color::Blue());
  blue->setMatrix(Matrix::MakeTrans(10, 10));
  displayList->root()->addChild(blue);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 80, 80), OPAQUE_BLUE);
  // Every tile the edit reaches outside the current scale is dropped rather than patched: the
  // level outside the window, the tile left over from 0.6, and the coarsest retained level alike.
  // The zero budget leaves the grid empty, so the coarsest level is what the screen shows and the
  // same frame rasterizes it again, with the edit in it.
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(pool->find({0, 0, GetTileRasterScale(3)}), nullptr);
                      EXPECT_EQ(pool->find({0, 0, leftoverScale}), nullptr);
                      EXPECT_NE(pool->find({0, 0, GetTileRasterScale(1)}), nullptr));
}

TGFX_TEST_PRIVATE(TilePoolTest, ImmediateReservesOnlyTheGrid) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  auto surface = Surface::Make(context, 1080, 2400);
  ASSERT_NE(surface, nullptr);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_GT(Tiled(displayList.get())->treeLevelCount(), 0);
                      EXPECT_GT(TiledStorage(displayList.get())->tileCapacity(), 546));

  // Immediate keeps no fallback level, so the pool only has to hold the viewport at the current
  // zoom scale, which is one atlas for this surface.
  displayList->setTileUpdateMode(TileUpdateMode::Immediate);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(Tiled(displayList.get())->treeLevelCount(), 0);
                      EXPECT_EQ(TiledStorage(displayList.get())->tileCapacity(), 256));
  EXPECT_EQ(ReadPixel(surface, 500, 1200), OPAQUE_RED);
}

TGFX_TEST_PRIVATE(TilePoolTest, MaxTileCountCapsTheFallbackLevels) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  auto surface = Surface::Make(context, 1080, 2400);
  ASSERT_NE(surface, nullptr);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_GT(Tiled(displayList.get())->treeLevelCount(), 0));

  // One atlas leaves the viewport its tiles and no fallback level, so the pool keeps the grid only.
  displayList->setMaxTileCount(256);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(Tiled(displayList.get())->treeLevelCount(), 0);
                      EXPECT_EQ(TiledStorage(displayList.get())->tileCapacity(), 256));
  EXPECT_EQ(ReadPixel(surface, 500, 1200), OPAQUE_RED);

  // A limit below one atlas cannot cover the viewport either, so the viewport wins: the pool keeps
  // the tiles the viewport needs, which still fit in that single atlas.
  displayList->setMaxTileCount(1);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(Tiled(displayList.get())->treeLevelCount(), 0);
                      EXPECT_EQ(TiledStorage(displayList.get())->tileCapacity(), 84));
}

TGFX_TEST_PRIVATE(TilePoolTest, WholeTilePatchRecyclesBlankTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  // One layer fills the right half so the frame keeps a screen task without the left tile, and one
  // covers the top-left tile exactly.
  auto right = MakeSolid(256, 512, Color::Blue());
  right->setMatrix(Matrix::MakeTrans(256, 0));
  displayList->root()->addChild(right);
  auto leftTile = MakeSolid(256, 256, Color::Red());
  displayList->root()->addChild(leftTile);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(
      auto pool = TiledPool(displayList.get()); auto scale = displayList->zoomScale();
      EXPECT_NE(pool->find({0, 0, scale}), nullptr); EXPECT_EQ(CountTilesAtScale(pool, scale), 4u));

  // Hiding the left layer dirties exactly the tile it covered, so the patch redraws that tile whole
  // and the empty result frees the slot instead of leaving it for the eviction.
  leftTile->setVisible(false);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(pool->find({0, 0, scale}), nullptr);
                      EXPECT_EQ(CountTilesAtScale(pool, scale), 3u));
}

TGFX_TEST_PRIVATE(TilePoolTest, CoincidentZoomSharesTilesWithTheTreeLevel) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(4);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  // At 1.0 the grid is rasterized at exactly the raster scale of level 0, so its tiles are the tiles
  // of level 0: the chain finds the level complete and never draws it a second time.
  displayList->setZoomScale(1.0f);
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  std::shared_ptr<Tile> tile = nullptr;
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get()); tile = pool->find({0, 0, 1.0f});
                      EXPECT_EQ(CountTilesAtScale(pool, 1.0f), 4u);
                      EXPECT_NE(pool->find({0, 0, GetTileRasterScale(1)}), nullptr));
  ASSERT_NE(tile, nullptr);

  // A dirty region over the shared tiles patches them in place like any tile on screen, rather than
  // dropping them as a fine fallback level.
  auto blue = MakeSolid(20, 20, Color::Blue());
  blue->setMatrix(Matrix::MakeTrans(10, 10));
  displayList->root()->addChild(blue);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 20, 20), OPAQUE_BLUE);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find({0, 0, 1.0f}), tile));

  // The next zoom keeps level 0 as a fallback, which shows the same tiles without moving them.
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->find({0, 0, 1.0f}), tile));
  EXPECT_EQ(ReadPixel(surface, 300, 300), OPAQUE_RED);
}

TGFX_TEST_PRIVATE(TilePoolTest, CapacityFollowsViewport) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  // The fallback levels are what this test sizes, and only the modes that keep them reserve room.
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));

  auto surface = Surface::Make(context, 1600, 900);
  ASSERT_NE(surface, nullptr);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledStorage(displayList.get())->tileCapacity(), 512);
                      EXPECT_EQ(Tiled(displayList.get())->treeLevelCount(), MAX_TREE_LEVEL_COUNT));

  auto largeSurface = Surface::Make(context, 2560, 1440);
  ASSERT_NE(largeSurface, nullptr);
  displayList->render(largeSurface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledStorage(displayList.get())->tileCapacity(), 768);
                      EXPECT_EQ(Tiled(displayList.get())->treeLevelCount(), MAX_TREE_LEVEL_COUNT));
  EXPECT_EQ(ReadPixel(largeSurface, 2000, 1000), OPAQUE_RED);

  auto smallSurface = Surface::Make(context, 1600, 900);
  ASSERT_NE(smallSurface, nullptr);
  displayList->render(smallSurface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledStorage(displayList.get())->tileCapacity(), 512);
                      EXPECT_EQ(Tiled(displayList.get())->treeLevelCount(), MAX_TREE_LEVEL_COUNT));
}

TGFX_TEST(TilePoolTest, BlankTileSetGroupsAndRanges) {
  BlankTileSet blanks = {};
  blanks.insert({1, 1, 0.9f}, 0.9f);
  blanks.insert({-2, 3, 0.9f}, 0.9f);
  blanks.insert({-1, -1, 0.25f}, 0.9f);
  blanks.insert({5, 5, 0.25f}, 0.9f);
  EXPECT_EQ(blanks.size(), 4u);
  EXPECT_TRUE(blanks.contains({-2, 3, 0.9f}));
  EXPECT_FALSE(blanks.contains({-2, 3, 1.1f}));
  EXPECT_FALSE(blanks.contains({-1, -1, 0.125f}));

  blanks.eraseUnderRect(0.25f, Rect::MakeXYWH(-10, -10, 20, 20), 256);
  EXPECT_FALSE(blanks.contains({-1, -1, 0.25f}));
  EXPECT_TRUE(blanks.contains({5, 5, 0.25f}));
  // A range larger than the group is resolved by scanning the group instead.
  blanks.eraseUnderRect(0.9f, Rect::MakeXYWH(-1e6f, -1e6f, 2e6f, 2e6f), 256);
  EXPECT_EQ(blanks.size(), 1u);

  // Marks of several scales coexist, and a zoom change only drops the scales that are neither the
  // current one nor a level's.
  blanks.insert({0, 0, 0.7f}, 0.7f);
  blanks.insert({0, 0, 0.9f}, 0.9f);
  EXPECT_EQ(blanks.size(), 3u);
  blanks.dropStaleScales(0.9f);
  EXPECT_FALSE(blanks.contains({0, 0, 0.7f}));
  EXPECT_TRUE(blanks.contains({0, 0, 0.9f}));
  EXPECT_TRUE(blanks.contains({5, 5, 0.25f}));
  EXPECT_EQ(blanks.size(), 2u);

  // A full set drops a scale other than the current one first.
  blanks.setMaxCount(2);
  blanks.insert({9, 9, 0.0625f}, 0.9f);
  EXPECT_FALSE(blanks.contains({5, 5, 0.25f}));
  EXPECT_TRUE(blanks.contains({0, 0, 0.9f}));
  EXPECT_TRUE(blanks.contains({9, 9, 0.0625f}));
  EXPECT_EQ(blanks.size(), 2u);
  EXPECT_EQ(blanks.scales().size(), 2u);
}

TGFX_TEST_PRIVATE(TilePoolTest, BlankGridTilesTakeNoSlot) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 1024, 256);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(200, 256, Color::Red()));
  auto right = MakeSolid(200, 256, Color::Red());
  right->setMatrix(Matrix::MakeTrans(824, 0));
  displayList->root()->addChild(right);
  displayList->render(surface.get());

  // The first frame rasterizes one continuous block, so the cells are judged after a zoom change.
  displayList->setZoomScale(0.999f);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 100, 100), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 400, 100), OPAQUE_WHITE);
  TGFX_PRIVATE_ACCESS(
      EXPECT_EQ(CountTilesAtScale(TiledPool(displayList.get()), displayList->zoomScale()), 2u);
      EXPECT_EQ(TiledStorage(displayList.get())->blankTileSet()->size(), 2u);

      displayList->render(surface.get()); EXPECT_EQ(ReadPixel(surface, 400, 100), OPAQUE_WHITE);

      // New content in a blank cell must show up, so the edit has to clear the mark.
      auto blue = MakeSolid(100, 100, Color::Blue());
      blue->setMatrix(Matrix::MakeTrans(300, 0)); displayList->root()->addChild(blue);
      displayList->render(surface.get()); EXPECT_EQ(ReadPixel(surface, 350, 50), OPAQUE_BLUE);
      EXPECT_EQ(ReadPixel(surface, 600, 100), OPAQUE_WHITE);
      TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledStorage(displayList.get())->blankTileSet()->size(), 1u));)
}

TGFX_TEST_PRIVATE(TilePoolTest, BlankTreeTilesCoverViewport) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(100, 4096, Color::Red()));
  auto far = MakeSolid(100, 4096, Color::Red());
  far->setMatrix(Matrix::MakeTrans(8000, 0));
  displayList->root()->addChild(far);
  // Start at a zoom that is not a tree level's scale, so the tiles it leaves behind cannot serve as
  // a fallback.
  displayList->setZoomScale(0.6f);
  displayList->render(surface.get());
  displayList->render(surface.get());

  // At 0.7 the coarsest level 3 rasterizes at 1/8, so its tile x = 2 covers 4096..6144 in layer
  // space, which holds nothing.
  displayList->setZoomScale(0.7f);
  displayList->setContentOffset(-4200 * 0.7f, 0);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 256, 256), OPAQUE_WHITE);
  TGFX_PRIVATE_ACCESS(
      EXPECT_EQ(CountLevelTiles(TiledPool(displayList.get()), displayList->zoomScale()), 0u);

      displayList->render(surface.get()); EXPECT_EQ(ReadPixel(surface, 256, 256), OPAQUE_WHITE);)
}

TGFX_TEST_PRIVATE(TilePoolTest, MovingViewportRefinesCoarseLevelsFirst) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 1024, 1024);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(4);
  displayList->root()->addChild(MakeSolid(20000, 20000, Color::Red()));
  displayList->render(surface.get());

  // The zoom frame rasterizes the single level 3 tile over the viewport, then spends the budget on
  // the 4 level 2 tiles below it while grid tiles wait for the viewport to stop.
  displayList->setZoomScale(0.7f);
  displayList->render(surface.get());

  // The next moving frame refines one more level without skipping any.
  displayList->setContentOffset(-1, 0);
  displayList->render(surface.get());
  EXPECT_EQ(ReadPixel(surface, 500, 500), OPAQUE_RED);

  // Once the viewport stops, the budget goes to grid tiles at the exact zoom scale. Whether one
  // tile is kept for the coarse fallback levels is a policy switch, so only the total is fixed.
  displayList->render(surface.get());
  for (int i = 0; i < 100 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  EXPECT_EQ(ReadPixel(surface, 10, 1000), OPAQUE_RED);
}
namespace {
// Sets the negligible blur switch for its lifetime and restores the previous value afterwards, so
// an early return cannot leak the setting into later tests.
class SkipNegligibleBlurScope {
 public:
  explicit SkipNegligibleBlurScope(bool enabled)
      : previous(BackgroundHandler::IsSkippingNegligibleBlur()) {
    BackgroundHandler::SetSkippingNegligibleBlur(enabled);
  }

  ~SkipNegligibleBlurScope() {
    BackgroundHandler::SetSkippingNegligibleBlur(previous);
  }

 private:
  bool previous = true;
};

struct SkipRun {
  std::vector<uint8_t> pixels = {};
};

// Renders `count` small panels with a background blur over a striped backdrop at the given zoom.
// The first render of a fresh display list is measured, after an identical throwaway render has
// filled the texture pools.
SkipRun RenderPanels(Context* context, float zoom, float sigma, int count, bool skip,
                     float stripePeriod = 16.0f, float origin = 150.0f) {
  SkipNegligibleBlurScope skipScope(skip);
  auto size = 512;
  auto surface = Surface::Make(context, size, size);
  SkipRun run = {};
  for (int pass = 0; pass < 2; ++pass) {
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(RenderMode::Tiled);
    displayList->setTileUpdateMode(TileUpdateMode::Smooth);
    displayList->setBackgroundColor(Color::Black());
    auto root = displayList->root();
    root->addChild(MakeSolid(8192, 8192, Color::Black()));
    for (int i = 0; i < static_cast<int>(8192.0f / stripePeriod); ++i) {
      auto stripe = MakeSolid(stripePeriod / 2, 8192, Color::White());
      stripe->setMatrix(Matrix::MakeTrans(static_cast<float>(i) * stripePeriod, 0));
      root->addChild(stripe);
    }
    auto makePanel = [&](float x, float y, float w, float h, float blur) {
      auto shape = ShapeLayer::Make();
      Path path = {};
      path.addRect(Rect::MakeWH(w, h));
      shape->setPath(path);
      shape->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 2)));
      shape->setMatrix(Matrix::MakeTrans(x, y));
      shape->setLayerStyles({BackgroundBlurStyle::Make(blur, blur)});
      auto group = Layer::Make();
      group->addChild(shape);
      return group;
    };
    for (int i = 0; i < count; ++i) {
      root->addChild(makePanel(origin + static_cast<float>((i % 10) * 160),
                               origin + static_cast<float>((i / 10) * 160), 100, 100, sigma));
    }
    displayList->setZoomScale(zoom);
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  auto info = ImageInfo::Make(size, size, ColorType::RGBA_8888, AlphaType::Premultiplied);
  run.pixels.resize(static_cast<size_t>(size * size * 4));
  EXPECT_TRUE(surface->readPixels(info, run.pixels.data(), 0, 0));
  return run;
}

int MaxDifference(const SkipRun& a, const SkipRun& b) {
  int maxDiff = 0;
  for (size_t i = 0; i < a.pixels.size(); ++i) {
    maxDiff =
        std::max(maxDiff, std::abs(static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i])));
  }
  return maxDiff;
}
}  // namespace

TGFX_TEST(TilePoolTest, SkippingNegligibleBackgroundBlurKeepsThePicture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  // sigma 4 at zoom 0.05 is 0.2 pixels of the tile, below the 0.4 threshold.
  auto on = RenderPanels(context, 0.05f, 4.0f, 40, true);
  auto off = RenderPanels(context, 0.05f, 4.0f, 40, false);
  // Every style in the frame is below the threshold, so the capture is elided; the picture changes by
  // at most a few levels of 255. The fine stripes average out at this zoom, so even a lost blur
  // stays within that bound; the pixel boundary test below is the strict check.
  EXPECT_LE(MaxDifference(on, off), 4);
}

// With hard edges in the backdrop and panels sitting on whole pixels, nothing but the blur differs.
// A panel on a half pixel also changes by the sub-pixel shift the snapshot picked up, which the
// shortcut removes together with the blur.
TGFX_TEST(TilePoolTest, SkippingNegligibleBackgroundBlurIsExactOnPixelBoundaries) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  // Panels at multiples of 160 world units are whole pixels at zoom 0.05.
  auto on = RenderPanels(context, 0.05f, 4.0f, 40, true, 400.0f, 160.0f);
  auto off = RenderPanels(context, 0.05f, 4.0f, 40, false, 400.0f, 160.0f);
  EXPECT_EQ(MaxDifference(on, off), 0);
}

TGFX_TEST(TilePoolTest, BackgroundBlurAboveTheThresholdIsNotSkipped) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  // sigma 16 at zoom 0.05 is 0.8 pixels of the tile: it must be drawn whether or not skipping is on.
  // The hard-edged backdrop makes the blur visible, so a blur lost on both paths is caught too.
  auto on = RenderPanels(context, 0.05f, 16.0f, 40, true, 400.0f, 160.0f);
  auto off = RenderPanels(context, 0.05f, 16.0f, 40, false, 400.0f, 160.0f);
  auto none = RenderPanels(context, 0.05f, 0.0f, 40, false, 400.0f, 160.0f);
  EXPECT_EQ(MaxDifference(on, off), 0);
  EXPECT_GE(MaxDifference(off, none), 32);
}

TGFX_TEST(TilePoolTest, BackgroundBlurAtTheThresholdBoundary) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto style = BackgroundBlurStyle::Make(6.0f, 2.0f);
  // The larger of the two blurs decides: 6 * 0.0666 = 0.3996 is still negligible, a hair more
  // is not.
  EXPECT_TRUE(BackgroundHandler::IsNegligibleBackgroundStyle(style.get(), 0.0666f));
  EXPECT_FALSE(BackgroundHandler::IsNegligibleBackgroundStyle(style.get(), 0.0667f));
  EXPECT_FALSE(BackgroundHandler::IsNegligibleBackgroundStyle(nullptr, 0.0666f));
  // A style without any blur keeps the path it always had.
  auto none = BackgroundBlurStyle::Make(0.0f, 0.0f);
  EXPECT_FALSE(BackgroundHandler::IsNegligibleBackgroundStyle(none.get(), 0.05f));
  SkipNegligibleBlurScope disabled(false);
  EXPECT_FALSE(BackgroundHandler::IsNegligibleBackgroundStyle(style.get(), 0.0666f));
}

// The root is drawn without its own alpha, visibility or matrix, so setting them must not make
// the capture skip the background styles below it.
TGFX_TEST(TilePoolTest, RootPropertiesDoNotSkipBackgroundCapture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto render = [&](float rootAlpha, bool rootVisible, float rootScale) {
    auto surface = Surface::Make(context, 256, 256);
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(RenderMode::Tiled);
    displayList->setBackgroundColor(Color::Black());
    auto root = displayList->root();
    for (int i = 0; i < 13; ++i) {
      auto stripe = MakeSolid(10, 256, Color::White());
      stripe->setMatrix(Matrix::MakeTrans(static_cast<float>(i * 20), 0));
      root->addChild(stripe);
    }
    auto panel = ShapeLayer::Make();
    Path path = {};
    path.addRect(Rect::MakeXYWH(48, 48, 160, 160));
    panel->setPath(path);
    panel->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 40)));
    panel->setLayerStyles({BackgroundBlurStyle::Make(8, 8)});
    root->addChild(panel);
    root->setAlpha(rootAlpha);
    root->setVisible(rootVisible);
    root->setMatrix(Matrix::MakeScale(rootScale));
    displayList->render(surface.get());
    SkipRun run = {};
    auto info = ImageInfo::Make(256, 256, ColorType::RGBA_8888, AlphaType::Premultiplied);
    run.pixels.resize(static_cast<size_t>(256 * 256 * 4));
    EXPECT_TRUE(surface->readPixels(info, run.pixels.data(), 0, 0));
    return run;
  };
  auto normal = render(1.0f, true, 1.0f);
  EXPECT_EQ(MaxDifference(normal, render(0.0f, true, 1.0f)), 0);
  EXPECT_EQ(MaxDifference(normal, render(1.0f, false, 1.0f)), 0);
  EXPECT_EQ(MaxDifference(normal, render(1.0f, true, 0.01f)), 0);
}

// A layer with group opacity draws into an offscreen seeded from the tile atlas. The seed has to
// line up with the content drawn on top of it, or a blend that reads the destination shifts the
// edge of a tile whose boundary falls between pixels.
TGFX_TEST(TilePoolTest, PassThroughSeedMatchesDirectRendering) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto oldGroupOpacity = Layer::DefaultAllowsGroupOpacity();
  Layer::SetDefaultAllowsGroupOpacity(true);
  auto render = [&](RenderMode mode) {
    auto surface = Surface::Make(context, 300, 300);
    auto displayList = std::make_unique<DisplayList>();
    auto background = MakeSolid(300, 300, Color::FromRGBA(0, 100, 200, 255));
    displayList->root()->addChild(background);
    auto container = Layer::Make();
    container->setAlpha(0.9f);
    auto child = ShapeLayer::Make();
    Path path = {};
    path.addRect(Rect::MakeXYWH(75, 75, 150, 150));
    child->setPath(path);
    child->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 0, 0, 200)));
    child->setBlendMode(BlendMode::Exclusion);
    container->addChild(child);
    displayList->root()->addChild(container);
    displayList->setRenderMode(mode);
    if (mode == RenderMode::Tiled) {
      displayList->render(surface.get());
    }
    // At zoom 1.5 the tile boundaries fall between pixels.
    displayList->setZoomScale(1.5f);
    displayList->setContentOffset(-100, -100);
    displayList->render(surface.get());
    SkipRun run = {};
    auto info = ImageInfo::Make(300, 300, ColorType::RGBA_8888, AlphaType::Premultiplied);
    run.pixels.resize(300u * 300u * 4u);
    EXPECT_TRUE(surface->readPixels(info, run.pixels.data(), 0, 0));
    return run;
  };
  auto tiled = render(RenderMode::Tiled);
  auto direct = render(RenderMode::Direct);
  Layer::SetDefaultAllowsGroupOpacity(oldGroupOpacity);
  EXPECT_EQ(MaxDifference(tiled, direct), 0);
}

TGFX_TEST(TilePoolTest, FallbackLevelCountFollowsTheBudget) {
  // Covering the viewport with the levels L to L+k takes 1 + 1/4 + ... of the tiles of L.
  EXPECT_FLOAT_EQ(TreeLevelCoverageFactor(1), 1.0f);
  EXPECT_FLOAT_EQ(TreeLevelCoverageFactor(2), 1.25f);
  EXPECT_FLOAT_EQ(TreeLevelCoverageFactor(3), 1.3125f);
  EXPECT_FLOAT_EQ(TreeLevelCoverageFactor(4), 1.328125f);
  EXPECT_FLOAT_EQ(TreeLevelCoverageFactor(0), 0.0f);

  // A typical viewport fits all four levels: 512 slots, 54 grid tiles, 150 tiles per level.
  EXPECT_EQ(ComputeTreeLevelCount(512, 54, 150), 4);
  EXPECT_EQ(ComputeTreeLevelCount(256, 16, 36), 4);
  // A capped pool drops levels from the coarsest end: 9000x9000 needs 8532 slots for four levels,
  // 8106 for two and 8192 is available.
  EXPECT_EQ(ComputeTreeLevelCount(8192, 1444, 5329), 2);
  // 10240x10240 cannot even hold the finest level next to the grid, so the frame rasterizes cells
  // as it goes instead of keeping a fallback.
  EXPECT_EQ(ComputeTreeLevelCount(8192, 1764, 6724), 0);
  EXPECT_EQ(ComputeTreeLevelCount(100, 120, 10), 0);
}

TGFX_TEST_PRIVATE(TilePoolTest, TileTimeBudgetCutsAFrameShort) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 1024, 1024);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(16);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->render(surface.get());

  // A budget far below one tile expires as soon as the frame drew a block of cells, so the blocks
  // that follow are left to the frames after it.
  displayList->setTileTimeBudget(-1.0f);
  EXPECT_FLOAT_EQ(displayList->tileTimeBudget(), 0.0f);
  displayList->setTileTimeBudget(1.0f);
  EXPECT_FLOAT_EQ(displayList->tileTimeBudget(), 1.0f);
  displayList->setZoomScale(0.7f);
  // A moving viewport only prepares the fallback levels; the grid is rasterized once it stops.
  displayList->render(surface.get());
  context->flushAndSubmit();
  displayList->render(surface.get());
  context->flushAndSubmit();
  EXPECT_TRUE(displayList->hasContentChanged());
  TGFX_PRIVATE_ACCESS(
      auto pool = TiledPool(displayList.get()); auto scale = displayList->zoomScale();
      // Dropped tasks recycle their tiles, so the cut frame leaves only what it drew.
      EXPECT_LT(CountDrawnTilesAtScale(pool, scale), 16u);
      EXPECT_EQ(CountDrawnTilesAtScale(pool, scale), CountTilesAtScale(pool, scale)));

  // The frames that follow finish what the cut one left.
  displayList->setTileTimeBudget(0.0f);
  for (int i = 0; i < 20 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  TGFX_PRIVATE_ACCESS(auto filledPool = TiledPool(displayList.get());
                      auto filledScale = displayList->zoomScale();
                      EXPECT_EQ(CountDrawnTilesAtScale(filledPool, filledScale), 16u);
                      EXPECT_EQ(CountTilesAtScale(filledPool, filledScale), 16u));
}

TGFX_TEST_PRIVATE(TilePoolTest, StarvedBaseTasksStillAdvance) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->setMaxTilesRefinedPerFrame(16);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->setZoomScale(1.0f);
  displayList->render(surface.get());

  // A budget below the measured base cost drops base tasks every frame. Moving the viewport keeps
  // Pass1 selecting them, so they must eventually be forced instead of spinning forever.
  displayList->setTileTimeBudget(1.0f);
  displayList->setZoomScale(0.7f);
  for (int i = 0; i < 10; i++) {
    displayList->setContentOffset(-static_cast<float>(i), 0);
    displayList->render(surface.get());
  }
  TGFX_PRIVATE_ACCESS(auto zoom = displayList->zoomScale();
                      auto level = GetTileLevel(zoom) + FallbackLevelCount(*displayList) - 1;
                      auto pool = TiledPool(displayList.get());
                      EXPECT_GT(CountDrawnTilesAtScale(pool, GetTileRasterScale(level)), 0u));
}

TGFX_TEST_PRIVATE(TilePoolTest, MinFallbackScaleCapsTheCoarsestLevel) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(4);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));

  // No limit keeps every level the pool can hold, and a non-positive scale removes the limit.
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(MaxTreeLevel(*displayList), std::numeric_limits<int>::max()));
  displayList->setMinFallbackScale(-1.0f);
  EXPECT_FLOAT_EQ(displayList->minFallbackScale(), 0.0f);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(MaxTreeLevel(*displayList), std::numeric_limits<int>::max()));

  // Non-finite input removes the limit, while a small positive scale is kept instead of being
  // rounded to zero.
  displayList->setMinFallbackScale(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FLOAT_EQ(displayList->minFallbackScale(), 0.0f);
  displayList->setMinFallbackScale(1.0f / 8192.0f);
  EXPECT_FLOAT_EQ(displayList->minFallbackScale(), 1.0f / 8192.0f);

  // The scale is stored at the zoom precision, so it reads back the value it was given.
  displayList->setMinFallbackScale(1.0f / 8.0f);
  EXPECT_FLOAT_EQ(displayList->minFallbackScale(), 1.0f / 8.0f);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(MaxTreeLevel(*displayList), 3));

  // A zoom whose own level sits at the limit keeps the one level it is on.
  displayList->setZoomScale(1.0f / 8.0f);
  displayList->render(surface.get());
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(FallbackLevelCount(*displayList), 1));

  // A zoom coarser than the limit reaches no level at all, so the frame rasterizes its cells as it
  // goes instead of keeping a fallback, and no tile of a coarser level is kept.
  displayList->setZoomScale(1.0f / 32.0f);
  displayList->render(surface.get());
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(FallbackLevelCount(*displayList), 0));
  for (int i = 0; i < 200 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      auto coarsest = CoarsestLevelTile(pool, displayList->zoomScale());
                      EXPECT_GE(coarsest, 0); EXPECT_LE(coarsest, 3));
}

TGFX_TEST_PRIVATE(TilePoolTest, BudgetWithBackgroundStyleDrawsOptionalTiles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(16);
  displayList->setBackgroundColor(Color::Black());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::White()));
  auto panel = ShapeLayer::Make();
  Path path = {};
  path.addRect(Rect::MakeWH(200, 200));
  panel->setPath(path);
  panel->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 2)));
  panel->setMatrix(Matrix::MakeTrans(100, 100));
  panel->setLayerStyles({BackgroundBlurStyle::Make(8, 8)});
  displayList->root()->addChild(panel);
  displayList->setTileTimeBudget(100000.0f);
  displayList->setZoomScale(1.0f);
  for (int i = 0; i < 200 && displayList->hasContentChanged(); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  EXPECT_FALSE(displayList->hasContentChanged());
  EXPECT_EQ(ReadPixel(surface, 10, 10), OPAQUE_WHITE);
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      auto scale = displayList->zoomScale();
                      EXPECT_GT(CountDrawnTilesAtScale(pool, scale), 0u));
}

TGFX_TEST_PRIVATE(TilePoolTest, ReplayTasksDoNotSpinAtZeroZoom) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  displayList->setZoomScale(1.0f);
  displayList->render(surface.get());
  context->flushAndSubmit();
  TGFX_PRIVATE_ACCESS(
      auto scale = displayList->zoomScale();
      auto tile = TiledPool(displayList.get())->find({0, 0, scale}); ASSERT_NE(tile, nullptr);
      Tiled(displayList.get())->drawExecutor.pendingReplayTasks.push_back({tile, scale}););
  displayList->setZoomScale(0.0f);
  displayList->render(surface.get());
  EXPECT_FALSE(displayList->hasContentChanged());
}

TGFX_TEST_PRIVATE(TilePoolTest, PerspectiveMatrixThroughSetMatrixIsNotAffine) {
  auto layer = Layer::Make();
  layer->setMatrix(Matrix::MakeAll(1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.001f, 0.0f, 1.0f));
  TGFX_PRIVATE_ACCESS(EXPECT_FALSE(layer->bitFields.matrix3DIsAffine));
  layer->setMatrix(Matrix::MakeTrans(10.0f, 10.0f));
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(layer->bitFields.matrix3DIsAffine));
}

TGFX_TEST_PRIVATE(TilePoolTest, PerspectiveLayerWithBackgroundStyleRendersInTiledMode) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 512, 512);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(16);
  displayList->setBackgroundColor(Color::White());
  displayList->root()->addChild(MakeSolid(4096, 4096, Color::Red()));
  auto panel = ShapeLayer::Make();
  Path path = {};
  path.addRect(Rect::MakeWH(200, 200));
  panel->setPath(path);
  panel->setFillStyle(ShapeStyle::Make(Color::FromRGBA(0, 0, 0, 2)));
  panel->setMatrix(Matrix::MakeAll(1.0f, 0.0f, 100.0f, 0.0f, 1.0f, 100.0f, 0.001f, 0.0f, 1.0f));
  panel->setLayerStyles({BackgroundBlurStyle::Make(8, 8)});
  displayList->root()->addChild(panel);
  displayList->setZoomScale(1.0f);
  for (int i = 0; i < 200 && (i == 0 || displayList->hasContentChanged()); ++i) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  TGFX_PRIVATE_ACCESS(auto pool = TiledPool(displayList.get());
                      auto scale = displayList->zoomScale();
                      EXPECT_GT(CountDrawnTilesAtScale(pool, scale), 0u));
}

TGFX_TEST_PRIVATE(TilePoolTest, HugeZoomFallbackTilesFillViewportWithoutGaps) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const int width = 1024;
  const int height = 768;
  auto surface = Surface::Make(context, width, height);
  ASSERT_NE(surface, nullptr);
  const auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
  constexpr uint32_t OPAQUE_DARK = 0xFF171717u;
  struct Case {
    float origin = 0.0f;
    int maxTilesRefinedPerFrame = 5;
    float tileTimeBudget = 8000.0f;
    float startZoom = 242.5f;
    int stepCount = 21;
  };
  const Case cases[] = {
      {30000.0f, 5, 8000.0f, 242.5f, 21},
      {60000.0f, 0, 0.0f, 250.0f, 25},
  };
  for (const auto& testCase : cases) {
    auto displayList = std::make_unique<DisplayList>();
    displayList->setRenderMode(RenderMode::Tiled);
    displayList->setTileUpdateMode(TileUpdateMode::Smooth);
    displayList->setMaxTilesRefinedPerFrame(testCase.maxTilesRefinedPerFrame);
    displayList->setTileTimeBudget(testCase.tileTimeBudget);
    displayList->setZoomScalePrecision(1000);
    displayList->setMinFallbackScale(1.0f / 32.0f);
    displayList->setBackgroundColor(Color::White());
    auto shape = ShapeLayer::Make();
    Path path = {};
    path.addRect(Rect::MakeWH(400, 800));
    shape->setPath(path);
    shape->setFillStyle(ShapeStyle::Make(Color::FromRGBA(23, 23, 23, 255)));
    shape->setMatrix(Matrix::MakeTrans(testCase.origin, testCase.origin));
    displayList->root()->addChild(shape);
    for (int step = 0; step <= testCase.stepCount; ++step) {
      const auto zoom = testCase.startZoom + static_cast<float>(step) * 0.5f;
      displayList->setZoomScale(zoom);
      displayList->setContentOffset(512.0f - (testCase.origin + 200.0f) * zoom,
                                    384.0f - (testCase.origin + 400.0f) * zoom);
      for (int frame = 0; frame < 4; ++frame) {
        surface->getCanvas()->drawColor(Color::Green());
        displayList->render(surface.get());
        context->flushAndSubmit();
        EXPECT_TRUE(surface->readPixels(info, pixels.data()));
        size_t uncovered = 0;
        for (auto pixel : pixels) {
          if (pixel != OPAQUE_DARK) {
            uncovered++;
          }
        }
        EXPECT_EQ(uncovered, 0u) << "origin=" << testCase.origin << " zoom=" << zoom
                                 << " frame=" << frame;
      }
    }
  }
}

TGFX_TEST_PRIVATE(TilePoolTest, FallbackKeepsPartitionedColorBoundaries) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const int width = 512;
  const int height = 512;
  auto surface = Surface::Make(context, width, height);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->setBackgroundColor(Color::White());
  auto topLeft = MakeSolid(256, 256, Color::Red());
  auto topRight = MakeSolid(256, 256, Color::Blue());
  topRight->setMatrix(Matrix::MakeTrans(256, 0));
  auto bottomLeft = MakeSolid(256, 256, Color::Green());
  bottomLeft->setMatrix(Matrix::MakeTrans(0, 256));
  auto bottomRight = MakeSolid(256, 256, Color::FromRGBA(255, 255, 0, 255));
  bottomRight->setMatrix(Matrix::MakeTrans(256, 256));
  displayList->root()->addChild(topLeft);
  displayList->root()->addChild(topRight);
  displayList->root()->addChild(bottomLeft);
  displayList->root()->addChild(bottomRight);
  displayList->setZoomScale(0.9f);
  displayList->render(surface.get());
  context->flushAndSubmit();

  displayList->setZoomScale(1.5f);
  displayList->render(surface.get());
  context->flushAndSubmit();
  constexpr uint32_t OPAQUE_GREEN = 0xFF00FF00u;
  constexpr uint32_t OPAQUE_YELLOW = 0xFF00FFFFu;
  // The quadrant boundary lands at 384 in surface pixels; sample away from the linear filtering
  // transition and across the fallback tile boundary at 426.67.
  EXPECT_EQ(ReadPixel(surface, 378, 100), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 390, 100), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 100, 378), OPAQUE_RED);
  EXPECT_EQ(ReadPixel(surface, 100, 390), OPAQUE_GREEN);
  EXPECT_EQ(ReadPixel(surface, 450, 100), OPAQUE_BLUE);
  EXPECT_EQ(ReadPixel(surface, 100, 450), OPAQUE_GREEN);
  EXPECT_EQ(ReadPixel(surface, 450, 450), OPAQUE_YELLOW);
}

TGFX_TEST_PRIVATE(TilePoolTest, ViewportEdgesStayCoveredAcrossFloatBoundary) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const int width = 1024;
  const int height = 1024;
  auto surface = Surface::Make(context, width, height);
  ASSERT_NE(surface, nullptr);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setMaxTilesRefinedPerFrame(5);
  displayList->setTileTimeBudget(8000.0f);
  displayList->setZoomScalePrecision(1000);
  displayList->setBackgroundColor(Color::White());
  auto shape = ShapeLayer::Make();
  Path path = {};
  path.addRect(Rect::MakeWH(400, 800));
  shape->setPath(path);
  shape->setFillStyle(ShapeStyle::Make(Color::FromRGBA(23, 23, 23, 255)));
  shape->setMatrix(Matrix::MakeTrans(32700, 32700));
  displayList->root()->addChild(shape);
  displayList->setZoomScale(512.0f);
  displayList->setContentOffset(-16777213.0f, -16777213.0f);
  for (int frame = 0; frame < 4; ++frame) {
    displayList->render(surface.get());
    context->flushAndSubmit();
  }
  constexpr uint32_t OPAQUE_DARK = 0xFF171717u;
  EXPECT_EQ(ReadPixel(surface, 0, 0), OPAQUE_DARK);
  EXPECT_EQ(ReadPixel(surface, width - 1, height / 2), OPAQUE_DARK);
  EXPECT_EQ(ReadPixel(surface, width / 2, height - 1), OPAQUE_DARK);
  EXPECT_EQ(ReadPixel(surface, width - 1, height - 1), OPAQUE_DARK);
}

}  // namespace tgfx
