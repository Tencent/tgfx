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
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Surface.h"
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

// Check a single filter without assuming anything about how its input image is expanded.
void CheckNoiseEvaluation(Context* context, const std::shared_ptr<Image>& source,
                          const std::shared_ptr<NoiseFilter>& filter) {
  ASSERT_NE(filter, nullptr);
  auto image = filter->filterImage(source, 1, Bounds);
  ASSERT_NE(image, nullptr);
  auto args = FPArgs(context, 0, Bounds);
  auto fp = FragmentProcessor::Make(image, args, SamplingOptions());
  ASSERT_NE(fp, nullptr);
  size_t perlinCount = 0;
  for (FragmentProcessor::Iter it(fp.get()); auto child = it.next();) {
    if (child->name() == "PerlinNoiseFragmentProcessor") {
      ++perlinCount;
    }
  }
  EXPECT_EQ(perlinCount, 1U);
#ifdef TGFX_TEST_ACCESS_PRIVATE
  auto shader = filter->buildAtShift(1, Point::Make(Bounds.centerX(), Bounds.centerY()));
  ASSERT_NE(shader, nullptr);
  auto overlay = FragmentProcessor::Make(shader, args);
  ASSERT_NE(overlay, nullptr);
  EXPECT_EQ(overlay->estimatedTotalTextureSamplers(), 2U);
#endif
}

TGFX_TEST(NoiseFilterTest, SinglePerlinEvaluation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = MakeSource(context);
  ASSERT_NE(source, nullptr);
  for (auto density : {0.5f, 1.0f}) {
    SCOPED_TRACE(density);
    CheckNoiseEvaluation(context, source, NoiseFilter::MakeMono(6, density, Color::Red(), 42));
    CheckNoiseEvaluation(context, source,
                         NoiseFilter::MakeDuo(6, density, Color::Red(), Color::Green(), 42));
    CheckNoiseEvaluation(context, source, NoiseFilter::MakeMulti(6, density, 0.8f, 42));
  }
}

// Equal colors at full density isolate the alpha of the overlay from individual Perlin samples.
TGFX_TEST(NoiseFilterTest, TranslucentOverlay) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = Surface::Make(context, Size, Size);
  ASSERT_NE(source, nullptr);
  source->getCanvas()->clear(Color::FromRGBA(0, 0, 0, 128));
  auto red = Color::FromRGBA(255, 0, 0, 128);
  auto filter = NoiseFilter::MakeDuo(6, 1, red, red, 42);
  auto image = filter->filterImage(source->makeImageSnapshot(), 1, Bounds);
  ASSERT_NE(image, nullptr);
  auto target = Surface::Make(context, Size, Size);
  ASSERT_NE(target, nullptr);
  target->getCanvas()->clear(Color::Transparent());
  target->getCanvas()->drawImage(image);
  auto info = ImageInfo::Make(Size, Size, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::vector<std::array<uint8_t, 4>> pixels(Size * Size);
  ASSERT_TRUE(target->readPixels(info, pixels.data()));
  for (const auto& pixel : pixels) {
    ASSERT_NEAR(pixel[0], 64, 1);
    ASSERT_EQ(pixel[1], 0);
    ASSERT_EQ(pixel[2], 0);
    ASSERT_NEAR(pixel[3], 160, 1);
  }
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
  auto multi = NoiseFilter::MakeMulti(6, 0.5f, 0.8f, 42);
  auto multiKey = FilterKey(source, multi);
  EXPECT_FALSE(multiKey.empty());
  multi->setOpacity(0.4f);
  EXPECT_NE(multiKey, FilterKey(source, multi));
}
#endif
}  // namespace
}  // namespace tgfx
