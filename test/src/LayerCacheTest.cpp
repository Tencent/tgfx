/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "core/images/TextureImage.h"
#include "gpu/ProxyProvider.h"
#include "layers/DrawArgs.h"
#include "layers/SubtreeCache.h"
#include "layers/TilePool.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/RenderFlags.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ImageLayer.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/SolidLayer.h"
#include "tgfx/layers/VectorLayer.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/DropShadowFilter.h"
#include "tgfx/layers/layerstyles/BackgroundBlurStyle.h"
#include "tgfx/layers/layerstyles/DropShadowStyle.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/layerstyles/InnerShadowStyle.h"
#include "tgfx/layers/layerstyles/NoiseStyle.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/Rectangle.h"
#include "tgfx/layers/vectors/SolidColor.h"
#include "utils/TestUtils.h"
#include "utils/TiledTestUtils.h"

namespace tgfx {

TGFX_TEST_PRIVATE(LayerCacheTest, LayerCache) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);

  // Test default value is 0 (cache disabled)
  EXPECT_EQ(displayList->subtreeCacheMaxSize(), 0);

  // Test setting subtreeCacheMaxSize
  displayList->setSubtreeCacheMaxSize(2048);
  EXPECT_EQ(displayList->subtreeCacheMaxSize(), 2048);

  // Test negative value is clamped to 0
  displayList->setSubtreeCacheMaxSize(-1);
  EXPECT_EQ(displayList->subtreeCacheMaxSize(), 0);

  // Enable cache
  displayList->setSubtreeCacheMaxSize(2048);

  // Create a parent layer with child (cache requires children/styles/filters)
  auto parent = Layer::Make();
  parent->setName("parent");
  parent->setMatrix(Matrix::MakeTrans(20, 20));

  auto child = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(50, 50));
  child->setPath(path);
  child->setFillStyle(ShapeStyle::Make(Color::Red()));
  parent->addChild(child);

  displayList->root()->addChild(parent);
  // Disable passThroughBackground to allow caching (root layer has passThroughBackground=true by default)
  displayList->root()->setPassThroughBackground(false);

  // First render - the subtree is not static yet
  displayList->render(surface.get());
  auto root = displayList->root();
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - creates subtreeCache
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));
  int expectedLongEdge = 64;
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache->hasCache(context, expectedLongEdge)));
}

TGFX_TEST_PRIVATE(LayerCacheTest, LayerCacheInvalidation) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setSubtreeCacheMaxSize(2048);

  auto parent = Layer::Make();
  parent->setMatrix(Matrix::MakeTrans(20, 20));

  auto child = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(50, 50));
  child->setPath(path);
  child->setFillStyle(ShapeStyle::Make(Color::Green()));
  parent->addChild(child);

  auto root = displayList->root();
  root->addChild(parent);
  // Disable passThroughBackground to allow caching (root layer has passThroughBackground=true by default)
  root->setPassThroughBackground(false);

  // First render - the subtree is not static yet
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - creates subtreeCache
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // Adding a new child - should invalidate root's cache
  auto newChild = ShapeLayer::Make();
  Path newPath;
  newPath.addRect(Rect::MakeWH(20, 20));
  newChild->setPath(newPath);
  newChild->setMatrix(Matrix::MakeTrans(60, 0));
  newChild->setFillStyle(ShapeStyle::Make(Color::FromRGBA(255, 255, 0, 255)));
  parent->addChild(newChild);

  // Cache should be invalidated after adding child
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // First render after modification - the subtree is not static yet
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - creates subtreeCache again
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // Modifying child transform - should invalidate cache
  child->setMatrix(Matrix::MakeTrans(10, 10));
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Render twice to recreate cache
  displayList->render(surface.get());
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(LayerCacheTest, DisableCacheSkipsSubtreePreparation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 64, 64);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  auto group = Layer::Make();
  group->setPassThroughBackground(false);
  auto child = SolidLayer::Make();
  child->setWidth(64);
  child->setHeight(64);
  child->setColor(Color::Red());
  group->addChild(child);
  list.root()->addChild(group);
  list.render(surface.get());

  auto canvas = surface->getCanvas();
  DrawArgs args(context);
  args.subtreeCacheMaxSize = 2048;
  args.renderFlags = RenderFlags::DisableCache;
  group->drawLayer(args, canvas, 1.0f, BlendMode::SrcOver);
  EXPECT_EQ(group->subtreeCache, nullptr);

  args.renderFlags = 0;
  group->drawLayer(args, canvas, 1.0f, BlendMode::SrcOver);
  ASSERT_NE(group->subtreeCache, nullptr);
  ASSERT_TRUE(group->subtreeCache->hasCache(context, 64));

  args.renderFlags = RenderFlags::DisableCache;
  args.subtreeCacheMaxSize = 128;
  group->drawLayer(args, canvas, 1.0f, BlendMode::SrcOver);
  ASSERT_NE(group->subtreeCache, nullptr);
  EXPECT_EQ(group->subtreeCache->maxSize(), 2048);
  EXPECT_TRUE(group->subtreeCache->hasCache(context, 64));
}

TGFX_TEST(LayerCacheTest, RestoredSubtreeReusesTexture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 96, 96);
  auto source = Surface::Make(context, 32, 64);
  ASSERT_NE(surface, nullptr);
  ASSERT_NE(source, nullptr);
  source->getCanvas()->clear(Color::Red());
  auto red = source->makeImageSnapshot();
  source->getCanvas()->clear(Color::Blue());
  auto blue = source->makeImageSnapshot();
  ASSERT_NE(red, nullptr);
  ASSERT_NE(blue, nullptr);

  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  auto root = list.root();
  root->setPassThroughBackground(false);
  root->setFilters({BlurFilter::Make(2, 2)});
  auto fixed = Layer::Make();
  fixed->setPassThroughBackground(false);
  auto left = SolidLayer::Make();
  left->setWidth(32);
  left->setHeight(64);
  left->setColor(Color::Green());
  fixed->addChild(left);
  root->addChild(fixed);
  auto right = ImageLayer::Make();
  right->setMatrix(Matrix::MakeTrans(32, 0));
  root->addChild(right);

  auto render = [&]() -> std::shared_ptr<TextureView> {
    list.render(surface.get());
    context->flushAndSubmit();
    auto cache = root->subtreeCache.get();
    if (!cache || cache->cacheEntries.size() != 1) {
      return nullptr;
    }
    const auto& key = cache->cacheEntries.begin()->second.textureKey;
    auto proxy = context->proxyProvider()->findOrWrapTextureProxy(key);
    return proxy ? proxy->getTextureView() : nullptr;
  };
  right->setImage(red);
  EXPECT_EQ(render(), nullptr);
  auto first = render();
  ASSERT_NE(first, nullptr);
  EXPECT_GT(surface->getColor(48, 32).red, 0.95f);
  right->setImage(blue);
  EXPECT_EQ(render(), nullptr);
  // The unchanged branch now has its own cache, unlike when the parent was first recorded.
  ASSERT_NE(fixed->subtreeCache, nullptr);
  EXPECT_TRUE(fixed->subtreeCache->hasCache(context, 64));
  auto other = render();
  ASSERT_NE(other, nullptr);
  EXPECT_NE(first, other);
  EXPECT_GT(surface->getColor(48, 32).blue, 0.95f);
  right->setImage(red);
  EXPECT_EQ(render(), nullptr);
  EXPECT_EQ(render(), first);
  EXPECT_GT(surface->getColor(48, 32).red, 0.95f);
}

TGFX_TEST(LayerCacheTest, SingleImagePreservesTextureKey) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 64, 64);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  list.root()->setPassThroughBackground(false);
  auto layer = ImageLayer::Make();
  list.root()->addChild(layer);
  auto image = Image::MakeFrom(Bitmap(64, 64, false, false))->makeMipmapped(true);
  ASSERT_NE(image, nullptr);
  auto key = image->getImageKey();
  auto texture = image->makeTextureImage(context);
  ASSERT_NE(texture, nullptr);
  auto original = context->proxyProvider()->findProxy(key);
  ASSERT_NE(original, nullptr);
  for (const auto& input : {image, texture}) {
    layer->setImage(input);
    list.render(surface.get());
    list.render(surface.get());
    context->flushAndSubmit();
    EXPECT_EQ(context->proxyProvider()->findProxy(key), original);
    ASSERT_NE(list.root()->subtreeCache, nullptr);
    EXPECT_TRUE(list.root()->subtreeCache->hasCache(context, 64));
  }
}

TGFX_TEST(LayerCacheTest, UnkeyedSnapshotDrawsWithoutCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = Surface::Make(context, 64, 64);
  auto surface = Surface::Make(context, 64, 64);
  ASSERT_NE(source, nullptr);
  ASSERT_NE(surface, nullptr);
  source->getCanvas()->clear(Color::Red());
  auto image = std::static_pointer_cast<TextureImage>(source->makeImageSnapshot());
  ASSERT_NE(image, nullptr);
  auto proxy = image->getTextureProxy();
  ASSERT_TRUE(proxy->getUniqueKey().empty());
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  list.root()->setPassThroughBackground(false);
  auto layer = ImageLayer::Make();
  layer->setImage(image);
  list.root()->addChild(layer);
  list.render(surface.get());
  list.render(surface.get());
  context->flushAndSubmit();
  EXPECT_GT(surface->getColor(32, 32).red, 0.95f);
  EXPECT_TRUE(proxy->getUniqueKey().empty());
  ASSERT_NE(list.root()->subtreeCache, nullptr);
  EXPECT_TRUE(list.root()->subtreeCache->cacheEntries.empty());
}

TGFX_TEST(LayerCacheTest, RestoredTextureKeepsResourceKey) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto provider = context->proxyProvider();
  auto image = Image::MakeFrom(Bitmap(64, 64, false, false));
  ASSERT_NE(image, nullptr);
  auto key = image->getImageKey();
  auto texture = image->makeTextureImage(context);
  ASSERT_NE(texture, nullptr);
  context->flushAndSubmit();
  texture.reset();
  ASSERT_EQ(provider->findProxy(key), nullptr);
  auto proxy = provider->findOrWrapTextureProxy(key);
  ASSERT_NE(proxy, nullptr);
  EXPECT_EQ(proxy->getUniqueKey(), key);
  SubtreeCache cache(2048, Layer::StaticLevel::Filtered, Rect::MakeWH(64, 64));
  cache.addCache(64, proxy, Matrix::I(), ColorSpace::SRGB());
  EXPECT_TRUE(cache.hasCache(context, 64));
}
#endif

TGFX_TEST_PRIVATE(LayerCacheTest, LayerCacheWithEffects) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 1000, 1000);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setSubtreeCacheMaxSize(2048);

  // Parent with child that has filter
  auto parent1 = Layer::Make();
  parent1->setMatrix(Matrix::MakeTrans(20, 20));

  auto child1 = ShapeLayer::Make();
  Path path1;
  path1.addRect(Rect::MakeWH(80, 80));
  child1->setPath(path1);
  child1->setFillStyle(ShapeStyle::Make(Color::Red()));
  auto filter = DropShadowFilter::Make(5, 5, 3, 3, Color::Black());
  child1->setFilters({filter});
  parent1->addChild(child1);

  auto root = displayList->root();
  root->addChild(parent1);

  // Parent with child that has layer style
  auto parent2 = Layer::Make();
  parent2->setMatrix(Matrix::MakeTrans(150, 30));

  auto child2 = ShapeLayer::Make();
  Path path2;
  path2.addRect(Rect::MakeWH(60, 60));
  child2->setPath(path2);
  child2->setFillStyle(ShapeStyle::Make(Color::Blue()));
  auto style = DropShadowStyle::Make(8, 8, 4, 4, Color::Black(), false);
  child2->setLayerStyles({style});
  parent2->addChild(child2);

  root->addChild(parent2);
  // Disable passThroughBackground to allow caching (root layer has passThroughBackground=true by default)
  root->setPassThroughBackground(false);

  // First render - the subtree is not static yet
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - creates subtreeCache
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/LayerCacheWithEffects"));
}

TGFX_TEST(LayerCacheTest, FilterChangesBounds) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int Size = 128;
  constexpr int OffsetX = 40;
  constexpr int Margin = 50;
  constexpr int SurfaceSize = Size + 2 * Margin;
  auto surface = Surface::Make(context, SurfaceSize, SurfaceSize);
  ASSERT_TRUE(surface != nullptr);

  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Direct);
  displayList.setSubtreeCacheMaxSize(256);
  auto layer = SolidLayer::Make();
  layer->setWidth(Size);
  layer->setHeight(Size);
  layer->setColor(Color::Red());
  layer->setMatrix(Matrix::MakeTrans(Margin - OffsetX, Margin));
  auto root = displayList.root();
  root->addChild(layer);
  root->setFilters({DropShadowFilter::Make(OffsetX, 0, 0, 0, Color::Blue(), true)});

  displayList.render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));
  displayList.render(surface.get());
  TGFX_PRIVATE_ACCESS(ASSERT_TRUE(root->subtreeCache != nullptr);
                      EXPECT_TRUE(root->subtreeCache->hasCache(context, Size)));
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/FilterChangesBounds"));
}

TGFX_TEST(LayerCacheTest, FilterPixelAlignment) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr int Size = 52;
  constexpr int Margin = 50;
  constexpr int Gap = 16;
  constexpr int OffsetX = 16;
  constexpr int ContentWidth = 2 * (Size + OffsetX) + Gap;
  auto surface = Surface::Make(context, ContentWidth + 2 * Margin, Size + 2 * Margin);
  ASSERT_NE(surface, nullptr);

  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2 * ContentWidth);
  auto root = list.root();
  // The first rectangle sets a fractional origin. The second has a pixel-aligned edge.
  constexpr float SecondX = Margin + ContentWidth - Size - OffsetX;
  for (float x : {Margin + 0.5f, SecondX}) {
    auto child = SolidLayer::Make();
    child->setWidth(Size);
    child->setHeight(Size);
    child->setColor(Color::Red());
    child->setMatrix(Matrix::MakeTrans(x, Margin));
    root->addChild(child);
  }
  root->setFilters({DropShadowFilter::Make(OffsetX, 0, 0, 0, Color::Blue())});

  list.render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(root->subtreeCache, nullptr));
  list.render(surface.get());
  TGFX_PRIVATE_ACCESS(ASSERT_NE(root->subtreeCache, nullptr);
                      EXPECT_TRUE(root->subtreeCache->hasCache(context, ContentWidth)));
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/FilterPixelAlignment"));
}

TGFX_TEST(LayerCacheTest, StyleExcludesChildEffects) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  constexpr int Size = 52;
  constexpr int Margin = 50;
  constexpr int Gap = 16;
  constexpr int OffsetX = Size + Gap;
  constexpr int ContentWidth = Size + 3 * OffsetX;
  auto surface = Surface::Make(context, ContentWidth + 2 * Margin, Size + 2 * Margin);
  ASSERT_NE(surface, nullptr);

  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(256);
  auto child = SolidLayer::Make();
  child->setWidth(Size);
  child->setHeight(Size);
  child->setColor(Color::Red());
  child->setMatrix(Matrix::MakeTrans(Margin + 2 * OffsetX, Margin));
  child->setFilters({DropShadowFilter::Make(OffsetX, 0, 0, 0, Color::Blue(), true)});
  auto root = list.root();
  root->addChild(child);
  auto style = DropShadowStyle::Make(0, 0, 0, 0, Color::Green());
  style->setExcludeChildEffects(true);
  root->setLayerStyles({style});
  root->setFilters({DropShadowFilter::Make(-2 * OffsetX, 0, 0, 0, Color::Black())});

  list.render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(root->subtreeCache, nullptr));
  list.render(surface.get());
  TGFX_PRIVATE_ACCESS(ASSERT_NE(root->subtreeCache, nullptr);
                      EXPECT_TRUE(root->subtreeCache->hasCache(context, ContentWidth)));
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/StyleExcludesChildEffects"));
}

TGFX_TEST_PRIVATE(LayerCacheTest, LayerCacheWithTransform) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setSubtreeCacheMaxSize(2048);

  auto parent = Layer::Make();
  parent->setMatrix(Matrix::MakeTrans(5, 5));

  auto child = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(50, 50));
  child->setPath(path);
  child->setFillStyle(ShapeStyle::Make(Color::Red()));
  parent->addChild(child);

  auto root = displayList->root();
  root->addChild(parent);
  // Disable passThroughBackground to allow caching (root layer has passThroughBackground=true by default)
  root->setPassThroughBackground(false);

  // First render - the subtree is not static yet
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - creates subtreeCache
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // Change zoomScale - cache should still be valid (just uses different mipmap level)
  displayList->setZoomScale(1.5f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // Change parent's transform - should invalidate root's cache
  parent->setMatrix(Matrix::MakeTrans(10, 10));
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // First render after modification - the subtree is not static yet
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - recreate cache
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));
}

TGFX_TEST_PRIVATE(LayerCacheTest, LayerCacheContentScale) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 400, 400);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setSubtreeCacheMaxSize(400);

  auto parent = Layer::Make();
  parent->setMatrix(Matrix::MakeTrans(10, 10));

  auto child = ShapeLayer::Make();
  Path path;
  path.addRect(Rect::MakeWH(100, 100));
  child->setPath(path);
  child->setFillStyle(ShapeStyle::Make(Color::Blue()));
  parent->addChild(child);

  auto root = displayList->root();
  root->addChild(parent);
  // Disable passThroughBackground to allow caching (root layer has passThroughBackground=true by default)
  root->setPassThroughBackground(false);

  // First render - the subtree is not static yet
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache == nullptr));

  // Second render - creates subtreeCache
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // At zoom 1.0, longEdge should be 100
  int expectedLongEdge1_0 = 100;
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache->hasCache(context, expectedLongEdge1_0)));

  // Render at zoom 0.5 - cache should still exist
  displayList->setZoomScale(0.5f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // At zoom 0.5, longEdge should be 50
  int expectedLongEdge0_5 = 50;
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache->hasCache(context, expectedLongEdge0_5)));

  // Render at zoom 2.0
  displayList->setZoomScale(2.0f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // At zoom 2.0, longEdge should be 200
  int expectedLongEdge2_0 = 200;
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache->hasCache(context, expectedLongEdge2_0)));

  // Render at zoom 1.0 again
  displayList->setZoomScale(1.0f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // At zoom 1.0 again, cache should still be valid for longEdge 100
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache->hasCache(context, expectedLongEdge1_0)));

  // Render at extreme zoom out
  displayList->setZoomScale(0.1f);
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache != nullptr));

  // At zoom 0.1, longEdge < minLongEdge, cache should be 50
  int expectedLongEdge0_1 = 50;
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(root->subtreeCache->cacheEntries.size() == 3);
                      EXPECT_TRUE(root->subtreeCache->hasCache(context, expectedLongEdge0_1)));
}

TGFX_TEST_PRIVATE(LayerCacheTest, StaticSubtree) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 350, 350);
  auto displayList = std::make_unique<DisplayList>();

  auto rootLayer = Layer::Make();
  auto childLayer = ShapeLayer::Make();
  Path childPath;
  childPath.addRect(Rect::MakeWH(100, 100));
  childLayer->setPath(childPath);
  childLayer->setFillStyle(ShapeStyle::Make(Color::Red()));
  rootLayer->addChild(childLayer);

  displayList->root()->addChild(rootLayer);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::None);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::None));

  // After first render, the whole subtree should be static
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered));

  // A filter change preserves styled content only on its owner.
  auto filter = BlurFilter::Make(10.f, 10.f);
  childLayer->setFilters({filter});
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::None);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Styled));

  // Both layers are static again after rendering.
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered));

  // A style change preserves the child content.
  auto style = DropShadowStyle::Make(5, 5, 0, 0, Color::Black(), false);
  childLayer->setLayerStyles({style});
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::None);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Content));

  // Both layers are static again after rendering.
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered));

  // Invalidating the parent leaves the child static.
  TGFX_PRIVATE_ACCESS(rootLayer->invalidateDescendents());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::None);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered));

  // Both layers are static again after rendering.
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(rootLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered);
                      EXPECT_EQ(childLayer->bitFields.staticLevel, Layer::StaticLevel::Filtered));
}

TGFX_TEST_PRIVATE(LayerCacheTest, FilterMutationInvalidatesSubtreeCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  ASSERT_TRUE(surface != nullptr);

  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Direct);
  displayList.setSubtreeCacheMaxSize(2048);
  displayList.root()->setPassThroughBackground(false);

  auto filter = BlurFilter::Make(4.0f, 4.0f);
  auto layer = SolidLayer::Make();
  layer->setWidth(100.0f);
  layer->setHeight(100.0f);
  layer->setColor(Color::Red());
  layer->setMatrix(Matrix::MakeTrans(20.0f, 20.0f));
  layer->setFilters({filter});
  displayList.root()->addChild(layer);

  // Keep the root dynamic so the child can build its own cache.
  displayList.render(surface.get());
  TGFX_PRIVATE_ACCESS(displayList.root()->invalidateDescendents());
  displayList.render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(layer->subtreeCache != nullptr));

  filter->setBlurrinessX(12.0f);
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(layer->subtreeCache == nullptr);
                      EXPECT_EQ(layer->bitFields.staticLevel, Layer::StaticLevel::Styled));
}

TGFX_TEST_PRIVATE(LayerCacheTest, StyleMutationInvalidatesSubtreeCache) {
  ContextScope scope;
  auto surface = Surface::Make(scope.getContext(), 120, 120);
  ASSERT_TRUE(surface != nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  list.root()->setPassThroughBackground(false);
  auto layer = SolidLayer::Make();
  layer->setWidth(60);
  layer->setHeight(60);
  layer->setColor(Color::Red());
  list.root()->addChild(layer);

  auto checkMutation = [&](const char* property, const auto& style, auto mutate) {
    SCOPED_TRACE(property);
    layer->setLayerStyles({style});
    // Keep the root dynamic so the child can build its own cache.
    list.render(surface.get());
    TGFX_PRIVATE_ACCESS(list.root()->invalidateDescendents());
    list.render(surface.get());
    layer->getBounds();
    TGFX_PRIVATE_ACCESS(ASSERT_TRUE(layer->localBounds != nullptr));
    mutate(*style);
    TGFX_PRIVATE_ACCESS(EXPECT_TRUE(layer->localBounds == nullptr);
                        EXPECT_TRUE(layer->subtreeCache == nullptr);
                        EXPECT_EQ(layer->bitFields.staticLevel, Layer::StaticLevel::Content));
  };
  auto shadow = DropShadowStyle::Make(0, 0, 2, 2, Color::Black());
  checkMutation("color", shadow, [](auto& s) { s.setColor(Color::Blue()); });
  checkMutation("showBehindLayer", shadow, [](auto& s) { s.setShowBehindLayer(false); });
  checkMutation("blendMode", shadow, [](auto& s) { s.setBlendMode(BlendMode::Multiply); });
  checkMutation("excludeChildEffects", shadow, [](auto& s) { s.setExcludeChildEffects(true); });
  auto inner = InnerShadowStyle::Make(0, 0, 2, 2, Color::Black());
  checkMutation("inner blur", inner, [](auto& s) { s.setBlurrinessX(8); });
  checkMutation("inner spread", inner, [](auto& s) { s.setSpread(6); });
  auto blur = BackgroundBlurStyle::Make(2, 2);
  checkMutation("background blur", blur, [](auto& s) { s.setBlurrinessY(8); });
  auto noise = NoiseStyle::MakeMono(4, 0.5f, Color::Black(), 0);
  checkMutation("noise density", noise, [](auto& s) { s.setDensity(0.8f); });

  // A background-dependent style can keep its content cache while the glass changes.
  auto glass = GlassStyle::Make(80, 50, 0, 50, 0, 135, 50);
  layer->setLayerStyles({glass});
  list.render(surface.get());
  list.render(surface.get());
  TGFX_PRIVATE_ACCESS(ASSERT_NE(layer->subtreeCache, nullptr);
                      EXPECT_EQ(layer->subtreeCache->level(), Layer::StaticLevel::Content));
  glass->setFrost(4);
  TGFX_PRIVATE_ACCESS(EXPECT_EQ(layer->bitFields.staticLevel, Layer::StaticLevel::Content);
                      EXPECT_NE(layer->subtreeCache, nullptr);
                      EXPECT_FALSE(layer->bitFields.dirtyContent);
                      EXPECT_EQ(list.root()->bitFields.staticLevel, Layer::StaticLevel::None));
}

/**
 * Test that simple Rect/RRect leaf nodes skip subtree caching.
 */
TGFX_TEST_PRIVATE(LayerCacheTest, SimpleShapeSkipsCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setSubtreeCacheMaxSize(2048);

  auto root = displayList->root();
  root->setPassThroughBackground(false);

  // Keep the root dynamic so each child can build its own cache.
  auto renderChild = [&]() {
    displayList->render(surface.get());
    TGFX_PRIVATE_ACCESS(root->invalidateDescendents());
    displayList->render(surface.get());
  };

  // Test 1: Simple SolidLayer (Rect) - should NOT create subtree cache
  auto rectLayer = SolidLayer::Make();
  rectLayer->setWidth(50);
  rectLayer->setHeight(50);
  rectLayer->setColor(Color::Red());
  rectLayer->setMatrix(Matrix::MakeTrans(10, 10));
  root->addChild(rectLayer);

  renderChild();

  // Simple Rect layer should not have subtree cache
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(rectLayer->subtreeCache == nullptr));

  // Test 2: Simple SolidLayer (RRect) - should NOT create subtree cache
  auto rrectLayer = SolidLayer::Make();
  rrectLayer->setWidth(50);
  rrectLayer->setHeight(50);
  rrectLayer->setRadiusX(10);
  rrectLayer->setRadiusY(10);
  rrectLayer->setColor(Color::Blue());
  rrectLayer->setMatrix(Matrix::MakeTrans(70, 10));
  root->addChild(rrectLayer);

  renderChild();

  // Simple RRect layer should not have subtree cache
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(rrectLayer->subtreeCache == nullptr));

  // Test 3: ShapeLayer with Path (not Rect/RRect) - SHOULD create subtree cache
  auto pathLayer = ShapeLayer::Make();
  Path path = {};
  path.moveTo(0, 0);
  path.lineTo(50, 0);
  path.lineTo(25, 50);
  path.close();
  pathLayer->setPath(path);
  pathLayer->setFillStyle(ShapeStyle::Make(Color::Green()));
  pathLayer->setMatrix(Matrix::MakeTrans(130, 10));
  root->addChild(pathLayer);

  renderChild();

  // Path layer (not Rect/RRect) should have subtree cache
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(pathLayer->subtreeCache != nullptr));

  // Test 4: SolidLayer with filter - SHOULD create subtree cache
  auto rectWithFilter = SolidLayer::Make();
  rectWithFilter->setWidth(50);
  rectWithFilter->setHeight(50);
  rectWithFilter->setColor(Color::FromRGBA(255, 255, 0, 255));
  rectWithFilter->setMatrix(Matrix::MakeTrans(10, 70));
  rectWithFilter->setFilters({BlurFilter::Make(2, 2)});
  root->addChild(rectWithFilter);

  renderChild();

  // Rect with filter should have subtree cache
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(rectWithFilter->subtreeCache != nullptr));

  // Test 5: SolidLayer with layer style - SHOULD create subtree cache
  auto rectWithStyle = SolidLayer::Make();
  rectWithStyle->setWidth(50);
  rectWithStyle->setHeight(50);
  rectWithStyle->setColor(Color::FromRGBA(255, 0, 255, 255));
  rectWithStyle->setMatrix(Matrix::MakeTrans(70, 70));
  rectWithStyle->setLayerStyles({DropShadowStyle::Make(3, 3, 2, 2, Color::Black(), false)});
  root->addChild(rectWithStyle);

  renderChild();

  // Rect with layer style should have subtree cache
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(rectWithStyle->subtreeCache != nullptr));

  // Test 6: Layer with Rect child - SHOULD create subtree cache (not a leaf node)
  auto parentLayer = Layer::Make();
  parentLayer->setMatrix(Matrix::MakeTrans(130, 70));
  auto childRect = SolidLayer::Make();
  childRect->setWidth(50);
  childRect->setHeight(50);
  childRect->setColor(Color::FromRGBA(0, 255, 255, 255));
  parentLayer->addChild(childRect);
  root->addChild(parentLayer);

  renderChild();

  // Parent layer with children should have subtree cache
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(parentLayer->subtreeCache != nullptr));
  // Child rect should not have subtree cache (simple leaf)
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(childRect->subtreeCache == nullptr));

  // Test 7: Layer whose children draw nothing - should NOT create subtree cache. It sits inside a
  // cached parent, whose cache records the whole subtree without culling, so the empty group
  // reaches the cache check instead of being culled by its parent.
  auto cachedParent = Layer::Make();
  cachedParent->setMatrix(Matrix::MakeTrans(10, 130));
  auto visibleRect = SolidLayer::Make();
  visibleRect->setWidth(50);
  visibleRect->setHeight(50);
  visibleRect->setColor(Color::Blue());
  cachedParent->addChild(visibleRect);
  auto emptyGroup = Layer::Make();
  emptyGroup->addChild(Layer::Make());
  auto emptyShape = ShapeLayer::Make();
  emptyShape->setPath(Path());
  emptyShape->setFillStyle(ShapeStyle::Make(Color::Black()));
  emptyGroup->addChild(emptyShape);
  cachedParent->addChild(emptyGroup);
  root->addChild(cachedParent);

  renderChild();

  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(cachedParent->subtreeCache != nullptr);
                      EXPECT_TRUE(emptyGroup->getBounds().isEmpty());
                      EXPECT_TRUE(emptyGroup->subtreeCache == nullptr));
}

TGFX_TEST_PRIVATE(LayerCacheTest, DirtyFlag) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto displayList = std::make_unique<DisplayList>();
  auto surface = Surface::Make(context, 100, 100);
  auto child = Layer::Make();
  displayList->root()->addChild(child);

  auto grandChild = ImageLayer::Make();
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  EXPECT_TRUE(image != nullptr);
  grandChild->setImage(image);
  grandChild->setMatrix(Matrix::MakeTrans(10, 10));
  grandChild->setVisible(false);
  child->addChild(grandChild);

  auto child2 = ImageLayer::Make();
  child2->setImage(image);
  displayList->root()->addChild(child2);

  displayList->render(surface.get());

  auto root = displayList->root();
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(grandChild->bitFields.dirtyDescendents);
      EXPECT_TRUE(grandChild->layerContent == nullptr && grandChild->bitFields.dirtyContent);
      EXPECT_TRUE(!child->bitFields.dirtyDescendents && !child->bitFields.dirtyContent);
      EXPECT_TRUE(!root->bitFields.dirtyDescendents && !root->bitFields.dirtyContent));

  grandChild->setVisible(true);
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(grandChild->bitFields.dirtyDescendents);
      EXPECT_TRUE(grandChild->layerContent == nullptr && grandChild->bitFields.dirtyContent);
      EXPECT_TRUE(child->bitFields.dirtyDescendents);
      EXPECT_TRUE(root->bitFields.dirtyDescendents));
  displayList->render(surface.get());

  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(!grandChild->bitFields.dirtyDescendents && !grandChild->bitFields.dirtyContent);
      EXPECT_TRUE(grandChild->layerContent != nullptr);
      EXPECT_TRUE(!child->bitFields.dirtyDescendents && !child->bitFields.dirtyContent);
      EXPECT_TRUE(!root->bitFields.dirtyDescendents && !root->bitFields.dirtyContent));

  child->setVisible(false);
  TGFX_PRIVATE_ACCESS(
      EXPECT_TRUE(!grandChild->bitFields.dirtyDescendents && !grandChild->bitFields.dirtyContent);
      EXPECT_TRUE(grandChild->layerContent != nullptr);
      EXPECT_TRUE(!child->bitFields.dirtyDescendents && !child->bitFields.dirtyContent);
      EXPECT_TRUE(root->bitFields.dirtyDescendents && !root->bitFields.dirtyContent));
}

TGFX_TEST_PRIVATE(LayerCacheTest, DirtyRegionTest) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 1024, 800);
  auto displayList = std::make_unique<DisplayList>();
  displayList->showDirtyRegions(false);
  auto rootLayer = Layer::Make();
  displayList->root()->addChild(rootLayer);

  auto shapeLayer1 = ShapeLayer::Make();
  shapeLayer1->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path1 = Path();
  path1.addRect(Rect::MakeXYWH(40, 40, 100, 140));
  shapeLayer1->setPath(path1);
  // rootLayer->addChild(shapeLayer1);
  auto bounds1 = shapeLayer1->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer1->getGlobalMatrix().mapRect(&bounds1));

  auto shapeLayer2 = ShapeLayer::Make();
  shapeLayer2->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path2 = Path();
  path2.addRect(Rect::MakeXYWH(120, 20, 60, 220));
  shapeLayer2->setPath(path2);
  // rootLayer->addChild(shapeLayer2);
  auto bounds2 = shapeLayer2->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer2->getGlobalMatrix().mapRect(&bounds2));

  auto shapeLayer3 = ShapeLayer::Make();
  shapeLayer3->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path3 = Path();
  path3.addRect(Rect::MakeXYWH(60, 80, 40, 60));
  shapeLayer3->setPath(path3);
  // rootLayer->addChild(shapeLayer3);
  auto bounds3 = shapeLayer3->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer3->getGlobalMatrix().mapRect(&bounds3));

  auto shapeLayer4 = ShapeLayer::Make();
  shapeLayer4->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path4 = Path();
  path4.addRect(Rect::MakeXYWH(800, 40, 80, 100));
  shapeLayer4->setPath(path4);
  // rootLayer->addChild(shapeLayer4);
  auto bounds4 = shapeLayer4->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer4->getGlobalMatrix().mapRect(&bounds4));

  auto shapeLayer5 = ShapeLayer::Make();
  shapeLayer5->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path5 = Path();
  path5.addRect(Rect::MakeXYWH(840, 110, 120, 130));
  shapeLayer5->setPath(path5);
  // rootLayer->addChild(shapeLayer5);
  auto bounds5 = shapeLayer5->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer5->getGlobalMatrix().mapRect(&bounds5));

  auto shapeLayer6 = ShapeLayer::Make();
  shapeLayer6->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path6 = Path();
  path6.addRect(Rect::MakeXYWH(80, 460, 120, 180));
  shapeLayer6->setPath(path6);
  // rootLayer->addChild(shapeLayer6);
  auto bounds6 = shapeLayer6->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer6->getGlobalMatrix().mapRect(&bounds6));

  auto shapeLayer7 = ShapeLayer::Make();
  shapeLayer7->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path7 = Path();
  path7.addRect(Rect::MakeXYWH(20, 600, 240, 100));
  shapeLayer7->setPath(path7);
  // rootLayer->addChild(shapeLayer7);
  auto bounds7 = shapeLayer7->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer7->getGlobalMatrix().mapRect(&bounds7));

  auto shapeLayer8 = ShapeLayer::Make();
  shapeLayer8->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path8 = Path();
  path8.addRect(Rect::MakeXYWH(300, 500, 100, 140));
  shapeLayer8->setPath(path8);
  // rootLayer->addChild(shapeLayer8);
  auto bounds8 = shapeLayer8->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer8->getGlobalMatrix().mapRect(&bounds8));

  auto shapeLayer9 = ShapeLayer::Make();
  shapeLayer9->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path9 = Path();
  path9.addRect(Rect::MakeXYWH(220, 460, 140, 50));
  shapeLayer9->setPath(path9);
  // rootLayer->addChild(shapeLayer9);
  auto bounds9 = shapeLayer9->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer9->getGlobalMatrix().mapRect(&bounds9));

  auto shapeLayer10 = ShapeLayer::Make();
  shapeLayer10->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path10 = Path();
  path10.addRect(Rect::MakeXYWH(820, 420, 140, 200));
  shapeLayer10->setPath(path10);
  // rootLayer->addChild(shapeLayer10);
  auto bounds10 = shapeLayer10->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer10->getGlobalMatrix().mapRect(&bounds10));

  auto shapeLayer11 = ShapeLayer::Make();
  shapeLayer11->setStrokeStyle(ShapeStyle::Make(Color::Black()));
  auto path11 = Path();
  path11.addRect(Rect::MakeXYWH(850, 540, 80, 40));
  shapeLayer11->setPath(path11);
  // rootLayer->addChild(shapeLayer11);
  auto bounds11 = shapeLayer11->getBounds();
  TGFX_PRIVATE_ACCESS(shapeLayer11->getGlobalMatrix().mapRect(&bounds11));

  displayList->render(surface.get());
  displayList->showDirtyRegions(true);

  rootLayer->removeChildren();
  rootLayer->addChild(shapeLayer1);
  rootLayer->addChild(shapeLayer2);
  rootLayer->addChild(shapeLayer3);

  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest1"));

  rootLayer->removeChildren();
  rootLayer->addChild(shapeLayer1);
  rootLayer->addChild(shapeLayer2);
  rootLayer->addChild(shapeLayer3);
  rootLayer->addChild(shapeLayer4);
  rootLayer->addChild(shapeLayer5);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest2"));

  rootLayer->removeChildren();
  rootLayer->addChild(shapeLayer1);
  rootLayer->addChild(shapeLayer2);
  rootLayer->addChild(shapeLayer3);
  rootLayer->addChild(shapeLayer4);
  rootLayer->addChild(shapeLayer5);
  rootLayer->addChild(shapeLayer6);
  rootLayer->addChild(shapeLayer7);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest3"));

  rootLayer->removeChildren();
  rootLayer->addChild(shapeLayer1);
  rootLayer->addChild(shapeLayer2);
  rootLayer->addChild(shapeLayer3);
  rootLayer->addChild(shapeLayer4);
  rootLayer->addChild(shapeLayer5);
  rootLayer->addChild(shapeLayer6);
  rootLayer->addChild(shapeLayer7);
  rootLayer->addChild(shapeLayer8);
  rootLayer->addChild(shapeLayer9);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest4"));

  rootLayer->removeChildren();
  rootLayer->addChild(shapeLayer1);
  rootLayer->addChild(shapeLayer2);
  rootLayer->addChild(shapeLayer3);
  rootLayer->addChild(shapeLayer4);
  rootLayer->addChild(shapeLayer5);
  rootLayer->addChild(shapeLayer6);
  rootLayer->addChild(shapeLayer7);
  rootLayer->addChild(shapeLayer8);
  rootLayer->addChild(shapeLayer9);
  rootLayer->addChild(shapeLayer10);
  rootLayer->addChild(shapeLayer11);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest5"));

  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileUpdateMode(TileUpdateMode::Fast);
  displayList->render(surface.get());
  // Clear the previous dirty regions.
  displayList->showDirtyRegions(false);
  displayList->showDirtyRegions(true);
  rootLayer->removeChildren();
  rootLayer->addChild(shapeLayer1);
  rootLayer->addChild(shapeLayer2);
  rootLayer->addChild(shapeLayer3);
  rootLayer->addChild(shapeLayer4);
  rootLayer->addChild(shapeLayer5);
  rootLayer->addChild(shapeLayer6);
  rootLayer->addChild(shapeLayer7);
  rootLayer->addChild(shapeLayer8);
  rootLayer->addChild(shapeLayer9);
  rootLayer->addChild(shapeLayer10);
  rootLayer->addChild(shapeLayer11);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest6"));

  // Clear the previous dirty regions.
  displayList->showDirtyRegions(false);
  displayList->showDirtyRegions(true);
  displayList->setContentOffset(-100, -300);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest7"));

  // Clear the previous dirty regions.
  displayList->showDirtyRegions(false);
  displayList->showDirtyRegions(true);
  displayList->setZoomScale(1.3f);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest8"));

  // Clear the previous dirty regions.
  displayList->showDirtyRegions(false);
  displayList->showDirtyRegions(true);
  displayList->setMaxTilesRefinedPerFrame(INT_MAX);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest9"));

  // Clear the previous dirty regions.
  displayList->showDirtyRegions(false);
  displayList->showDirtyRegions(true);
  displayList->setContentOffset(250, 150);
  displayList->setZoomScale(0.5f);
  displayList->setMaxTilesRefinedPerFrame(0);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest10"));

  // Clear the previous dirty regions.
  displayList->showDirtyRegions(false);
  displayList->showDirtyRegions(true);
  displayList->setMaxTilesRefinedPerFrame(INT_MAX);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/DirtyRegionTest11"));
}

TGFX_TEST_PRIVATE(LayerCacheTest, TileClearWhenAllLayersRemoved) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 256, 256);

  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileSize(128);
  displayList->setBackgroundColor(Color::White());

  auto rootLayer = displayList->root();

  auto blueRect = ShapeLayer::Make();
  Path bluePath = {};
  bluePath.addRect(Rect::MakeXYWH(0, 0, 256, 256));
  blueRect->setPath(bluePath);
  blueRect->setFillStyle(ShapeStyle::Make(Color::Blue()));
  rootLayer->addChild(blueRect);
  displayList->render(surface.get());

  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->size(), 4u));

  blueRect->removeFromParent();
  displayList->render(surface.get());

  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->size(), 0u));

  // Test 1: Add a layer that only covers part of tile(0,0)
  // Red rectangle at (20,20) with size 60x60, only covers (20,20)-(80,80) in tile(0,0)
  auto smallRect = ShapeLayer::Make();
  Path smallPath = {};
  smallPath.addRect(Rect::MakeXYWH(20, 20, 60, 60));
  smallRect->setPath(smallPath);
  smallRect->setFillStyle(ShapeStyle::Make(Color::Red()));
  rootLayer->addChild(smallRect);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/TileClear_PartialTile"));

  // Test 2: Add another layer in a different tile that doesn't dirty the partial tile,
  // but the entire partial tile should still be displayed correctly
  // Green rectangle at (150,150) with size 50x50, only in tile(1,1)
  auto greenRect = ShapeLayer::Make();
  Path greenPath = {};
  greenPath.addRect(Rect::MakeXYWH(150, 150, 50, 50));
  greenRect->setPath(greenPath);
  greenRect->setFillStyle(ShapeStyle::Make(Color::Green()));
  rootLayer->addChild(greenRect);
  displayList->render(surface.get());
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/TileClear_PartialTileWithNewLayer"));
}

/**
 * Test that content with non-SrcOver blend mode disables subtree caching.
 * When a shape layer uses a blend mode other than SrcOver, the layer needs pass-through background
 * mode to composite correctly, which is incompatible with subtree caching.
 */
TGFX_TEST_PRIVATE(LayerCacheTest, ContentBlendModeDisablesCache) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 200, 200);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Direct);
  displayList->setSubtreeCacheMaxSize(2048);

  auto root = displayList->root();
  root->setPassThroughBackground(false);

  // Create a background layer
  auto background = ShapeLayer::Make();
  Path bgPath = {};
  bgPath.addRect(Rect::MakeWH(200, 200));
  background->setPath(bgPath);
  background->setFillStyle(ShapeStyle::Make(Color::Blue()));
  root->addChild(background);

  // Create a layer with content that uses Multiply blend mode
  auto blendLayer = ShapeLayer::Make();
  Path blendPath = {};
  blendPath.addRect(Rect::MakeXYWH(25, 25, 150, 150));
  blendLayer->setPath(blendPath);
  blendLayer->setFillStyle(ShapeStyle::Make(Color::Red(), BlendMode::Multiply));
  blendLayer->setMatrix(Matrix::MakeTrans(0, 0));
  root->addChild(blendLayer);

  // First render
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(blendLayer->subtreeCache == nullptr);
                      EXPECT_TRUE(blendLayer->bitFields.hasBlendMode));

  // Second render - should still not create cache due to content blend mode
  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_TRUE(blendLayer->subtreeCache == nullptr);
                      EXPECT_TRUE(blendLayer->bitFields.hasBlendMode));

  // Compare the rendering result to ensure blend mode works correctly
  EXPECT_TRUE(Baseline::Compare(surface, "LayerCacheTest/ContentBlendModeDisablesCache"));
}

/**
 * Test that overlapping layers with intersecting dirty regions don't cause duplicate tile recycling.
 * When two layers overlap and both are modified, their dirty regions may cover the same tiles.
 * The tile should only be recycled once, not multiple times.
 */
TGFX_TEST_PRIVATE(LayerCacheTest, OverlappingDirtyRegions) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 256, 256);
  auto displayList = std::make_unique<DisplayList>();
  displayList->setRenderMode(RenderMode::Tiled);
  displayList->setTileSize(128);
  displayList->setBackgroundColor(Color::White());

  auto rootLayer = displayList->root();

  auto redRect = ShapeLayer::Make();
  Path redPath = {};
  redPath.addRect(Rect::MakeXYWH(20, 20, 100, 100));
  redRect->setPath(redPath);
  redRect->setFillStyle(ShapeStyle::Make(Color::Red()));
  rootLayer->addChild(redRect);

  auto blueRect = ShapeLayer::Make();
  Path bluePath = {};
  bluePath.addRect(Rect::MakeXYWH(95, 95, 100, 100));
  blueRect->setPath(bluePath);
  blueRect->setFillStyle(ShapeStyle::Make(Color::Blue()));
  rootLayer->addChild(blueRect);

  displayList->render(surface.get());
  TGFX_PRIVATE_ACCESS(EXPECT_GT(TiledPool(displayList.get())->size(), 0u));

  redRect->removeFromParent();
  blueRect->removeFromParent();

  displayList->render(surface.get());

  TGFX_PRIVATE_ACCESS(EXPECT_EQ(TiledPool(displayList.get())->size(), 0u));

  // Every atlas slot is back in the free list exactly once, so no tile was recycled twice.
  TGFX_PRIVATE_ACCESS(size_t slotCount = 0; for (auto& atlas
                                                 : TiledStorage(displayList.get())->atlases()) {
    slotCount +=
        static_cast<size_t>(atlas->width() / 128) * static_cast<size_t>(atlas->height() / 128);
  } EXPECT_EQ(slotCount, TiledStorage(displayList.get())->emptyTileList().size()));
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(LayerCacheTest, SubtreeCacheFindNearest) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  SubtreeCache cache(2048, Layer::StaticLevel::Filtered, Rect::MakeWH(128, 128));
  std::vector<std::shared_ptr<TextureProxy>> proxies = {};
  const int sizes[] = {64, 128};
  for (int edge : sizes) {
    auto key = UniqueKey::Make();
    auto proxy =
        context->proxyProvider()->createTextureProxy(key, edge, edge, PixelFormat::RGBA_8888);
    ASSERT_NE(proxy, nullptr);
    cache.addCache(edge, proxy, Matrix::I(), ColorSpace::SRGB());
    proxies.push_back(std::move(proxy));
  }
  EXPECT_TRUE(cache.hasCache(context, 64));
  EXPECT_TRUE(cache.hasCache(context, 128));
  EXPECT_EQ(cache.findNearest(context, 32), 64);
  EXPECT_EQ(cache.findNearest(context, 64), 64);
  EXPECT_EQ(cache.findNearest(context, 65), 128);
  EXPECT_EQ(cache.findNearest(context, 128), 128);
  EXPECT_EQ(cache.findNearest(context, 200), 128);
  // A key whose resource has been evicted must not hide the next available size.
  cache.cacheEntries.at(128).textureKey = UniqueKey::Make();
  EXPECT_FALSE(cache.hasCache(context, 128));
  EXPECT_EQ(cache.findNearest(context, 128), 64);
}

static Layer::StaticLevel StaticLevelOf(const Layer* layer) {
  return layer->bitFields.staticLevel;
}

static UniqueKey SingleCacheKey(const Layer* layer) {
  if (layer->subtreeCache == nullptr || layer->subtreeCache->cacheEntries.size() != 1) {
    return UniqueKey();
  }
  return layer->subtreeCache->cacheEntries.begin()->second.textureKey;
}

static void ExpectRenderedCache(const Layer* layer, Layer::StaticLevel level) {
  EXPECT_EQ(StaticLevelOf(layer), Layer::StaticLevel::Filtered);
  EXPECT_NE(layer->subtreeCache, nullptr);
  if (layer->subtreeCache == nullptr) {
    return;
  }
  EXPECT_EQ(layer->subtreeCache->level(), level);
  EXPECT_FALSE(layer->bitFields.dirtyContent);
  EXPECT_FALSE(layer->bitFields.dirtyDescendents);
}

TGFX_TEST(LayerCacheTest, StaticLevelMutationOrder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 96, 96);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  auto root = list.root();

  auto layer = SolidLayer::Make();
  layer->setWidth(32);
  layer->setHeight(32);
  layer->setColor(Color::Red());
  // The blend mode lets the root pass through its background, so the root does not cache the
  // subtree and the layer owns the cache under test.
  layer->setBlendMode(BlendMode::Multiply);
  auto filter = BlurFilter::Make(2, 2);
  auto style = DropShadowStyle::Make(2, 2, 2, 2, Color::Black(), false);
  layer->setFilters({filter});
  layer->setLayerStyles({style});
  root->addChild(layer);

  list.render(surface.get());
  list.render(surface.get());
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Filtered);
  EXPECT_NE(layer->localBounds, nullptr);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::Filtered);
  auto cacheKey = SingleCacheKey(layer.get());
  EXPECT_FALSE(cacheKey.empty());
  EXPECT_FALSE(layer->bitFields.dirtyTransform);

  // Transform and alpha invalidate ancestors but keep the layer's own cache.
  layer->setMatrix(Matrix::MakeTrans(4, 4));
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);
  EXPECT_TRUE(layer->bitFields.dirtyTransform);
  EXPECT_TRUE(root->localBounds == nullptr);
  EXPECT_NE(layer->localBounds, nullptr);
  EXPECT_EQ(SingleCacheKey(layer.get()), cacheKey);
  layer->setAlpha(0.5f);
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);
  EXPECT_EQ(SingleCacheKey(layer.get()), cacheKey);
  list.render(surface.get());
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Filtered);
  EXPECT_NE(layer->localBounds, nullptr);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::Filtered);
  EXPECT_FALSE(layer->bitFields.dirtyTransform);
  EXPECT_FALSE(root->bitFields.dirtyDescendents);
  EXPECT_FALSE(root->bitFields.dirtyContent);
  EXPECT_EQ(SingleCacheKey(layer.get()), cacheKey);

  // Same-frame filter -> style -> content changes only lower the level.
  filter->setBlurrinessX(4.0f);
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Styled);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);
  EXPECT_TRUE(layer->subtreeCache == nullptr);
  EXPECT_TRUE(layer->bitFields.dirtyTransform);
  EXPECT_TRUE(layer->localBounds == nullptr);
  EXPECT_FALSE(layer->bitFields.dirtyContent);
  EXPECT_FALSE(layer->bitFields.dirtyDescendents);

  style->setOffsetX(4.0f);
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);
  EXPECT_TRUE(layer->localBounds == nullptr);
  EXPECT_FALSE(layer->bitFields.dirtyContent);
  EXPECT_FALSE(layer->bitFields.dirtyDescendents);

  layer->setColor(Color::Blue());
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);
  EXPECT_TRUE(layer->subtreeCache == nullptr);
  EXPECT_TRUE(layer->localBounds == nullptr);
  EXPECT_TRUE(layer->bitFields.dirtyContent);
  EXPECT_TRUE(layer->bitFields.dirtyContentBounds);
  EXPECT_TRUE(layer->bitFields.dirtyDescendents);

  list.render(surface.get());
  list.render(surface.get());
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Filtered);
  EXPECT_NE(layer->localBounds, nullptr);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::Filtered);
  EXPECT_FALSE(layer->bitFields.dirtyTransform);

  // Reverse order never promotes a lower level.
  layer->setColor(Color::Green());
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::None);
  style->setOffsetY(4.0f);
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::None);
  filter->setBlurrinessY(4.0f);
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);

  // Replacing and removing the filter and style arrays caps the same way.
  list.render(surface.get());
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Filtered);
  layer->setFilters({BlurFilter::Make(3, 3)});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Styled);
  layer->setLayerStyles({DropShadowStyle::Make(3, 3, 2, 2, Color::Black(), false)});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);
  layer->setFilters({});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);
  layer->setLayerStyles({});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);

  list.render(surface.get());
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Filtered);
  layer->setFilters({BlurFilter::Make(4, 4)});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Styled);
  layer->setLayerStyles({DropShadowStyle::Make(4, 4, 2, 2, Color::Black(), false)});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);

  list.render(surface.get());
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Filtered);
  layer->setFilters({});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Styled);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);

  list.render(surface.get());
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Filtered);
  layer->setLayerStyles({});
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::None);
}

TGFX_TEST(LayerCacheTest, SharedPropertyInvalidation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 128, 128);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);

  auto root = list.root();
  auto filter = BlurFilter::Make(2, 2);
  auto style = DropShadowStyle::Make(2, 2, 2, 2, Color::Black(), false);
  auto parentA = Layer::Make();
  auto parentB = Layer::Make();
  auto layerA = SolidLayer::Make();
  layerA->setWidth(32);
  layerA->setHeight(32);
  layerA->setColor(Color::Red());
  auto layerB = SolidLayer::Make();
  layerB->setWidth(32);
  layerB->setHeight(32);
  layerB->setColor(Color::Blue());
  layerB->setMatrix(Matrix::MakeTrans(48, 0));
  layerA->setFilters({filter});
  layerB->setFilters({filter});
  layerA->setLayerStyles({style});
  layerB->setLayerStyles({style});
  parentA->addChild(layerA);
  parentB->addChild(layerB);
  root->addChild(parentA);
  root->addChild(parentB);

  list.render(surface.get());
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Filtered);

  // A shared filter lowers every owner to Styled and every owner's ancestors to None.
  filter->setBlurrinessX(4.0f);
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Styled);
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Styled);
  EXPECT_EQ(StaticLevelOf(parentA.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(parentB.get()), Layer::StaticLevel::None);

  list.render(surface.get());
  layerB->setFilters({});
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Styled);
  EXPECT_EQ(StaticLevelOf(parentB.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(parentA.get()), Layer::StaticLevel::Filtered);

  list.render(surface.get());
  filter->setBlurrinessX(6.0f);
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Styled);
  EXPECT_EQ(StaticLevelOf(parentA.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(parentB.get()), Layer::StaticLevel::Filtered);

  list.render(surface.get());
  style->setOffsetX(4.0f);
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(parentA.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(parentB.get()), Layer::StaticLevel::None);

  list.render(surface.get());
  layerB->setLayerStyles({});
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(parentB.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(parentA.get()), Layer::StaticLevel::Filtered);

  list.render(surface.get());
  style->setColor(Color::Blue());
  EXPECT_EQ(StaticLevelOf(layerA.get()), Layer::StaticLevel::Content);
  EXPECT_EQ(StaticLevelOf(parentA.get()), Layer::StaticLevel::None);
  EXPECT_EQ(StaticLevelOf(layerB.get()), Layer::StaticLevel::Filtered);
  EXPECT_EQ(StaticLevelOf(parentB.get()), Layer::StaticLevel::Filtered);
}

TGFX_TEST(LayerCacheTest, AnimatedEffectsReuseOnlyTheStaticStages) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 256, 160);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  auto root = list.root();
  root->setPassThroughBackground(false);
  auto child = SolidLayer::Make();
  child->setWidth(64);
  child->setHeight(64);
  child->setMatrix(Matrix::MakeTrans(48, 48));
  child->setColor(Color::Red());
  root->addChild(child);
  auto filter = BlurFilter::Make(1, 1);
  auto style = DropShadowStyle::Make(20, 0, 0, 0, Color::Blue(), false);
  root->setFilters({filter});
  root->setLayerStyles({style});

  auto render = [&](Layer::StaticLevel level) {
    list.render(surface.get());
    context->flushAndSubmit();
    ExpectRenderedCache(root, level);
    auto key = SingleCacheKey(root);
    EXPECT_FALSE(key.empty());
    return key;
  };
  list.render(surface.get());
  auto filtered = render(Layer::StaticLevel::Filtered);

  // Outer bounds cross a resolution boundary. The styled image stays the same size.
  filter->setBlurrinessX(2);
  auto styled = render(Layer::StaticLevel::Styled);
  EXPECT_NE(styled, filtered);
  auto nearEdge = surface->getColor(120, 80).red;
  filter->setBlurrinessX(15);
  EXPECT_EQ(SingleCacheKey(root), styled);
  EXPECT_EQ(root->localBounds, nullptr);
  EXPECT_EQ(render(Layer::StaticLevel::Styled), styled);
  EXPECT_GT(surface->getColor(120, 80).red, nearEdge + 0.08f);

  filter->setBlurrinessX(1);
  style->setOffsetX(26);
  auto content = render(Layer::StaticLevel::Content);
  EXPECT_NE(content, styled);
  EXPECT_LT(surface->getColor(165, 80).blue, 0.05f);
  style->setOffsetX(72);
  EXPECT_EQ(SingleCacheKey(root), content);
  EXPECT_EQ(render(Layer::StaticLevel::Content), content);
  EXPECT_GT(surface->getColor(165, 80).blue, 0.95f);
  style->setOffsetX(20);
  EXPECT_EQ(render(Layer::StaticLevel::Content), content);
  EXPECT_EQ(render(Layer::StaticLevel::Filtered), filtered);

  child->setColor(Color::Green());
  EXPECT_EQ(root->subtreeCache, nullptr);
  list.render(surface.get());
  EXPECT_EQ(root->subtreeCache, nullptr);
  EXPECT_GT(surface->getColor(80, 80).green, 0.95f);
}

TGFX_TEST(LayerCacheTest, ContentCacheKeepsForegroundAboveChildren) {
  ContextScope scope;
  auto surface = Surface::Make(scope.getContext(), 128, 128);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(256);
  auto layer = VectorLayer::Make();
  auto rect = Rectangle::Make();
  rect->setSize({32, 32});
  rect->setPosition({16, 16});
  auto fill = FillStyle::Make(SolidColor::Make(Color::Red()));
  fill->setPlacement(LayerPlacement::Foreground);
  layer->setContents({rect, fill});
  auto child = SolidLayer::Make();
  child->setWidth(64);
  child->setHeight(64);
  child->setColor(Color::Blue());
  layer->addChild(child);
  auto style = DropShadowStyle::Make(0, 0, 0, 0, Color::Black(), false);
  layer->setLayerStyles({style});
  list.root()->addChild(layer);
  list.render(surface.get());
  for (float x : {1.0f, 2.0f}) {
    style->setOffsetX(x);
    list.render(surface.get());
    ExpectRenderedCache(layer.get(), Layer::StaticLevel::Content);
    EXPECT_GT(surface->getColor(16, 16).red, 0.95f);
    EXPECT_GT(surface->getColor(48, 48).blue, 0.95f);
  }
}

TGFX_TEST(LayerCacheTest, ContentCacheRejectsMismatchedStageReuse) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 128, 128);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  auto root = list.root();
  root->setPassThroughBackground(false);
  auto style = DropShadowStyle::Make(16, 0, 0, 0, Color::Blue(), false);
  root->setLayerStyles({style});
  auto child = SolidLayer::Make();
  child->setWidth(64);
  child->setHeight(64);
  child->setColor(Color::Red());
  child->setMatrix(Matrix::MakeTrans(16, 16));
  root->addChild(child);

  list.render(surface.get());
  list.render(surface.get());
  ExpectRenderedCache(root, Layer::StaticLevel::Filtered);
  style->setOffsetX(20);
  list.render(surface.get());
  context->flushAndSubmit();
  ExpectRenderedCache(root, Layer::StaticLevel::Content);
  EXPECT_FALSE(SingleCacheKey(root).empty());

  auto canvas = surface->getCanvas();
  DrawArgs args(context);
  args.subtreeCacheMaxSize = 2048;
  EXPECT_FALSE(root->drawWithSubtreeCache(args, canvas, Layer::StaticLevel::Content, 1.0f));
  args.partialCacheLayer = root;
  EXPECT_FALSE(root->drawWithSubtreeCache(args, canvas, Layer::StaticLevel::Styled, 1.0f));
  EXPECT_FALSE(root->drawWithSubtreeCache(args, canvas, Layer::StaticLevel::Filtered, 1.0f));
  args.recordingStyleContent = true;
  EXPECT_FALSE(root->drawWithSubtreeCache(args, canvas, Layer::StaticLevel::Content, 1.0f));
  args.recordingStyleContent = false;
  EXPECT_TRUE(root->drawWithSubtreeCache(args, canvas, Layer::StaticLevel::Content, 1.0f));
}

TGFX_TEST(LayerCacheTest, FractionalOriginStyledCacheAlignsPixelGrid) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 160, 160);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  auto root = list.root();

  auto layer = Layer::Make();
  layer->setBlendMode(BlendMode::Multiply);
  auto child = SolidLayer::Make();
  child->setWidth(64);
  child->setHeight(64);
  child->setColor(Color::Red());
  child->setMatrix(Matrix::MakeTrans(10.5f, 20.25f));
  layer->addChild(child);
  auto filter = BlurFilter::Make(2, 2);
  layer->setFilters({filter});
  root->addChild(layer);

  list.render(surface.get());
  list.render(surface.get());
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Filtered);

  filter->setBlurrinessX(4);
  list.render(surface.get());
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Styled);

  ASSERT_NE(layer->subtreeCache, nullptr);
  const auto& entries = layer->subtreeCache->cacheEntries;
  ASSERT_EQ(entries.size(), 1u);
  EXPECT_EQ(entries.begin()->first, 64);
  const auto& matrix = entries.begin()->second.imageMatrix;
  EXPECT_EQ(matrix, Matrix::MakeTrans(10, 20));
}

TGFX_TEST(LayerCacheTest, LastFilterRemovalPromotesToFiltered) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 128, 128);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(2048);
  auto root = list.root();
  root->setPassThroughBackground(false);
  auto child = SolidLayer::Make();
  child->setWidth(32);
  child->setHeight(32);
  child->setColor(Color::Red());
  child->setMatrix(Matrix::MakeTrans(10.5f, 20.25f));
  root->addChild(child);
  auto style = DropShadowStyle::Make(2, 2, 2, 2, Color::Black(), false);
  root->setLayerStyles({style});
  auto filter = BlurFilter::Make(2, 2);
  root->setFilters({filter});
  auto render = [&](Layer::StaticLevel level) {
    list.render(surface.get());
    context->flushAndSubmit();
    ExpectRenderedCache(root, level);
    auto key = SingleCacheKey(root);
    EXPECT_FALSE(key.empty());
    return key;
  };
  list.render(surface.get());
  render(Layer::StaticLevel::Filtered);
  filter->setBlurrinessX(6);
  auto styled = render(Layer::StaticLevel::Styled);
  root->setFilters({BlurFilter::Make(3, 3)});
  EXPECT_EQ(render(Layer::StaticLevel::Styled), styled);

  root->setFilters({});
  EXPECT_EQ(StaticLevelOf(root), Layer::StaticLevel::Styled);
  render(Layer::StaticLevel::Filtered);
  root->setFilters({filter});
  EXPECT_EQ(render(Layer::StaticLevel::Styled), styled);

  // A simultaneous style change still invalidates the styled image.
  root->setFilters({});
  style->setOffsetX(4);
  render(Layer::StaticLevel::Content);
}

TGFX_TEST(LayerCacheTest, PerChildAlphaSkipsOnlyContentCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 128, 128);
  ASSERT_NE(surface, nullptr);
  DisplayList list;
  list.setRenderMode(RenderMode::Direct);
  list.setSubtreeCacheMaxSize(256);
  auto layer = Layer::Make();
  layer->setPassThroughBackground(true);
  layer->setAllowsGroupOpacity(false);
  layer->setAlpha(0.5f);
  auto shadow = DropShadowStyle::Make(4, 4, 2, 2, Color::Blue(), true);
  layer->setLayerStyles({shadow});
  auto child = SolidLayer::Make();
  child->setWidth(64);
  child->setHeight(64);
  child->setColor(Color::Red());
  layer->addChild(child);
  list.root()->addChild(layer);
  // Keep the root dynamic so it cannot hide the cache of the translucent layer.
  float x = 0;
  auto render = [&] {
    layer->setMatrix(Matrix::MakeTrans(++x, 10));
    list.render(surface.get());
    context->flushAndSubmit();
  };
  render();
  render();
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Filtered);
  EXPECT_FALSE(SingleCacheKey(layer.get()).empty());

  shadow->setOffsetX(8);
  EXPECT_EQ(StaticLevelOf(layer.get()), Layer::StaticLevel::Content);
  render();
  EXPECT_EQ(layer->subtreeCache, nullptr);
  render();
  ExpectRenderedCache(layer.get(), Layer::StaticLevel::Filtered);
  EXPECT_FALSE(SingleCacheKey(layer.get()).empty());
}
#endif

template <typename Setup>
static void CheckCachePixel(Setup setup, int x, int y, PMColor expected) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 200, 200);
  ASSERT_NE(surface, nullptr);
  auto render = [&](int cacheMaxSize) {
    DisplayList list;
    list.setRenderMode(RenderMode::Direct);
    list.setSubtreeCacheMaxSize(cacheMaxSize);
    auto parent = Layer::Make();
    list.root()->addChild(parent);
    setup(parent.get(), [&] { list.render(surface.get()); });
    return surface->getColor(x, y);
  };
  auto reference = render(0);
  auto cached = render(2048);
  auto check = [](PMColor actual, PMColor target) {
    EXPECT_NEAR(actual.red, target.red, 0.01f);
    EXPECT_NEAR(actual.green, target.green, 0.01f);
    EXPECT_NEAR(actual.blue, target.blue, 0.01f);
    EXPECT_NEAR(actual.alpha, target.alpha, 0.01f);
  };
  check(reference, expected);
  check(cached, reference);
}

template <typename Setup>
static void CheckAnimatedShadowPixel(Setup setup, float offsetX, int x, int y, PMColor expected) {
  auto animate = [&](Layer* parent, auto render) {
    setup(parent);
    auto style = DropShadowStyle::Make(0, 0, 0, 0, Color::Blue(), true);
    style->setBlendMode(BlendMode::SrcOver);
    parent->setLayerStyles({style});
    render();
    // Change only the style to exercise Content cache creation and reuse.
    style->setOffsetX(offsetX - 1);
    render();
    style->setOffsetX(offsetX);
    render();
  };
  CheckCachePixel(animate, x, y, expected);
}

static void SetupOverlappingChildren(Layer* parent) {
  parent->setPassThroughBackground(true);
  parent->setAllowsGroupOpacity(false);
  parent->setAlpha(0.5f);
  for (float offset : {16.0f, 40.0f}) {
    auto child = SolidLayer::Make();
    child->setWidth(48);
    child->setHeight(48);
    child->setColor(Color::Red());
    child->setMatrix(Matrix::MakeTrans(offset, offset));
    parent->addChild(child);
  }
}

TGFX_TEST(LayerCacheTest, LastFilterRemovalPreservesPerChildAlpha) {
  auto animate = [](Layer* parent, auto render) {
    SetupOverlappingChildren(parent);
    parent->setFilters({BlurFilter::Make(2, 2)});
    render();
    render();
    parent->setFilters({});
    render();
  };
  CheckCachePixel(animate, 52, 52, {0.75f, 0, 0, 0.75f});
}

TGFX_TEST(LayerCacheTest, NestedStyleRemovalPreservesShadow) {
  auto animate = [](Layer* parent, auto render) {
    auto shadow = DropShadowStyle::Make(80, 0, 0, 0, Color::Blue(), true);
    parent->setLayerStyles({shadow});
    auto group = Layer::Make();
    group->setLayerStyles({DropShadowStyle::Make(4, 4, 2, 2, Color::Black())});
    auto child = SolidLayer::Make();
    child->setWidth(40);
    child->setHeight(40);
    child->setColor(Color(1.0f, 0.0f, 0.0f, 0.001f));
    group->addChild(child);
    parent->addChild(group);
    render();
    render();
    group->setLayerStyles({});
    render();
  };
  CheckCachePixel(animate, 100, 20, {0, 0, 1, 1});
}

TGFX_TEST(LayerCacheTest, AnimatedStyleCachePreservesPerChildAlpha) {
  // The overlap receives two half-opacity draws.
  CheckAnimatedShadowPixel(SetupOverlappingChildren, 110, 52, 52, {0.75f, 0, 0, 0.75f});
}

TGFX_TEST(LayerCacheTest, AnimatedStyleCachePreservesMultiplyBlend) {
  auto setup = [](Layer* parent) {
    parent->setPassThroughBackground(false);
    auto child = SolidLayer::Make();
    child->setWidth(48);
    child->setHeight(48);
    child->setColor(Color::Red());
    child->setBlendMode(BlendMode::Multiply);
    parent->addChild(child);
  };
  // Red multiplied by the blue shadow below it is black.
  CheckAnimatedShadowPixel(setup, 8, 24, 24, {0, 0, 0, 1});
}

TGFX_TEST(LayerCacheTest, AnimatedStyleCachePreservesLowAlphaShadow) {
  auto setup = [](Layer* parent) {
    auto child = SolidLayer::Make();
    child->setWidth(40);
    child->setHeight(40);
    child->setColor(Color(1.0f, 0.0f, 0.0f, 0.001f));
    parent->addChild(child);
  };
  // The displaced shadow uses opaque geometry even below the image alpha threshold.
  CheckAnimatedShadowPixel(setup, 80, 100, 20, {0, 0, 1, 1});
}

}  // namespace tgfx
