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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>
#include "gpu/processors/FragmentProcessor.h"
#include "layers/NoiseDensityUtils.h"
#include "layers/NoiseFilterMath.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

constexpr int kWidth = 64;
constexpr int kHeight = 48;
constexpr float kNoiseSize = 12.0f;
constexpr float kNoiseSeed = 42.0f;
constexpr size_t kBytesPerPixel = 4;

enum class NoiseMode { Mono, Duo, Multi };

struct NoiseConfig {
  NoiseMode mode = NoiseMode::Mono;
  float density = 0.5f;
  float opacity = 1.0f;
  Color firstColor = Color::FromRGBA(236, 178, 72, 190);
  Color secondColor = Color::FromRGBA(42, 118, 224, 160);
};

struct RenderedImage {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels = {};
};

NoiseConfig MakeConfig(NoiseMode mode, float density) {
  NoiseConfig config = {};
  config.mode = mode;
  config.density = density;
  config.opacity = 0.6f;
  return config;
}

std::shared_ptr<Shader> MakeFusedOverlayShader(const NoiseConfig& config, float scale) {
  switch (config.mode) {
    case NoiseMode::Mono:
      return MakeMonoNoiseOverlayShader(kNoiseSize, scale, kNoiseSeed, config.density,
                                        config.firstColor);
    case NoiseMode::Duo:
      return MakeDuoNoiseOverlayShader(kNoiseSize, scale, kNoiseSeed, config.density,
                                       config.firstColor, config.secondColor);
    case NoiseMode::Multi:
      return MakeMultiNoiseOverlayShader(kNoiseSize, scale, kNoiseSeed, config.density,
                                         config.opacity);
  }
  return nullptr;
}

std::shared_ptr<Shader> MakeLegacyOverlayShader(const NoiseConfig& config, float scale) {
  auto noiseShader = MakeNoiseShader(kNoiseSize, scale, kNoiseSeed);
  if (noiseShader == nullptr) {
    return nullptr;
  }
  if (config.mode == NoiseMode::Mono) {
    auto darkMask = MakeDarkDensityFilter(noiseShader, config.density);
    if (darkMask == nullptr) {
      return nullptr;
    }
    return darkMask->makeWithColorFilter(ColorFilter::Blend(config.firstColor, BlendMode::SrcIn));
  }
  if (config.mode == NoiseMode::Duo) {
    auto darkMask = MakeDarkDensityFilter(noiseShader, config.density);
    auto brightMask = MakeBrightDensityFilter(noiseShader, config.density);
    if (darkMask == nullptr || brightMask == nullptr) {
      return nullptr;
    }
    auto dark =
        darkMask->makeWithColorFilter(ColorFilter::Blend(config.firstColor, BlendMode::SrcIn));
    auto bright =
        brightMask->makeWithColorFilter(ColorFilter::Blend(config.secondColor, BlendMode::SrcIn));
    if (dark == nullptr || bright == nullptr) {
      return nullptr;
    }
    return Shader::MakeBlend(BlendMode::SrcOver, std::move(dark), std::move(bright));
  }
  auto darkMask = MakeDarkDensityFilter(noiseShader, config.density);
  if (darkMask == nullptr) {
    return nullptr;
  }
  auto contrastNoise = noiseShader->makeWithColorFilter(ColorFilter::Matrix(NoiseContrastMatrix()));
  if (contrastNoise == nullptr) {
    return nullptr;
  }
  auto masked = Shader::MakeBlend(BlendMode::DstIn, std::move(contrastNoise), std::move(darkMask));
  if (masked == nullptr) {
    return nullptr;
  }
  return masked->makeWithColorFilter(ColorFilter::Matrix(NoiseAlphaScaleMatrix(config.opacity)));
}

std::shared_ptr<Image> MakeSolidImage() {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setColor(Color::FromRGBA(82, 151, 214));
  canvas->drawRect(Rect::MakeWH(static_cast<float>(kWidth), static_cast<float>(kHeight)), paint);
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), kWidth, kHeight);
}

RenderedImage ReadSurface(Surface* surface) {
  RenderedImage result = {};
  result.width = surface->width();
  result.height = surface->height();
  result.pixels.resize(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) *
                       kBytesPerPixel);
  auto info =
      ImageInfo::Make(result.width, result.height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, result.pixels.data())) {
    result.pixels.clear();
  }
  return result;
}

RenderedImage RenderShader(Context* context, std::shared_ptr<Shader> shader, float alpha) {
  auto surface = Surface::Make(context, kWidth, kHeight);
  if (surface == nullptr || shader == nullptr) {
    return {};
  }
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  Paint paint = {};
  paint.setBlendMode(BlendMode::Src);
  paint.setShader(std::move(shader));
  paint.setAlpha(alpha);
  canvas->drawPaint(paint);
  if (!context->flushAndSubmit(true)) {
    return {};
  }
  return ReadSurface(surface.get());
}

RenderedImage RenderImage(Context* context, std::shared_ptr<Image> image, const Point& offset) {
  auto surface = Surface::Make(context, kWidth, kHeight);
  if (surface == nullptr || image == nullptr) {
    return {};
  }
  auto* canvas = surface->getCanvas();
  canvas->clear(Color::Transparent());
  canvas->drawImage(std::move(image), offset.x, offset.y);
  if (!context->flushAndSubmit(true)) {
    return {};
  }
  return ReadSurface(surface.get());
}

size_t CountVisiblePixels(const RenderedImage& image) {
  size_t count = 0;
  for (size_t offset = 3; offset < image.pixels.size(); offset += kBytesPerPixel) {
    if (image.pixels[offset] != 0) {
      ++count;
    }
  }
  return count;
}

int MaxChannelDifference(const RenderedImage& first, const RenderedImage& second) {
  if (first.width != second.width || first.height != second.height ||
      first.pixels.size() != second.pixels.size() || first.pixels.empty()) {
    return 255;
  }
  int maximum = 0;
  for (size_t index = 0; index < first.pixels.size(); ++index) {
    auto difference =
        std::abs(static_cast<int>(first.pixels[index]) - static_cast<int>(second.pixels[index]));
    maximum = std::max(maximum, difference);
  }
  return maximum;
}

void CountNoiseProcessors(const FragmentProcessor* root, int* noiseCount, size_t* samplerCount) {
  *noiseCount = 0;
  *samplerCount = 0;
  for (FragmentProcessor::Iter iter(root); auto* processor = iter.next();) {
    if (processor->name() == "PerlinNoiseFragmentProcessor") {
      ++(*noiseCount);
    }
    *samplerCount += processor->numTextureSamplers();
  }
}

class LegacyNoiseFilter : public NoiseFilter {
 public:
  static std::shared_ptr<LegacyNoiseFilter> Make(const NoiseConfig& config, BlendMode blendMode) {
    return std::shared_ptr<LegacyNoiseFilter>(new LegacyNoiseFilter(config, blendMode));
  }

 protected:
  std::shared_ptr<Shader> onBuildBaseShader(float scale) override {
    return MakeLegacyOverlayShader(config, scale);
  }

 private:
  LegacyNoiseFilter(const NoiseConfig& config, BlendMode blendMode)
      : NoiseFilter(kNoiseSize, config.density, kNoiseSeed, blendMode), config(config) {
  }

  NoiseConfig config = {};
};

std::shared_ptr<NoiseFilter> MakeNoiseFilter(const NoiseConfig& config, BlendMode blendMode) {
  switch (config.mode) {
    case NoiseMode::Mono:
      return NoiseFilter::MakeMono(kNoiseSize, config.density, config.firstColor, kNoiseSeed,
                                   blendMode);
    case NoiseMode::Duo:
      return NoiseFilter::MakeDuo(kNoiseSize, config.density, config.firstColor, config.secondColor,
                                  kNoiseSeed, blendMode);
    case NoiseMode::Multi:
      return NoiseFilter::MakeMulti(kNoiseSize, config.density, config.opacity, kNoiseSeed,
                                    blendMode);
  }
  return nullptr;
}

}  // namespace

TGFX_TEST(NoiseFilterTest, SharedNoiseMathMatchesLegacyConstants) {
  constexpr std::array<float, 20> expectedLuma = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.2126f, 0.7152f, 0.0722f, 0.0f, 0.0f,
  };
  constexpr std::array<float, 20> expectedContrast = {
      2.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 2.0f, 0.0f, 0.0f, -0.5f,
      0.0f, 0.0f, 2.0f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
  };
  constexpr float opacity = 0.6f;
  std::array<float, 20> expectedAlphaScale = {
      1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,    0.0f,
      0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, opacity, 0.0f,
  };
  EXPECT_EQ(NoiseLumaMatrix(), expectedLuma);
  EXPECT_EQ(NoiseContrastMatrix(), expectedContrast);
  EXPECT_EQ(NoiseAlphaScaleMatrix(opacity), expectedAlphaScale);
  EXPECT_EQ(ComputeDarkBandThresholds(0.0f), std::make_pair(0.25f, 0.26f));
  EXPECT_EQ(ComputeDarkBandThresholds(0.5f), std::make_pair(0.13f, 0.38f));
  EXPECT_EQ(ComputeDarkBandThresholds(1.0f), std::make_pair(0.0f, 0.5f));
  EXPECT_EQ(ComputeBrightBandThresholds(0.0f), std::make_pair(0.74f, 0.75f));
  EXPECT_EQ(ComputeBrightBandThresholds(0.5f), std::make_pair(0.62f, 0.88f));
  EXPECT_EQ(ComputeBrightBandThresholds(1.0f), std::make_pair(0.5f, 1.0f));
}

TGFX_TEST(NoiseFilterTest, OverlayFusionUsesSingleNoiseEvaluation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  // MakeFusedOverlayShader uses the same overlay factories as NoiseFilter; verify each mode
  // evaluates the noise once.
  constexpr float densities[] = {0.5f, 1.0f};
  constexpr NoiseMode modes[] = {NoiseMode::Mono, NoiseMode::Duo, NoiseMode::Multi};
  for (auto mode : modes) {
    for (auto density : densities) {
      SCOPED_TRACE(static_cast<int>(mode));
      SCOPED_TRACE(density);
      auto config = MakeConfig(mode, density);
      auto fusedShader = MakeFusedOverlayShader(config, 1.0f);
      auto legacyShader = MakeLegacyOverlayShader(config, 1.0f);
      ASSERT_NE(fusedShader, nullptr);
      ASSERT_NE(legacyShader, nullptr);

      {
        FPArgs args(context, 0,
                    Rect::MakeWH(static_cast<float>(kWidth), static_cast<float>(kHeight)), 1.0f);
        auto fused = FragmentProcessor::Make(fusedShader, args);
        auto legacy = FragmentProcessor::Make(legacyShader, args);
        ASSERT_NE(fused, nullptr);
        ASSERT_NE(legacy, nullptr);

        int fusedNoiseCount = 0;
        int legacyNoiseCount = 0;
        size_t fusedSamplerCount = 0;
        size_t legacySamplerCount = 0;
        CountNoiseProcessors(fused.get(), &fusedNoiseCount, &fusedSamplerCount);
        CountNoiseProcessors(legacy.get(), &legacyNoiseCount, &legacySamplerCount);
        EXPECT_EQ(fusedNoiseCount, 1);
        EXPECT_EQ(fusedSamplerCount, 2U);
        EXPECT_LE(fusedNoiseCount, legacyNoiseCount);
        EXPECT_LE(fusedSamplerCount, legacySamplerCount);
        if (density < 1.0f) {
          EXPECT_GT(legacyNoiseCount, fusedNoiseCount);
          EXPECT_GT(legacySamplerCount, fusedSamplerCount);
        }
#ifdef TGFX_TEST_ACCESS_PRIVATE
        // Verify the public filter instances actually use the fused builders.
        auto publicFilter = MakeNoiseFilter(config, BlendMode::SrcOver);
        ASSERT_NE(publicFilter, nullptr);
        auto publicShader = publicFilter->buildAtShift(1.0f, Point::Zero());
        ASSERT_NE(publicShader, nullptr);
        auto publicProcessor = FragmentProcessor::Make(publicShader, args);
        ASSERT_NE(publicProcessor, nullptr);
        int publicNoiseCount = 0;
        size_t publicSamplerCount = 0;
        CountNoiseProcessors(publicProcessor.get(), &publicNoiseCount, &publicSamplerCount);
        EXPECT_EQ(publicNoiseCount, 1);
        EXPECT_EQ(publicSamplerCount, 2U);
#endif
      }

      auto rendered = RenderShader(context, fusedShader, 0.7f);
      ASSERT_FALSE(rendered.pixels.empty());
      EXPECT_GT(CountVisiblePixels(rendered), 0U);
    }
  }
}

TGFX_TEST(NoiseFilterTest, FusedNoiseOverlayMatchesLegacyShader) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  const Matrix transform = Matrix::MakeTrans(11.5f, 7.25f);
  constexpr float densities[] = {0.5f, 1.0f};
  constexpr NoiseMode modes[] = {NoiseMode::Mono, NoiseMode::Duo, NoiseMode::Multi};
  for (auto mode : modes) {
    for (auto density : densities) {
      SCOPED_TRACE(static_cast<int>(mode));
      SCOPED_TRACE(density);
      auto config = MakeConfig(mode, density);
      auto fusedShader = MakeFusedOverlayShader(config, 1.25f);
      auto legacyShader = MakeLegacyOverlayShader(config, 1.25f);
      ASSERT_NE(fusedShader, nullptr);
      ASSERT_NE(legacyShader, nullptr);
      fusedShader = fusedShader->makeWithMatrix(transform);
      legacyShader = legacyShader->makeWithMatrix(transform);
      ASSERT_NE(fusedShader, nullptr);
      ASSERT_NE(legacyShader, nullptr);

      auto fused = RenderShader(context, std::move(fusedShader), 0.65f);
      auto legacy = RenderShader(context, std::move(legacyShader), 0.65f);
      ASSERT_FALSE(fused.pixels.empty());
      ASSERT_FALSE(legacy.pixels.empty());
      EXPECT_GT(CountVisiblePixels(fused), 0U);
      EXPECT_EQ(MaxChannelDifference(fused, legacy), 0);
    }
  }
}

TGFX_TEST(NoiseFilterTest, NoiseFilterMatchesLegacyAndDuoInvalidatesCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  auto source = MakeSolidImage();
  ASSERT_NE(source, nullptr);
  const auto contentBounds = Rect::MakeXYWH(4.0f, 3.0f, 48.0f, 40.0f);

  constexpr NoiseMode modes[] = {NoiseMode::Mono, NoiseMode::Duo, NoiseMode::Multi};
  for (auto mode : modes) {
    SCOPED_TRACE(static_cast<int>(mode));
    auto config = MakeConfig(mode, 0.5f);
    auto filter = MakeNoiseFilter(config, BlendMode::Overlay);
    ASSERT_NE(filter, nullptr);
    Point offset = {};
    auto filtered = filter->filterImage(source, 1.5f, contentBounds, &offset);
    ASSERT_NE(filtered, nullptr);
    auto actual = RenderImage(context, filtered, offset);
    ASSERT_FALSE(actual.pixels.empty());

    auto legacyFilter = LegacyNoiseFilter::Make(config, BlendMode::Overlay);
    ASSERT_NE(legacyFilter, nullptr);
    Point legacyOffset = {};
    auto legacyFiltered = legacyFilter->filterImage(source, 1.5f, contentBounds, &legacyOffset);
    ASSERT_NE(legacyFiltered, nullptr);
    auto legacy = RenderImage(context, legacyFiltered, legacyOffset);
    ASSERT_FALSE(legacy.pixels.empty());
    EXPECT_EQ(offset, legacyOffset);
    EXPECT_EQ(CountVisiblePixels(actual), CountVisiblePixels(legacy));
    EXPECT_GT(CountVisiblePixels(actual), 0U);
    EXPECT_EQ(MaxChannelDifference(actual, legacy), 0);
  }

  auto config = MakeConfig(NoiseMode::Duo, 0.5f);
  auto filter = NoiseFilter::MakeDuo(kNoiseSize, config.density, config.firstColor,
                                     config.secondColor, kNoiseSeed, BlendMode::Overlay);
  ASSERT_NE(filter, nullptr);
  Point offset = {};
  auto filtered = filter->filterImage(source, 1.5f, contentBounds, &offset);
  ASSERT_NE(filtered, nullptr);
  auto actual = RenderImage(context, filtered, offset);
  ASSERT_FALSE(actual.pixels.empty());
  auto updatedConfig = config;
  updatedConfig.firstColor = Color::FromRGBA(36, 204, 120, 220);
  filter->setFirstColor(updatedConfig.firstColor);
  auto afterFirst = filter->filterImage(source, 1.5f, contentBounds, &offset);
  ASSERT_NE(afterFirst, nullptr);
  auto afterFirstRendered = RenderImage(context, afterFirst, offset);
  ASSERT_FALSE(afterFirstRendered.pixels.empty());
  EXPECT_GT(MaxChannelDifference(actual, afterFirstRendered), 4);

  updatedConfig.secondColor = Color::FromRGBA(168, 62, 210, 140);
  filter->setSecondColor(updatedConfig.secondColor);
  auto updated = filter->filterImage(source, 1.5f, contentBounds, &offset);
  ASSERT_NE(updated, nullptr);
  auto updatedRendered = RenderImage(context, updated, offset);
  ASSERT_FALSE(updatedRendered.pixels.empty());
  EXPECT_GT(MaxChannelDifference(afterFirstRendered, updatedRendered), 4);

  auto updatedLegacyFilter = LegacyNoiseFilter::Make(updatedConfig, BlendMode::Overlay);
  ASSERT_NE(updatedLegacyFilter, nullptr);
  Point legacyOffset = {};
  auto updatedLegacyFiltered =
      updatedLegacyFilter->filterImage(source, 1.5f, contentBounds, &legacyOffset);
  ASSERT_NE(updatedLegacyFiltered, nullptr);
  auto updatedLegacy = RenderImage(context, updatedLegacyFiltered, legacyOffset);
  ASSERT_FALSE(updatedLegacy.pixels.empty());
  EXPECT_EQ(MaxChannelDifference(updatedRendered, updatedLegacy), 0);
}

}  // namespace tgfx
