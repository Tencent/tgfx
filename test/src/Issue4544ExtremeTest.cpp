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
#include <iostream>
#include <string>
#include <vector>
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "tgfx/layers/filters/TextureFilter.h"
#include "tgfx/layers/layerstyles/BackgroundBlurStyle.h"
#include "tgfx/layers/layerstyles/DropShadowStyle.h"
#include "tgfx/layers/layerstyles/GlassStyle.h"
#include "tgfx/layers/layerstyles/InnerShadowStyle.h"
#include "tgfx/layers/layerstyles/NoiseStyle.h"
#include "utils/ContextScope.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

constexpr int ExtremeSurfaceWidth = 1600;
constexpr int ExtremeSurfaceHeight = 1000;
constexpr float ExtremeZoom = 256.0f;
constexpr float ExtremeLayerSize = 180.0f;

double ExtremeResidentMB() {
#ifdef __APPLE__
  mach_task_basic_info info = {};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                &count) != KERN_SUCCESS) {
    return 0.0;
  }
  return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
  return 0.0;
#endif
}

struct ExtremeEffects {
  std::string label = "";
  bool noise = false;
  bool blur = false;
  bool glass = false;
  bool dropShadow = false;
  bool innerShadow = false;
  bool texture = false;
  bool backgroundBlur = false;
  bool grain = false;
};

void RunExtremeCase(const ExtremeEffects& effects, RenderMode mode, int frames,
                    double* averageMs) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, ExtremeSurfaceWidth, ExtremeSurfaceHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  displayList.setRenderMode(mode);
  displayList.setTileSize(256);
  displayList.setMaxTileCount(1024);
  displayList.setTileUpdateMode(TileUpdateMode::Immediate);
  displayList.setZoomScale(ExtremeZoom);
  displayList.setContentOffset(ExtremeSurfaceWidth * 0.5f - 800.0f * ExtremeZoom,
                               ExtremeSurfaceHeight * 0.5f - 500.0f * ExtremeZoom);
  displayList.setSubtreeCacheMaxSize(0);

  auto background = ShapeLayer::Make();
  Path backgroundPath = {};
  backgroundPath.addRect(Rect::MakeWH(1200.0f, 900.0f));
  background->setPath(backgroundPath);
  background->setFillStyle(ShapeStyle::Make(Color::FromRGBA(225, 220, 210, 255)));
  background->setMatrix(Matrix::MakeTrans(200.0f, 50.0f));
  auto layer = ShapeLayer::Make();
  Path path = {};
  path.addRRect(RRect::MakeRectXY(Rect::MakeWH(ExtremeLayerSize, ExtremeLayerSize), 36.0f, 36.0f));
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 220, 255)));
  std::vector<std::shared_ptr<LayerFilter>> filters = {};
  // Ardot's engine order puts the foreground blur before the noise filters; a noise result is
  // therefore never downsampled by that blur. Keep the matrix on the same order.
  if (effects.blur) {
    filters.push_back(BlurFilter::Make(10.0f, 10.0f));
  }
  if (effects.noise) {
    filters.push_back(NoiseFilter::MakeMono(0.5f, 1.0f, Color::Black(), 0.0f));
  }
  if (effects.grain) {
    filters.push_back(TextureFilter::Make(4.0f, 4.0f, 8.0f, 0, true));
  }
  layer->setFilters(filters);
  std::vector<std::shared_ptr<LayerStyle>> styles = {};
  if (effects.glass) {
    styles.push_back(GlassStyle::Make(80.0f, 50.0f, 30.0f, 50.0f, 0.0f, 135.0f, 50.0f));
  }
  if (effects.dropShadow) {
    styles.push_back(DropShadowStyle::Make(0.0f, 8.0f, 30.0f, 30.0f, Color::Black(), true));
  }
  if (effects.innerShadow) {
    styles.push_back(InnerShadowStyle::Make(0.0f, 6.0f, 20.0f, 20.0f, Color::Black()));
  }
  if (effects.texture) {
    styles.push_back(NoiseStyle::MakeMulti(0.5f, 0.3f, 0.5f, 0.0f));
  }
  if (effects.backgroundBlur) {
    styles.push_back(BackgroundBlurStyle::Make(10.0f, 10.0f));
  }
  layer->setLayerStyles(styles);
  layer->setMatrix(Matrix::MakeTrans(800.0f - ExtremeLayerSize * 0.5f,
                                     500.0f - ExtremeLayerSize * 0.5f));
  displayList.root()->addChild(background);
  displayList.root()->addChild(layer);

  auto rssStart = ExtremeResidentMB();
  for (int index = 0; index < 2; ++index) {
    layer->setMatrix(Matrix::MakeTrans(800.0f - ExtremeLayerSize * 0.5f + index,
                                       500.0f - ExtremeLayerSize * 0.5f));
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
  }
  std::vector<double> frameTimes = {};
  for (int index = 0; index < frames; ++index) {
    layer->setMatrix(Matrix::MakeTrans(800.0f - ExtremeLayerSize * 0.5f + index * 2,
                                       500.0f - ExtremeLayerSize * 0.5f));
    auto start = std::chrono::steady_clock::now();
    displayList.render(surface.get(), true);
    context->flushAndSubmit(true);
    auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                       std::chrono::steady_clock::now() - start)
                       .count();
    frameTimes.push_back(static_cast<double>(elapsed) / 1000.0);
  }
  auto rssEnd = ExtremeResidentMB();
  auto sorted = frameTimes;
  std::sort(sorted.begin(), sorted.end());
  double total = 0;
  for (auto value : frameTimes) {
    total += value;
  }
  auto average = total / static_cast<double>(frameTimes.size());
  if (averageMs != nullptr) {
    *averageMs = average;
  }
  std::cout << "ISSUE4544 mode=" << (mode == RenderMode::Tiled ? "tiled" : "direct")
            << " case=" << effects.label << " zoom=25600% frames=" << frames
            << " fps=" << (1000.0 / average) << " avgMs=" << average
            << " p50Ms=" << sorted[sorted.size() / 2]
            << " p95Ms=" << sorted[static_cast<size_t>(0.95 * static_cast<double>(sorted.size() - 1))]
            << " maxMs=" << sorted.back() << " rssStartMB=" << rssStart
            << " rssEndMB=" << rssEnd << " rssDeltaMB=" << (rssEnd - rssStart) << std::endl;
}

}  // namespace

// Permanent reproduction for issue 4544: a 180x180 rounded rect at 25600% zoom, moving, across the
// effect combinations used by the editor. Direct is the interaction path; Tiled is measured for the
// all-effects case. Each Direct case must stay under a catastrophic-frame bound.
TGFX_TEST(Issue4544ExtremeTest, EffectMatrixAt25600Percent) {
  const char* effectNames[8] = {"noise", "blur", "glass", "drop", "inner", "texture",
                                "background_blur", "grain"};
  int combinationCount = 0;
  double slowest = 0;
  std::string slowestLabel;
  for (int mask = 0; mask < 256; ++mask) {
    int effectCount = 0;
    for (int bit = 0; bit < 8; ++bit) {
      if ((mask & (1 << bit)) != 0) {
        ++effectCount;
      }
    }
    if (effectCount < 3) {
      continue;
    }
    ExtremeEffects effects = {};
    for (int bit = 0; bit < 8; ++bit) {
      if ((mask & (1 << bit)) == 0) {
        continue;
      }
      if (!effects.label.empty()) {
        effects.label += "+";
      }
      effects.label += effectNames[bit];
    }
    effects.noise = (mask & (1 << 0)) != 0;
    effects.blur = (mask & (1 << 1)) != 0;
    effects.glass = (mask & (1 << 2)) != 0;
    effects.dropShadow = (mask & (1 << 3)) != 0;
    effects.innerShadow = (mask & (1 << 4)) != 0;
    effects.texture = (mask & (1 << 5)) != 0;
    effects.backgroundBlur = (mask & (1 << 6)) != 0;
    effects.grain = (mask & (1 << 7)) != 0;
    ++combinationCount;
    double average = 0;
    RunExtremeCase(effects, RenderMode::Direct, 2, &average);
    if (average > slowest) {
      slowest = average;
      slowestLabel = effects.label;
    }
    EXPECT_LT(average, 200.0) << effects.label << " at 25600% must not take a catastrophic frame";
  }
  EXPECT_EQ(combinationCount, 219);
  std::cout << "ISSUE4544 MATRIX combinations=" << combinationCount
            << " slowestMs=" << slowest << " slowestCase=" << slowestLabel << std::endl;
}


namespace {

void RunZoomCase(RenderMode mode) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, ExtremeSurfaceWidth, ExtremeSurfaceHeight);
  ASSERT_TRUE(surface != nullptr);
  DisplayList displayList;
  displayList.setRenderMode(mode);
  displayList.setTileSize(256);
  displayList.setMaxTileCount(1024);
  displayList.setTileUpdateMode(TileUpdateMode::Smooth);
  displayList.setSubtreeCacheMaxSize(0);
  auto background = ShapeLayer::Make();
  Path backgroundPath = {};
  backgroundPath.addRect(Rect::MakeWH(1200.0f, 900.0f));
  background->setPath(backgroundPath);
  background->setFillStyle(ShapeStyle::Make(Color::FromRGBA(225, 220, 210, 255)));
  background->setMatrix(Matrix::MakeTrans(200.0f, 50.0f));
  auto layer = ShapeLayer::Make();
  Path path = {};
  path.addRRect(RRect::MakeRectXY(Rect::MakeWH(ExtremeLayerSize, ExtremeLayerSize), 36.0f, 36.0f));
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::FromRGBA(80, 160, 220, 255)));
  layer->setFilters({BlurFilter::Make(10.0f, 10.0f),
                     NoiseFilter::MakeMono(0.5f, 1.0f, Color::Black(), 0.0f)});
  layer->setLayerStyles({GlassStyle::Make(80.0f, 50.0f, 30.0f, 50.0f, 0.0f, 135.0f, 50.0f),
                         NoiseStyle::MakeMulti(0.5f, 0.3f, 0.5f, 0.0f)});
  layer->setMatrix(Matrix::MakeTrans(710.0f, 410.0f));
  displayList.root()->addChild(background);
  displayList.root()->addChild(layer);
  constexpr float StartZoom = 8.64f;
  constexpr float EndZoom = 256.0f;
  constexpr int Steps = 20;
  std::vector<double> times = {};
  for (int index = 0; index <= Steps; ++index) {
    auto t = static_cast<float>(index) / static_cast<float>(Steps);
    auto zoom = StartZoom * std::pow(EndZoom / StartZoom, t);
    displayList.setZoomScale(zoom);
    displayList.setContentOffset(ExtremeSurfaceWidth * 0.5f - 800.0f * zoom,
                                 ExtremeSurfaceHeight * 0.5f - 500.0f * zoom);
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
  std::cout << "ISSUE4544 ZOOM mode=" << (mode == RenderMode::Tiled ? "tiled" : "direct")
            << " frames=" << times.size() << " avgMs=" << average
            << " p50Ms=" << times[times.size() / 2] << " maxMs=" << times.back() << std::endl;
}

}  // namespace

TGFX_TEST(Issue4544ExtremeTest, ZoomAnimationAt25600Percent) {
  RunZoomCase(RenderMode::Direct);
  RunZoomCase(RenderMode::Tiled);
}


}  // namespace tgfx
