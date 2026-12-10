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
/////////////////////////////////////////////////////////////////////////////////////////////////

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
#include "tgfx/layers/filters/TextureFilter.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/layerstyles/NoiseStyle.h"
#include "utils/ContextScope.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {

constexpr int ProbeWidth = 1600;
constexpr int ProbeHeight = 1000;
constexpr float ProbeZoom = 256.0f;
constexpr float ProbeLayerSize = 180.0f;

struct ProbeCase {
  bool noise = false;
  bool blur = false;
  bool texture = false;
};

void ConfigureScene(DisplayList* displayList, const ProbeCase& probeCase,
                    std::shared_ptr<ShapeLayer>* layerOut) {
  auto background = ShapeLayer::Make();
  Path backgroundPath = {};
  backgroundPath.addRect(Rect::MakeWH(1200.0f, 900.0f));
  background->setPath(backgroundPath);
  background->setFillStyle(ShapeStyle::Make(Color::FromRGBA(225, 220, 210, 255)));
  background->setMatrix(Matrix::MakeTrans(200.0f, 50.0f));
  auto layer = ShapeLayer::Make();
  Path path = {};
  path.addRRect(RRect::MakeRectXY(Rect::MakeWH(ProbeLayerSize, ProbeLayerSize), 36.0f, 36.0f));
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 220, 255)));
  std::vector<std::shared_ptr<LayerFilter>> filters = {};
  if (probeCase.blur) {
    filters.push_back(BlurFilter::Make(10.0f, 10.0f));
  }
  if (probeCase.noise) {
    filters.push_back(NoiseFilter::MakeMono(0.5f, 1.0f, Color::Black(), 0.0f));
  }
  if (probeCase.texture) {
    filters.push_back(TextureFilter::Make(4.0f, 4.0f, 8.0f, 0, true));
  }
  layer->setFilters(filters);
  layer->setLayerStyles({GlassStyle::Make(80.0f, 50.0f, 30.0f, 50.0f, 0.0f, 135.0f, 50.0f),
                         NoiseStyle::MakeMulti(0.5f, 0.3f, 0.5f, 0.0f)});
  layer->setMatrix(
      Matrix::MakeTrans(800.0f - ProbeLayerSize * 0.5f, 500.0f - ProbeLayerSize * 0.5f));
  displayList->root()->addChild(background);
  displayList->root()->addChild(layer);
  *layerOut = layer;
}

void ConfigureList(DisplayList* displayList, RenderMode mode) {
  displayList->setRenderMode(mode);
  displayList->setTileSize(256);
  displayList->setMaxTileCount(1024);
  displayList->setTileUpdateMode(TileUpdateMode::Smooth);
  displayList->setSubtreeCacheMaxSize(0);
}

void RunStatic(const ProbeCase& probeCase, RenderMode mode) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, ProbeWidth, ProbeHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  ConfigureList(&displayList, mode);
  std::shared_ptr<ShapeLayer> layer = nullptr;
  ConfigureScene(&displayList, probeCase, &layer);
  displayList.setZoomScale(ProbeZoom);
  displayList.setContentOffset(ProbeWidth * 0.5f - 800.0f * ProbeZoom,
                               ProbeHeight * 0.5f - 500.0f * ProbeZoom);
  for (int index = 0; index < 2; ++index) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  std::vector<double> times = {};
  for (int index = 0; index < 4; ++index) {
    auto start = std::chrono::steady_clock::now();
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    times.push_back(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                            std::chrono::steady_clock::now() - start)
                                            .count()) /
                    1000.0);
  }
  std::sort(times.begin(), times.end());
  double total = 0;
  for (auto value : times) total += value;
  auto average = total / static_cast<double>(times.size());
  std::cout << "TEXTURESTACK result=static noise=" << probeCase.noise << " blur=" << probeCase.blur
            << " texture=" << probeCase.texture
            << " mode=" << (mode == RenderMode::Tiled ? "tiled" : "direct") << " avgMs=" << average
            << " p50Ms=" << times[times.size() / 2] << " maxMs=" << times.back() << std::endl;
}

void RunDrag(const ProbeCase& probeCase) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, ProbeWidth, ProbeHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  ConfigureList(&displayList, RenderMode::Tiled);
  std::shared_ptr<ShapeLayer> layer = nullptr;
  ConfigureScene(&displayList, probeCase, &layer);
  constexpr float StartZoom = 8.64f;
  constexpr int Steps = 20;
  for (int index = 0; index <= Steps; ++index) {
    auto t = static_cast<float>(index) / static_cast<float>(Steps);
    auto zoom = StartZoom * std::pow(ProbeZoom / StartZoom, t);
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(ProbeWidth * 0.5f - 800.0f * zoom,
                                 ProbeHeight * 0.5f - 500.0f * zoom);
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  int refineFrames = 0;
  while (displayList.hasContentChanged() && refineFrames < 60) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    ++refineFrames;
  }
  constexpr float BaseX = 800.0f - ProbeLayerSize * 0.5f;
  constexpr float BaseY = 500.0f - ProbeLayerSize * 0.5f;
  std::vector<double> times = {};
  for (int index = 0; index < 6; ++index) {
    layer->setMatrix(Matrix::MakeTrans(BaseX + index * 2.0f, BaseY));
    auto start = std::chrono::steady_clock::now();
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    times.push_back(static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                            std::chrono::steady_clock::now() - start)
                                            .count()) /
                    1000.0);
  }
  auto sorted = times;
  std::sort(sorted.begin(), sorted.end());
  double total = 0;
  for (auto value : times) total += value;
  auto average = total / static_cast<double>(times.size());
  std::cout << "TEXTURESTACK result=drag noise=" << probeCase.noise << " blur=" << probeCase.blur
            << " texture=" << probeCase.texture << " refineFrames=" << refineFrames
            << " avgMs=" << average << " p50Ms=" << sorted[sorted.size() / 2]
            << " maxMs=" << sorted.back() << std::endl;
}

}  // namespace

TGFX_TEST(Issue4544TextureStack, TextureAblationAt25600) {
  const ProbeCase cases[] = {{true, false, false},
                             {false, false, true},
                             {true, false, true},
                             {false, true, true},
                             {true, true, true}};
  for (auto& probeCase : cases) {
    RunStatic(probeCase, RenderMode::Direct);
    RunStatic(probeCase, RenderMode::Tiled);
    RunDrag(probeCase);
  }
}

}  // namespace tgfx

namespace tgfx {
namespace {

std::vector<uint8_t> ReadProbePixels(Surface* surface) {
  auto info =
      ImageInfo::Make(ProbeWidth, ProbeHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<uint8_t> pixels(static_cast<size_t>(ProbeWidth * ProbeHeight * 4));
  EXPECT_TRUE(surface->readPixels(info, pixels.data()));
  return pixels;
}

void SaveProbeImage(const std::vector<uint8_t>& pixels, const std::string& key) {
  auto info =
      ImageInfo::Make(ProbeWidth, ProbeHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto pixmap = Pixmap(info, const_cast<uint8_t*>(pixels.data()));
  SaveImage(pixmap, key);
}

int MaxProbeDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b,
                 size_t* differentOut = nullptr) {
  auto size = std::min(a.size(), b.size());
  int maxDiff = 0;
  size_t different = 0;
  int minX = ProbeWidth;
  int minY = ProbeHeight;
  int maxX = 0;
  int maxY = 0;
  for (size_t index = 0; index + 3 < size; index += 4) {
    int diff = 0;
    for (size_t channel = 0; channel < 4; ++channel) {
      auto value = static_cast<int>(a[index + channel]) - static_cast<int>(b[index + channel]);
      diff = std::max(diff, value < 0 ? -value : value);
    }
    if (diff > 3) {
      ++different;
      auto pixel = static_cast<int>(index / 4);
      auto x = pixel % ProbeWidth;
      auto y = pixel / ProbeWidth;
      minX = std::min(minX, x);
      minY = std::min(minY, y);
      maxX = std::max(maxX, x);
      maxY = std::max(maxY, y);
    }
    maxDiff = std::max(maxDiff, diff);
  }
  std::cout << "TEXTURESTACK visual differentPixels=" << different << " maxDiff=" << maxDiff
            << " bbox=(" << minX << "," << minY << "," << maxX << "," << maxY << ")" << std::endl;
  if (differentOut != nullptr) {
    *differentOut = different;
  }
  return maxDiff;
}

void RunBlurTextureVisual(const ProbeCase& probeCase, const std::string& label) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, ProbeWidth, ProbeHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  ConfigureList(&displayList, RenderMode::Tiled);
  std::shared_ptr<ShapeLayer> layer = nullptr;
  ConfigureScene(&displayList, probeCase, &layer);
  constexpr float StartZoom = 8.64f;
  constexpr int Steps = 20;
  for (int index = 0; index <= Steps; ++index) {
    auto t = static_cast<float>(index) / static_cast<float>(Steps);
    auto zoom = StartZoom * std::pow(ProbeZoom / StartZoom, t);
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(ProbeWidth * 0.5f - 800.0f * zoom,
                                 ProbeHeight * 0.5f - 500.0f * zoom);
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  auto first = ReadProbePixels(surface.get());
  SaveProbeImage(first, "Issue4544TextureStack/" + label + "_first");
  int refineFrames = 0;
  while (displayList.hasContentChanged() && refineFrames < 60) {
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    ++refineFrames;
  }
  auto converged = ReadProbePixels(surface.get());
  SaveProbeImage(converged, "Issue4544TextureStack/" + label + "_converged");
  constexpr float BaseX = 800.0f - ProbeLayerSize * 0.5f;
  constexpr float BaseY = 500.0f - ProbeLayerSize * 0.5f;
  layer->setMatrix(Matrix::MakeTrans(BaseX + 2.0f, BaseY));
  displayList.render(surface.get(), true);
  context->flushAndSubmit(true);
  auto dragged = ReadProbePixels(surface.get());
  SaveProbeImage(dragged, "Issue4544TextureStack/" + label + "_dragged");

  auto directSurface = Surface::Make(context, ProbeWidth, ProbeHeight);
  ASSERT_TRUE(directSurface != nullptr);
  DisplayList directList;
  ConfigureList(&directList, RenderMode::Direct);
  ConfigureScene(&directList, probeCase, &layer);
  directList.setZoomScale(ProbeZoom);
  directList.setContentOffset(ProbeWidth * 0.5f - 800.0f * ProbeZoom,
                              ProbeHeight * 0.5f - 500.0f * ProbeZoom);
  directList.render(directSurface.get(), true);
  directList.render(directSurface.get(), true);
  context->flushAndSubmit(true);
  auto direct = ReadProbePixels(directSurface.get());
  SaveProbeImage(direct, "Issue4544TextureStack/" + label + "_direct");

  std::cout << "TEXTURESTACK visual case=" << label << " refineFrames=" << refineFrames
            << std::endl;
  MaxProbeDiff(first, converged);
  MaxProbeDiff(converged, direct);
  MaxProbeDiff(dragged, direct);
}

}  // namespace

TGFX_TEST(Issue4544TextureStack, BlurTextureVisual) {
  RunBlurTextureVisual({false, true, true}, "blur_texture");
  RunBlurTextureVisual({true, true, true}, "noise_blur_texture");
}

}  // namespace tgfx
