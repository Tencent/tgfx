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

#include <array>
#include <utility>
#include <vector>
#include "gpu/AAType.h"
#include "gpu/DrawingManager.h"
#include "gpu/RectsVertexProvider.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ops/RectDrawOp.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/RenderFlags.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayList.h"
#include "tgfx/layers/ShapeLayer.h"
#include "tgfx/layers/ShapeStyle.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {

constexpr int Size = 128;
const auto Bounds = Rect::MakeWH(Size, Size);

std::shared_ptr<Image> MakeSource(Context* context) {
  auto surface = Surface::Make(context, Size, Size);
  if (surface == nullptr) {
    return nullptr;
  }
  surface->getCanvas()->clear(Color::Black());
  return surface->makeImageSnapshot();
}

void CheckBudget(Context* context, std::shared_ptr<Image> image, size_t layers, size_t limit) {
  SCOPED_TRACE(testing::Message() << "layers=" << layers << " limit=" << limit);
  ASSERT_NE(image, nullptr);
  auto manager = context->drawingManager();
  auto before = manager->pendingRenderTaskCount();
  auto sampling = SamplingOptions(FilterMode::Linear, MipmapMode::None);
  auto fp = FragmentProcessor::Make(std::move(image), FPArgs(context, 0, Bounds), sampling);
  ASSERT_NE(fp, nullptr);
  size_t sources = 0;
  size_t perlin = 0;
  for (FragmentProcessor::Iter it(fp.get()); auto child = it.next();) {
    auto name = child->name();
    perlin += name == "PerlinNoiseFragmentProcessor";
    sources += name == "TextureEffect" || name == "TiledTextureEffect";
  }
  EXPECT_EQ(sources, 1U);
  EXPECT_EQ(perlin, layers);
  auto provider = RectsVertexProvider::MakeFrom(context->drawingAllocator(), Bounds, AAType::None);
  auto op = RectDrawOp::Make(context, std::move(provider), RenderFlags::DisableAsyncTask);
  ASSERT_NE(op, nullptr);
  op->addColorFP(std::move(fp));
  op->setBlendMode(BlendMode::Src);
  const auto samplers = 1 + 2 * layers;
  EXPECT_EQ(op->fragmentSamplerCount(0), samplers);
  ASSERT_TRUE(manager->resolveSamplerBudget(op.get(), 0, limit));
  EXPECT_EQ(manager->pendingRenderTaskCount() - before, samplers > limit ? 1U : 0U);
  EXPECT_LE(op->fragmentSamplerCount(0), limit);
}

TGFX_TEST(NoiseFilterTest, SamplerBudget) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSource(context);
  ASSERT_NE(source, nullptr);
  const auto maxSamplers = static_cast<size_t>(context->shaderCaps()->maxFragmentSamplers);
  if (maxSamplers < 8) {
    GTEST_SKIP() << "Requires at least eight samplers.";
  }
  auto mono = NoiseFilter::MakeMono(6, 0.5f, Color::Red(), 42);
  auto multi = NoiseFilter::MakeMulti(6, 0.5f, 0.8f, 42);
  CheckBudget(context, mono->filterImage(source, 1, Bounds), 1, 8);
  CheckBudget(context, multi->filterImage(source, 1, Bounds), 1, 8);
  for (size_t limit : {8U, 16U}) {
    if (limit > maxSamplers) {
      continue;
    }
    auto image = source;
    for (size_t depth = 1; depth <= limit / 2; ++depth) {
      auto seed = 41.0f + static_cast<float>(depth);
      auto duo = NoiseFilter::MakeDuo(6, 0.5f, Color::Red(), Color::Green(), seed);
      image = duo->filterImage(image, 1, Bounds);
      CheckBudget(context, image, depth, limit);
    }
  }
}

using Pixel = std::array<uint8_t, 4>;

std::vector<Pixel> DrawLayers(Context* context,
                              const std::vector<std::shared_ptr<LayerFilter>>& filters) {
  auto surface = Surface::Make(context, Size, Size);
  if (surface == nullptr) {
    return {};
  }
  DisplayList list;
  auto layer = ShapeLayer::Make();
  Path path;
  path.addRect(Bounds);
  layer->setPath(path);
  layer->setFillStyle(ShapeStyle::Make(Color::Black()));
  layer->setMatrix(Matrix::MakeTrans(0.375f, 0.125f));
  layer->setAllowsEdgeAntialiasing(false);
  layer->setFilters(filters);
  list.root()->addChild(layer);
  list.render(surface.get());
  auto info = ImageInfo::Make(Size, Size, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<Pixel> pixels(Size * Size);
  if (!surface->readPixels(info, pixels.data())) {
    return {};
  }
  return pixels;
}

// On black, each opaque upper hit contributes blue. Compare with both single-layer draws
// at the same phase, allowing 0.1% of pixels to switch bands due to GPU precision.
TGFX_TEST(NoiseFilterTest, ChainedDuoFractionalTranslation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto first = NoiseFilter::MakeDuo(6, 0.5f, Color::Red(), Color::Green(), 42);
  auto second = NoiseFilter::MakeDuo(6, 0.5f, Color::Blue(), Color::White(), 43);
  auto lower = DrawLayers(context, {first});
  auto upper = DrawLayers(context, {second});
  auto both = DrawLayers(context, {first, second});
  ASSERT_FALSE(both.empty());
  ASSERT_EQ(lower.size(), both.size());
  ASSERT_EQ(upper.size(), both.size());
  int lowerHits = 0;
  int upperHits = 0;
  int mismatches = 0;
  constexpr int Margin = 16;
  for (int y = Margin; y < Size - Margin; ++y) {
    for (int x = Margin; x < Size - Margin; ++x) {
      auto i = static_cast<size_t>(y * Size + x);
      bool covered = upper[i][2] > 127;
      upperHits += covered;
      lowerHits += !covered && (lower[i][0] > 127 || lower[i][1] > 127);
      mismatches += both[i] != (covered ? upper[i] : lower[i]);
    }
  }
  EXPECT_GT(lowerHits, 100);
  EXPECT_GT(upperHits, 100);
  EXPECT_LE(mismatches, (Size - 2 * Margin) * (Size - 2 * Margin) / 1000);
}

// At full density the two equal colors cover every noise bucket. This isolates source
// sampling and compositing from the particular Perlin values on a backend.
TGFX_TEST(NoiseFilterTest, SharedSourceAlpha) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = Surface::Make(context, Size, Size);
  ASSERT_NE(source, nullptr);
  auto canvas = source->getCanvas();
  canvas->clear(Color::Transparent());
  Paint black;
  black.setColor(Color::FromRGBA(0, 0, 0, 128));
  canvas->drawRect(Rect::MakeXYWH(64, 0, 64, Size), black);
  auto red = Color::FromRGBA(255, 0, 0, 128);
  auto filter = NoiseFilter::MakeDuo(6, 1, red, red, 42);
  auto snapshot = source->makeImageSnapshot();
  auto image = filter->filterImage(snapshot, 1, Bounds);
  ASSERT_NE(image, nullptr);
  auto target = Surface::Make(context, Size, Size);
  ASSERT_NE(target, nullptr);
  auto info = ImageInfo::Make(Size, Size, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<Pixel> pixels(Size * Size);
  for (auto mode : {FilterMode::Nearest, FilterMode::Linear}) {
    target->getCanvas()->clear(Color::Transparent());
    target->getCanvas()->drawImage(image, -0.25f, 0.0f, SamplingOptions(mode, MipmapMode::None));
    ASSERT_TRUE(target->readPixels(info, pixels.data()));
    const auto& edge = pixels[Size * 32 + 63];
    const auto& inside = pixels[Size * 32 + 64];
    EXPECT_NEAR(edge[0], mode == FilterMode::Nearest ? 0 : 16, 1);
    EXPECT_NEAR(edge[3], mode == FilterMode::Nearest ? 0 : 46, 1);
    EXPECT_NEAR(inside[0], 64, 1);
    EXPECT_NEAR(inside[3], 160, 1);
  }

  auto checkBlend = [&](BlendMode mode, int expectedRed, int expectedAlpha) {
    SCOPED_TRACE(static_cast<int>(mode));
    filter->setBlendMode(mode);
    auto filtered = filter->filterImage(snapshot, 1, Bounds);
    ASSERT_NE(filtered, nullptr);
    target->getCanvas()->clear(Color::Transparent());
    target->getCanvas()->drawImage(filtered, 0, 0);
    ASSERT_TRUE(target->readPixels(info, pixels.data()));
    const auto& inside = pixels[Size * 32 + 64];
    EXPECT_NEAR(inside[0], expectedRed, 1);
    EXPECT_NEAR(inside[3], expectedAlpha, 1);
  };
  checkBlend(BlendMode::Clear, 0, 0);
  checkBlend(BlendMode::Src, 64, 64);
  checkBlend(BlendMode::Dst, 0, 128);
  checkBlend(BlendMode::DstIn, 0, 32);
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
UniqueKey FilterKey(std::shared_ptr<Image> source, const std::shared_ptr<NoiseFilter>& filter) {
  auto image = filter->filterImage(std::move(source), 1, Bounds);
  PictureRecorder recorder;
  recorder.beginRecording()->drawImage(image);
  auto picture = recorder.finishRecordingAsPicture();
  EXPECT_TRUE(picture && picture->getContentHash().isValid());
  return image ? image->getImageKey() : UniqueKey{};
}

TGFX_TEST(NoiseFilterTest, ContentKeys) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSource(context);
  ASSERT_NE(source, nullptr);
  auto duo = NoiseFilter::MakeDuo(6, 0.5f, Color::Red(), Color::Green(), 42);
  auto key = FilterKey(source, duo);
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, FilterKey(source, duo));
  duo->setFirstColor(Color::White());
  auto changed = FilterKey(source, duo);
  EXPECT_NE(key, changed);
  duo->setSecondColor(Color::Blue());
  auto updated = FilterKey(source, duo);
  EXPECT_NE(updated, changed);
  EXPECT_EQ(updated,
            FilterKey(source, NoiseFilter::MakeDuo(6, 0.5f, Color::White(), Color::Blue(), 42)));
  duo->setSeed(43);
  auto reseeded = FilterKey(source, duo);
  EXPECT_NE(updated, reseeded);
  duo->setDensity(0.25f);
  auto sparse = FilterKey(source, duo);
  EXPECT_NE(reseeded, sparse);
  duo->setBlendMode(BlendMode::Multiply);
  EXPECT_NE(sparse, FilterKey(source, duo));
  EXPECT_FALSE(FilterKey(source, NoiseFilter::MakeMono(6, 0.5f, Color::Red(), 42)).empty());
  EXPECT_FALSE(FilterKey(source, NoiseFilter::MakeMulti(6, 0.5f, 0.8f, 42)).empty());
}
#endif
}  // namespace
}  // namespace tgfx
