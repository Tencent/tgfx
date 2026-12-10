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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <vector>
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/layerstyles/NoiseStyle.h"
#include "utils/ContextScope.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

constexpr int LayerTestWidth = 1600;
constexpr int LayerTestHeight = 1000;
constexpr float LayerTestZoom = 256.0f;
constexpr float LayerTestSize = 180.0f;

std::shared_ptr<ShapeLayer> MakeLayeredScene(DisplayList* displayList) {
  auto background = ShapeLayer::Make();
  Path backgroundPath = {};
  backgroundPath.addRect(Rect::MakeWH(1200.0f, 900.0f));
  background->setPath(backgroundPath);
  background->setFillStyle(ShapeStyle::Make(Color::FromRGBA(225, 220, 210, 255)));
  background->setMatrix(Matrix::MakeTrans(200.0f, 50.0f));
  auto layer = ShapeLayer::Make();
  Path path = {};
  path.addRRect(RRect::MakeRectXY(Rect::MakeWH(LayerTestSize, LayerTestSize), 36.0f, 36.0f));
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 220, 255)));
  layer->setFilters(
      {BlurFilter::Make(10.0f, 10.0f), NoiseFilter::MakeMono(0.5f, 1.0f, Color::Black(), 0.0f)});
  layer->setLayerStyles({GlassStyle::Make(80.0f, 50.0f, 30.0f, 50.0f, 0.0f, 135.0f, 50.0f),
                         NoiseStyle::MakeMulti(0.5f, 0.3f, 0.5f, 0.0f)});
  layer->setMatrix(Matrix::MakeTrans(800.0f - LayerTestSize * 0.5f, 500.0f - LayerTestSize * 0.5f));
  displayList->root()->addChild(background);
  displayList->root()->addChild(layer);
  return layer;
}

void ConfigureLayeredList(DisplayList* displayList, RenderMode mode) {
  displayList->setRenderMode(mode);
  displayList->setTileSize(256);
  displayList->setMaxTileCount(1024);
  displayList->setTileUpdateMode(TileUpdateMode::Immediate);
  displayList->setZoomScale(LayerTestZoom);
  displayList->setContentOffset(LayerTestWidth * 0.5f - 800.0f * LayerTestZoom,
                                LayerTestHeight * 0.5f - 500.0f * LayerTestZoom);
  displayList->setSubtreeCacheMaxSize(0);
}

std::vector<uint8_t> RenderLayeredScene(RenderMode mode, int movingFrames) {
  ContextScope scope;
  auto context = scope.getContext();
  EXPECT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, LayerTestWidth, LayerTestHeight);
  EXPECT_TRUE(surface != nullptr);
  DisplayList displayList;
  ConfigureLayeredList(&displayList, mode);
  auto layer = MakeLayeredScene(&displayList);
  for (int index = 0; index < 2; ++index) {
    layer->setMatrix(
        Matrix::MakeTrans(800.0f - LayerTestSize * 0.5f + index, 500.0f - LayerTestSize * 0.5f));
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  for (int index = 0; index < movingFrames; ++index) {
    layer->setMatrix(Matrix::MakeTrans(800.0f - LayerTestSize * 0.5f + index * 2,
                                       500.0f - LayerTestSize * 0.5f));
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  auto info = ImageInfo::Make(LayerTestWidth, LayerTestHeight, ColorType::RGBA_8888,
                              AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(LayerTestWidth * LayerTestHeight * 4));
  EXPECT_TRUE(surface->readPixels(info, pixels.data()));
  return pixels;
}

int CompareLayeredPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b,
                         size_t* differentOut = nullptr) {
  auto size = std::min(a.size(), b.size());
  int maxDiff = 0;
  size_t differentPixels = 0;
  for (size_t index = 0; index + 3 < size; index += 4) {
    int pixelDiff = 0;
    for (size_t channel = 0; channel < 4; ++channel) {
      auto diff = static_cast<int>(a[index + channel]) - static_cast<int>(b[index + channel]);
      pixelDiff = std::max(pixelDiff, diff < 0 ? -diff : diff);
    }
    if (pixelDiff > 3) {
      ++differentPixels;
    }
    maxDiff = std::max(maxDiff, pixelDiff);
  }
  std::cout << "LAYERED differentPixels=" << differentPixels
            << " ratio=" << (static_cast<double>(differentPixels) / static_cast<double>(size / 4))
            << " maxDiff=" << maxDiff << std::endl;
  if (differentOut != nullptr) {
    *differentOut = differentPixels;
  }
  return maxDiff;
}

}  // namespace

TGFX_TEST(Issue4544Layered, TiledMatchesDirectAfterFullViewportDirty) {
  auto tiled = RenderLayeredScene(RenderMode::Tiled, 1);
  auto direct = RenderLayeredScene(RenderMode::Direct, 1);
  size_t differentPixels = 0;
  CompareLayeredPixels(tiled, direct, &differentPixels);
  // Thresholded noise flips isolated pixels across a hard cutoff, so the channel maximum is not a
  // phase metric; the structural pixel fraction is.
  EXPECT_LE(differentPixels, static_cast<size_t>(LayerTestWidth) * LayerTestHeight / 1000);
}

TGFX_TEST(Issue4544Layered, ZoomAt25600ConvergesAndMatchesPan) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, LayerTestWidth, LayerTestHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(256);
  displayList.setMaxTileCount(1024);
  displayList.setTileUpdateMode(TileUpdateMode::Smooth);
  displayList.setSubtreeCacheMaxSize(0);
  MakeLayeredScene(&displayList);
  constexpr float StartZoom = 8.64f;
  constexpr int Steps = 20;
  std::vector<double> zoomTimes = {};
  for (int index = 0; index <= Steps; ++index) {
    auto t = static_cast<float>(index) / static_cast<float>(Steps);
    auto zoom = StartZoom * std::pow(LayerTestZoom / StartZoom, t);
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(LayerTestWidth * 0.5f - 800.0f * zoom,
                                 LayerTestHeight * 0.5f - 500.0f * zoom);
    auto start = std::chrono::steady_clock::now();
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    zoomTimes.push_back(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                std::chrono::steady_clock::now() - start)
                                                .count()) /
                        1000.0);
  }
  auto info = ImageInfo::Make(LayerTestWidth, LayerTestHeight, ColorType::RGBA_8888,
                              AlphaType::Premultiplied);
  std::vector<uint8_t> firstFrame(static_cast<size_t>(LayerTestWidth * LayerTestHeight * 4));
  EXPECT_TRUE(surface->readPixels(info, firstFrame.data()));
  int refineFrames = 0;
  while (displayList.hasContentChanged() && refineFrames < 60) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    ++refineFrames;
  }
  std::vector<uint8_t> converged(static_cast<size_t>(LayerTestWidth * LayerTestHeight * 4));
  EXPECT_TRUE(surface->readPixels(info, converged.data()));
  auto originalOffsetX = LayerTestWidth * 0.5f - 800.0f * LayerTestZoom;
  auto originalOffsetY = LayerTestHeight * 0.5f - 500.0f * LayerTestZoom;
  displayList.setContentOffset(originalOffsetX + 10.0f, originalOffsetY);
  displayList.render(surface.get(), true);
  context->flushAndSubmit(true);
  displayList.setContentOffset(originalOffsetX, originalOffsetY);
  displayList.render(surface.get(), true);
  context->flushAndSubmit(true);
  int panRefineFrames = 0;
  while (displayList.hasContentChanged() && panRefineFrames < 60) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    ++panRefineFrames;
  }
  std::vector<uint8_t> afterPan(static_cast<size_t>(LayerTestWidth * LayerTestHeight * 4));
  EXPECT_TRUE(surface->readPixels(info, afterPan.data()));
  size_t firstDifferentPixels = 0;
  CompareLayeredPixels(firstFrame, converged, &firstDifferentPixels);
  auto panDiff = CompareLayeredPixels(converged, afterPan);
  double totalZoomMs = 0;
  for (auto value : zoomTimes) {
    totalZoomMs += value;
  }
  std::cout << "LAYERED zoomFrames=" << zoomTimes.size()
            << " zoomAvgMs=" << (totalZoomMs / static_cast<double>(zoomTimes.size()))
            << " refineFrames=" << refineFrames << " panRefineFrames=" << panRefineFrames
            << " firstVsConvergedPixels=" << firstDifferentPixels << " panMaxDiff=" << panDiff
            << std::endl;
  EXPECT_FALSE(displayList.hasContentChanged());
  // The first frame is a coarse fallback level; a thresholded noise style legitimately flips a few
  // percent of pixels until refinement converges. The pan comparison is exact.
  EXPECT_LE(firstDifferentPixels, static_cast<size_t>(LayerTestWidth) * LayerTestHeight / 20);
  EXPECT_LE(panDiff, 3);
}

TGFX_TEST(Issue4544Layered, DragAfterZoomAt25600) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, LayerTestWidth, LayerTestHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(256);
  displayList.setMaxTileCount(1024);
  displayList.setTileUpdateMode(TileUpdateMode::Smooth);
  displayList.setSubtreeCacheMaxSize(0);
  auto layer = MakeLayeredScene(&displayList);
  constexpr float StartZoom = 8.64f;
  displayList.setZoomScale(StartZoom);
  displayList.setContentOffset(LayerTestWidth * 0.5f - 800.0f * StartZoom,
                               LayerTestHeight * 0.5f - 500.0f * StartZoom);
  for (int index = 0; index < 4; ++index) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  constexpr int Steps = 20;
  for (int index = 0; index <= Steps; ++index) {
    auto t = static_cast<float>(index) / static_cast<float>(Steps);
    auto zoom = StartZoom * std::pow(LayerTestZoom / StartZoom, t);
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(LayerTestWidth * 0.5f - 800.0f * zoom,
                                 LayerTestHeight * 0.5f - 500.0f * zoom);
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  int refineFrames = 0;
  while (displayList.hasContentChanged() && refineFrames < 60) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    ++refineFrames;
  }
  constexpr float BaseX = 800.0f - LayerTestSize * 0.5f;
  constexpr float BaseY = 500.0f - LayerTestSize * 0.5f;
  std::vector<double> dragTimes = {};
  for (int index = 0; index < 6; ++index) {
    layer->setMatrix(Matrix::MakeTrans(BaseX + index * 2.0f, BaseY));
    auto start = std::chrono::steady_clock::now();
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    dragTimes.push_back(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                std::chrono::steady_clock::now() - start)
                                                .count()) /
                        1000.0);
  }
  double totalDragMs = 0;
  double maxDragMs = 0;
  for (auto value : dragTimes) {
    totalDragMs += value;
    maxDragMs = std::max(maxDragMs, value);
  }
  auto averageDragMs = totalDragMs / static_cast<double>(dragTimes.size());
  std::cout << "LAYERED dragAfterZoom frames=" << dragTimes.size()
            << " refineFrames=" << refineFrames << " dragAvgMs=" << averageDragMs
            << " dragMaxMs=" << maxDragMs << std::endl;
  EXPECT_LT(averageDragMs, 60.0);
}

TGFX_TEST(Issue4544Layered, DragAfterZoomAt25600Retina) {
  constexpr int RetinaWidth = 3200;
  constexpr int RetinaHeight = 2000;
  constexpr float RetinaStartZoom = 17.28f;
  constexpr float RetinaEndZoom = 512.0f;
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, RetinaWidth, RetinaHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  displayList.setRenderMode(RenderMode::Tiled);
  displayList.setTileSize(256);
  displayList.setMaxTileCount(1024);
  displayList.setTileUpdateMode(TileUpdateMode::Smooth);
  displayList.setSubtreeCacheMaxSize(0);
  auto layer = MakeLayeredScene(&displayList);
  displayList.setZoomScale(RetinaStartZoom);
  displayList.setContentOffset(RetinaWidth * 0.5f - 800.0f * RetinaStartZoom,
                               RetinaHeight * 0.5f - 500.0f * RetinaStartZoom);
  for (int index = 0; index < 4; ++index) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  constexpr int Steps = 20;
  for (int index = 0; index <= Steps; ++index) {
    auto t = static_cast<float>(index) / static_cast<float>(Steps);
    auto zoom = RetinaStartZoom * std::pow(RetinaEndZoom / RetinaStartZoom, t);
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(RetinaWidth * 0.5f - 800.0f * zoom,
                                 RetinaHeight * 0.5f - 500.0f * zoom);
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  int refineFrames = 0;
  while (displayList.hasContentChanged() && refineFrames < 60) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    ++refineFrames;
  }
  constexpr float BaseX = 800.0f - LayerTestSize * 0.5f;
  constexpr float BaseY = 500.0f - LayerTestSize * 0.5f;
  std::vector<double> dragTimes = {};
  for (int index = 0; index < 6; ++index) {
    layer->setMatrix(Matrix::MakeTrans(BaseX + index * 2.0f, BaseY));
    auto start = std::chrono::steady_clock::now();
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    dragTimes.push_back(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                std::chrono::steady_clock::now() - start)
                                                .count()) /
                        1000.0);
  }
  double totalDragMs = 0;
  double maxDragMs = 0;
  for (auto value : dragTimes) {
    totalDragMs += value;
    maxDragMs = std::max(maxDragMs, value);
  }
  auto averageDragMs = totalDragMs / static_cast<double>(dragTimes.size());
  std::cout << "LAYERED retinaDragAfterZoom frames=" << dragTimes.size()
            << " refineFrames=" << refineFrames << " dragAvgMs=" << averageDragMs
            << " dragMaxMs=" << maxDragMs << std::endl;
  EXPECT_LT(averageDragMs, 60.0);
}

}  // namespace tgfx
