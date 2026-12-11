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
#include <cmath>
#include <cstdint>
#include <locale>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "core/filters/TextureImageFilter.h"
#include "core/utils/TextureGrainNoise.h"
#include "gpu/DrawingManager.h"
#include "gpu/glsl/processors/GLSLConstColorProcessor.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gtest/gtest.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageCodec.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Surface.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

struct TestImage {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels = {};
};

struct DiffMetrics {
  int maxDifference = 0;
  double meanDifference = 0.0;
  double fractionOverFour = 0.0;
};

class CountingImage : public Image {
 public:
  static std::shared_ptr<CountingImage> Make(std::shared_ptr<Image> source) {
    auto image = std::shared_ptr<CountingImage>(new CountingImage(std::move(source)));
    image->weakThis = image;
    return image;
  }

  int asFragmentProcessorCount() const {
    return count;
  }

  float lastDrawScale() const {
    return _lastDrawScale;
  }

  const std::vector<float>& drawScales() const {
    return _drawScales;
  }

  FilterMode lastFilterMode() const {
    return _lastFilterMode;
  }

  const std::vector<Point>& uvOrigins() const {
    return _uvOrigins;
  }

  int width() const override {
    return source->width();
  }

  int height() const override {
    return source->height();
  }

  bool isAlphaOnly() const override {
    return source->isAlphaOnly();
  }

  const std::shared_ptr<ColorSpace>& colorSpace() const override {
    return source->colorSpace();
  }

 protected:
  Type type() const override {
    return Type::Picture;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs&) const override {
    return nullptr;
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override {
    count++;
    _lastDrawScale = args.drawScale;
    _drawScales.push_back(args.drawScale);
    _lastFilterMode = samplingArgs.sampling.magFilterMode;
    if (uvMatrix != nullptr) {
      _uvOrigins.push_back(uvMatrix->mapXY(0.0f, 0.0f));
    }
    return FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
  }

  std::shared_ptr<Image> onMakeMipmapped(bool) const override {
    return nullptr;
  }

 private:
  explicit CountingImage(std::shared_ptr<Image> source) : source(std::move(source)) {
  }

  std::shared_ptr<Image> source = nullptr;
  mutable int count = 0;
  mutable float _lastDrawScale = 1.0f;
  mutable std::vector<float> _drawScales = {};
  mutable FilterMode _lastFilterMode = FilterMode::Nearest;
  mutable std::vector<Point> _uvOrigins = {};
};

class FixedColorWithTransformProcessor : public GLSLConstColorProcessor {
 public:
  explicit FixedColorWithTransformProcessor(PMColor color)
      : GLSLConstColorProcessor(color, InputMode::Ignore) {
    addCoordTransform(&coordTransform);
  }

 private:
  CoordTransform coordTransform;
};

uint64_t StableHash(const std::vector<uint8_t>& bytes) {
  uint64_t hash = 14695981039346656037ULL;
  for (auto byte : bytes) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  return hash;
}

void SetPremultipliedPixel(TestImage* image, int x, int y, int red, int green, int blue,
                           int alpha) {
  alpha = std::clamp(alpha, 0, 255);
  red = std::clamp(red, 0, 255);
  green = std::clamp(green, 0, 255);
  blue = std::clamp(blue, 0, 255);
  auto offset =
      (static_cast<size_t>(y) * static_cast<size_t>(image->width) + static_cast<size_t>(x)) * 4;
  image->pixels[offset] = static_cast<uint8_t>((red * alpha + 127) / 255);
  image->pixels[offset + 1] = static_cast<uint8_t>((green * alpha + 127) / 255);
  image->pixels[offset + 2] = static_cast<uint8_t>((blue * alpha + 127) / 255);
  image->pixels[offset + 3] = static_cast<uint8_t>(alpha);
}

TestImage MakeOpaqueMotif() {
  TestImage image = {320, 240, {}};
  image.pixels.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4);
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      auto inRectangle = x >= 0 && x < 118 && y >= 34 && y < 206;
      auto rectangleHoleX = x - 62;
      auto rectangleHoleY = y - 120;
      if (rectangleHoleX * rectangleHoleX + rectangleHoleY * rectangleHoleY < 22 * 22) {
        inRectangle = false;
      }

      auto circleX = x - 205;
      auto circleY = y - 120;
      auto inCircle = circleX * circleX + circleY * circleY <= 68 * 68;
      if (circleX * circleX + circleY * circleY < 22 * 22) {
        inCircle = false;
      }

      if (!inRectangle && !inCircle) {
        continue;
      }
      auto stripe = ((x + y) / 12) % 2 == 0;
      if (stripe) {
        SetPremultipliedPixel(&image, x, y, 243, 113, 89, 255);
      } else {
        SetPremultipliedPixel(&image, x, y, 45, 169, 160, 255);
      }
    }
  }
  return image;
}

TestImage MakeTranslucentMotif() {
  TestImage image = {280, 200, {}};
  image.pixels.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4);
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      auto normalizedX = (static_cast<float>(x) - 140.0f) / 110.0f;
      auto normalizedY = (static_cast<float>(y) - 100.0f) / 70.0f;
      auto radius = std::sqrt(normalizedX * normalizedX + normalizedY * normalizedY);
      if (radius > 1.0f) {
        continue;
      }
      auto alpha = static_cast<int>(std::lround(48.0f + 176.0f * (1.0f - radius)));
      auto stripe = ((x + y) / 9) % 3;
      std::array<int, 3> color = {255, 255, 255};
      if (stripe == 0) {
        color = {248, 189, 74};
      } else if (stripe == 1) {
        color = {69, 153, 216};
      } else {
        color = {226, 96, 132};
      }
      SetPremultipliedPixel(&image, x, y, color[0], color[1], color[2], alpha);
    }
  }
  return image;
}

TestImage MakeOrangeCircle() {
  TestImage image = {500, 500, {}};
  image.pixels.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4);
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      auto deltaX = static_cast<float>(x) + 0.5f - 250.0f;
      auto deltaY = static_cast<float>(y) + 0.5f - 250.0f;
      auto distance = std::sqrt(deltaX * deltaX + deltaY * deltaY);
      if (distance >= 250.0f) {
        continue;
      }
      auto alpha =
          distance <= 248.5f ? 255 : static_cast<int>(std::lround((250.0f - distance) * 170.0f));
      SetPremultipliedPixel(&image, x, y, 249, 190, 113, alpha);
    }
  }
  return image;
}

TestImage MakeOpaqueRectangle() {
  TestImage image = {240, 160, {}};
  image.pixels.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4);
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      SetPremultipliedPixel(&image, x, y, 249, 190, 113, 255);
    }
  }
  return image;
}

constexpr int LargePatternCellSize = 128;

std::array<uint8_t, 3> LargePatternColorAt(int x, int y) {
  auto cellX = x / LargePatternCellSize;
  auto cellY = y / LargePatternCellSize;
  switch ((cellX + cellY) % 4) {
    case 0:
      return {220, 40, 50};
    case 1:
      return {40, 120, 210};
    case 2:
      return {40, 180, 80};
    default:
      return {235, 190, 45};
  }
}

std::shared_ptr<Image> MakeLargePatternImage(int width, int height) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setAntiAlias(false);
  paint.setColor(Color::White());
  canvas->drawRect(Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)), paint);
  for (int y = 0; y < height; y += LargePatternCellSize) {
    for (int x = 0; x < width; x += LargePatternCellSize) {
      auto color = LargePatternColorAt(x, y);
      paint.setColor(Color::FromRGBA(color[0], color[1], color[2]));
      canvas->drawRect(Rect::MakeXYWH(static_cast<float>(x), static_cast<float>(y),
                                      static_cast<float>(LargePatternCellSize),
                                      static_cast<float>(LargePatternCellSize)),
                       paint);
    }
  }
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
}

std::shared_ptr<Image> MakeThinPictureImage(int width, int height) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)), paint);
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
}

std::shared_ptr<Image> MakeHoleyPictureImage(int width, int height, int holeLeft, int holeWidth) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setAntiAlias(false);
  paint.setColor(Color::Red());
  canvas->drawRect(
      Rect::MakeXYWH(0.0f, 0.0f, static_cast<float>(holeLeft), static_cast<float>(height)), paint);
  canvas->drawRect(
      Rect::MakeXYWH(static_cast<float>(holeLeft + holeWidth), 0.0f,
                     static_cast<float>(width - holeLeft - holeWidth), static_cast<float>(height)),
      paint);
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
}

std::shared_ptr<Image> MakeImage(const TestImage& image) {
  auto info =
      ImageInfo::Make(image.width, image.height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto data = Data::MakeWithCopy(image.pixels.data(), image.pixels.size());
  return Image::MakeFrom(info, data);
}

TestImage LoadScaledImage(const std::string& path, int maxHeight) {
  auto codec = MakeImageCodec(path);
  if (codec == nullptr) {
    return {};
  }
  auto scale = std::min(1.0f, static_cast<float>(maxHeight) / static_cast<float>(codec->height()));
  auto width =
      std::max(1, static_cast<int>(std::lround(static_cast<float>(codec->width()) * scale)));
  auto height =
      std::max(1, static_cast<int>(std::lround(static_cast<float>(codec->height()) * scale)));
  TestImage image = {width, height, {}};
  image.pixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!codec->readPixels(info, image.pixels.data())) {
    return {};
  }
  return image;
}

std::array<uint8_t, 4> PixelAt(const TestImage& image, int x, int y) {
  if (x < 0 || y < 0 || x >= image.width || y >= image.height) {
    return {0, 0, 0, 0};
  }
  auto offset =
      (static_cast<size_t>(y) * static_cast<size_t>(image.width) + static_cast<size_t>(x)) * 4;
  return {image.pixels[offset], image.pixels[offset + 1], image.pixels[offset + 2],
          image.pixels[offset + 3]};
}

TestImage RenderImageOnGPU(Context* context, const std::shared_ptr<Image>& image, int width,
                           int height, const Paint* paint = nullptr, float left = 0.0f,
                           float top = 0.0f, const SamplingOptions& sampling = SamplingOptions()) {
  TestImage result = {width, height, {}};
  result.pixels.resize(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) * 4);
  auto surface = Surface::Make(context, width, height, false, 1, false, 0, image->colorSpace());
  if (surface == nullptr) {
    return result;
  }
  surface->getCanvas()->drawImage(image, left, top, sampling, paint);
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, result.pixels.data())) {
    result.pixels.assign(result.pixels.size(), 0);
  }
  return result;
}

struct ScopedClampToBorder {
  GPUFeatures* features;
  bool original;

  ScopedClampToBorder(Context* context, bool value)
      : features(const_cast<GPUFeatures*>(context->gpu()->features())),
        original(features->clampToBorder) {
    features->clampToBorder = value;
  }

  ~ScopedClampToBorder() {
    features->clampToBorder = original;
  }
};

TestImage RenderOnGPU(Context* context, const std::shared_ptr<Image>& sourceImage,
                      const TestImage& expected, const std::shared_ptr<ImageFilter>& filter,
                      const Rect& expectedBounds, const Paint* paint = nullptr) {
  TestImage result = {expected.width, expected.height, {}};
  result.pixels.resize(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) * 4);
  if (sourceImage == nullptr) {
    return result;
  }
  Point offset = {};
  auto filteredImage = sourceImage->makeWithFilter(filter, &offset);
  if (filteredImage == nullptr || filteredImage->width() != result.width ||
      filteredImage->height() != result.height) {
    return result;
  }
  EXPECT_EQ(offset.x, expectedBounds.left);
  EXPECT_EQ(offset.y, expectedBounds.top);
  return RenderImageOnGPU(context, filteredImage, result.width, result.height, paint);
}

TestImage RenderOnGPU(Context* context, const TestImage& source, const TestImage& expected,
                      const std::shared_ptr<ImageFilter>& filter, const Rect& expectedBounds,
                      const Paint* paint = nullptr) {
  return RenderOnGPU(context, MakeImage(source), expected, filter, expectedBounds, paint);
}

DiffMetrics Compare(const TestImage& first, const TestImage& second) {
  DiffMetrics metrics = {};
  if (first.width != second.width || first.height != second.height ||
      first.pixels.size() != second.pixels.size() || first.pixels.empty()) {
    metrics.maxDifference = 255;
    metrics.meanDifference = 255.0;
    metrics.fractionOverFour = 1.0;
    return metrics;
  }
  uint64_t totalDifference = 0;
  uint64_t pixelsOverFour = 0;
  auto pixelCount = static_cast<uint64_t>(first.width) * static_cast<uint64_t>(first.height);
  for (uint64_t pixel = 0; pixel < pixelCount; ++pixel) {
    int maxDifference = 0;
    for (size_t channel = 0; channel < 4; ++channel) {
      auto index = pixel * 4 + channel;
      auto difference =
          std::abs(static_cast<int>(first.pixels[index]) - static_cast<int>(second.pixels[index]));
      maxDifference = std::max(maxDifference, difference);
      totalDifference += static_cast<uint64_t>(difference);
    }
    metrics.maxDifference = std::max(metrics.maxDifference, maxDifference);
    if (maxDifference > 4) {
      pixelsOverFour++;
    }
  }
  metrics.meanDifference =
      static_cast<double>(totalDifference) / static_cast<double>(pixelCount * 4);
  metrics.fractionOverFour = static_cast<double>(pixelsOverFour) / static_cast<double>(pixelCount);
  return metrics;
}

int MaxAlphaDifference(const TestImage& result, const TestImage& original) {
  if (result.width != original.width || result.height != original.height ||
      result.pixels.size() != original.pixels.size()) {
    return 255;
  }
  int maximumDifference = 0;
  for (size_t offset = 3; offset < result.pixels.size(); offset += 4) {
    maximumDifference =
        std::max(maximumDifference, std::abs(static_cast<int>(result.pixels[offset]) -
                                             static_cast<int>(original.pixels[offset])));
  }
  return maximumDifference;
}

int MaxSolidColorError(const TestImage& image, int red, int green, int blue) {
  int result = 0;
  for (size_t offset = 0; offset < image.pixels.size(); offset += 4) {
    auto alpha = static_cast<int>(image.pixels[offset + 3]);
    if (alpha < 32) {
      continue;
    }
    auto expectedRed = (red * alpha + 127) / 255;
    auto expectedGreen = (green * alpha + 127) / 255;
    auto expectedBlue = (blue * alpha + 127) / 255;
    result = std::max(result, std::abs(static_cast<int>(image.pixels[offset]) - expectedRed));
    result = std::max(result, std::abs(static_cast<int>(image.pixels[offset + 1]) - expectedGreen));
    result = std::max(result, std::abs(static_cast<int>(image.pixels[offset + 2]) - expectedBlue));
  }
  return result;
}

int CountDarkCoveragePixels(const TestImage& image, int minimumAlpha) {
  int result = 0;
  for (size_t offset = 0; offset < image.pixels.size(); offset += 4) {
    auto alpha = static_cast<int>(image.pixels[offset + 3]);
    if (alpha < minimumAlpha) {
      continue;
    }
    auto maxColor = std::max({static_cast<int>(image.pixels[offset]),
                              static_cast<int>(image.pixels[offset + 1]),
                              static_cast<int>(image.pixels[offset + 2])});
    if (maxColor * 4 < alpha) {
      result++;
    }
  }
  return result;
}

void ExpectPremultiplied(const TestImage& image) {
  for (size_t offset = 0; offset < image.pixels.size(); offset += 4) {
    auto alpha = image.pixels[offset + 3];
    EXPECT_LE(image.pixels[offset], alpha);
    EXPECT_LE(image.pixels[offset + 1], alpha);
    EXPECT_LE(image.pixels[offset + 2], alpha);
  }
}

int CountAlphaOutsideSourceBounds(const TestImage& image, const Rect& outputBounds, int sourceWidth,
                                  int sourceHeight) {
  int count = 0;
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      auto sourceX = outputBounds.left + static_cast<float>(x) + 0.5f;
      auto sourceY = outputBounds.top + static_cast<float>(y) + 0.5f;
      auto outside = sourceX < 0.0f || sourceY < 0.0f ||
                     sourceX >= static_cast<float>(sourceWidth) ||
                     sourceY >= static_cast<float>(sourceHeight);
      if (outside && PixelAt(image, x, y)[3] > 0) {
        count++;
      }
    }
  }
  return count;
}

int CountAlphaOutsideCircle(const TestImage& image, const Rect& outputBounds, const Point& center,
                            float radius) {
  int count = 0;
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      auto deltaX = outputBounds.left + static_cast<float>(x) + 0.5f - center.x;
      auto deltaY = outputBounds.top + static_cast<float>(y) + 0.5f - center.y;
      if (deltaX * deltaX + deltaY * deltaY > radius * radius && PixelAt(image, x, y)[3] > 0) {
        count++;
      }
    }
  }
  return count;
}

std::shared_ptr<Image> MakeAlphaOnlyImage(int width, int height) {
  std::vector<uint8_t> alpha(static_cast<size_t>(width) * static_cast<size_t>(height), 0);
  for (int y = 12; y < height - 12; ++y) {
    for (int x = 12; x < width - 12; ++x) {
      auto holeX = x - width / 2;
      auto holeY = y - height / 2;
      if (holeX * holeX + holeY * holeY < 6 * 6) {
        continue;
      }
      alpha[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = 255;
    }
  }
  auto info = ImageInfo::Make(width, height, ColorType::ALPHA_8, AlphaType::Premultiplied);
  auto data = Data::MakeWithCopy(alpha.data(), alpha.size());
  return Image::MakeFrom(info, data);
}

}  // namespace

TGFX_TEST(TextureImageFilterTest, OpaqueAndTranslucentReference) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  TextureGrainParams params = {};
  params.frequencyX = 0.035f;
  params.frequencyY = 0.052f;
  params.radius = 10.0f;
  params.seed = 3491;
  params.centerInSourcePixels = Point::Make(160.0f, 120.0f);
  params.sourcePixelsPerLayerUnit = 1.0f;

  auto verifySource = [&](const TestImage& source, const char* name) {
    auto sourceImage = MakeImage(source);
    auto filter = std::make_shared<TextureImageFilter>(params);
    auto sourceBounds =
        Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height));
    auto bounds = filter->filterBounds(sourceBounds);
    TestImage blank = {static_cast<int>(bounds.width()), static_cast<int>(bounds.height()), {}};
    blank.pixels.resize(static_cast<size_t>(blank.width) * static_cast<size_t>(blank.height) * 4);
    auto filtered = RenderOnGPU(context, sourceImage, blank, filter, bounds);
    auto original = RenderImageOnGPU(context, sourceImage, blank.width, blank.height, nullptr,
                                     -bounds.left, -bounds.top);
    EXPECT_GT(Compare(filtered, original).meanDifference, 0.1) << name;
    ExpectPremultiplied(filtered);
    return std::make_pair(filtered, bounds);
  };
  auto opaque = verifySource(MakeOpaqueMotif(), "opaque");
  verifySource(MakeTranslucentMotif(), "translucent");
  EXPECT_GT(opaque.second.width(), 320.0f);
  EXPECT_GT(opaque.second.height(), 240.0f);
}

TGFX_TEST(TextureImageFilterTest, ZeroParametersAreIdentity) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeOpaqueMotif();
  auto sourceImage = MakeImage(source);
  auto unfiltered = RenderImageOnGPU(context, sourceImage, source.width, source.height);
  EXPECT_EQ(PixelAt(unfiltered, 20, 40)[3], 255);

  auto verifyIdentity = [&](const TextureGrainParams& params) {
    auto filter = std::make_shared<TextureImageFilter>(params);
    auto bounds = filter->filterBounds(
        Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height)));
    EXPECT_EQ(bounds,
              Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height)));
    auto gpu = RenderOnGPU(context, sourceImage, unfiltered, filter, bounds);
    EXPECT_EQ(Compare(gpu, unfiltered).maxDifference, 0);
  };

  TextureGrainParams zeroRadius = {};
  zeroRadius.radius = 0.0f;
  zeroRadius.centerInSourcePixels = Point::Make(160.0f, 120.0f);
  verifyIdentity(zeroRadius);

  for (const auto& size :
       {Point::Make(0.0f, 25.0f), Point::Make(25.0f, 0.0f), Point::Make(0.0f, 0.0f)}) {
    auto params = MakeTextureGrainParams(size.x, size.y, 20.0f, Point::Make(160.0f, 120.0f), 3491);
    verifyIdentity(params);
  }

  for (auto radius : {1.0e30f, std::numeric_limits<float>::max()}) {
    auto params = MakeTextureGrainParams(25.0f, 25.0f, radius, Point::Make(160.0f, 120.0f));
    verifyIdentity(params);
  }
  auto scaledRadius =
      MakeTextureGrainParams(25.0f, 25.0f, 20.0f, Point::Make(160.0f, 120.0f), 0, 1.0e30f);
  verifyIdentity(scaledRadius);

  for (auto size : {1.0e-37f, 1.0e-38f, std::numeric_limits<float>::min()}) {
    auto params = MakeTextureGrainParams(size, size, 20.0f, Point::Make(160.0f, 120.0f), 3491);
    verifyIdentity(params);
  }
}

TGFX_TEST(TextureImageFilterTest, FiniteLargeDisplacementIsNotFalseIdentity) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeImage(MakeOpaqueRectangle());
  ASSERT_TRUE(source != nullptr);
  auto params = MakeTextureGrainParams(16.0f, 16.0f, 240000000.0f, Point::Make(120.0f, 80.0f), 3491,
                                       1.0f, false);
  auto filter = std::make_shared<TextureImageFilter>(params);
  auto drawBounds = Rect::MakeWH(128.0f, 128.0f);
  auto filteredBounds = filter->filterBounds(drawBounds, MapDirection::Forward);
  EXPECT_GT(filteredBounds.width(), drawBounds.width());

  FPArgs args(context, 0, drawBounds);
  auto fragment = filter->asFragmentProcessor(source, args, SamplingOptions(),
                                              SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(fragment != nullptr);
  EXPECT_EQ(fragment->name(), "TextureGrainFragmentProcessor");
}

TGFX_TEST(TextureImageFilterTest, NearestSamplingHasNoCoverageBlend) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  TestImage source = {8, 8, {}};
  source.pixels.resize(8 * 8 * 4);
  for (int y = 0; y < source.height; ++y) {
    for (int x = 0; x < source.width; ++x) {
      SetPremultipliedPixel(&source, x, y, 255, 0, 0, 255);
    }
  }

  auto params = MakeTextureGrainParams(2.0f, 2.0f, 3.0f, Point::Make(4.0f, 4.0f), 3491);
  auto filter = std::make_shared<TextureImageFilter>(params);
  auto sourceImage = MakeImage(source);
  Point offset = {};
  auto filtered = sourceImage->makeWithFilter(filter, &offset);
  ASSERT_TRUE(filtered != nullptr);

  ScopedClampToBorder guard(context, false);
  auto nearest = RenderImageOnGPU(context, filtered, filtered->width(), filtered->height(), nullptr,
                                  0.0f, 0.0f, SamplingOptions(FilterMode::Nearest));
  auto linear = RenderImageOnGPU(context, filtered, filtered->width(), filtered->height(), nullptr,
                                 0.0f, 0.0f, SamplingOptions(FilterMode::Linear));

  auto partialAlphaCount = [](const TestImage& image) {
    int count = 0;
    for (int y = 0; y < image.height; ++y) {
      for (int x = 0; x < image.width; ++x) {
        auto alpha = PixelAt(image, x, y)[3];
        count += alpha > 0 && alpha < 255;
      }
    }
    return count;
  };
  EXPECT_EQ(partialAlphaCount(nearest), 0);
  EXPECT_GT(partialAlphaCount(linear), 0);
}

TGFX_TEST(TextureImageFilterTest, PreserveAlphaSharesSourceMaterialization) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int width = 96;
  constexpr int height = 72;
  PictureRecorder recorder;
  auto canvas = recorder.beginRecording();
  Paint paint;
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(width, height), paint);
  paint.setColor(Color::Blue());
  canvas->drawRect(Rect::MakeXYWH(16.0f, 12.0f, 32.0f, 24.0f), paint);
  auto pictureImage = Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
  ASSERT_TRUE(pictureImage != nullptr);
  auto sourceImage = CountingImage::Make(std::move(pictureImage));
  auto params = MakeTextureGrainParams(16.0f, 16.0f, 8.0f, Point::Make(width * 0.5f, height * 0.5f),
                                       3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  auto bounds = filter->filterBounds(Rect::MakeWH(width, height));
  TestImage output = {static_cast<int>(bounds.width()), static_cast<int>(bounds.height()), {}};
  RenderOnGPU(context, sourceImage, output, filter, bounds);

  // The displaced and original samples are independent child processors, but they share the same
  // full source crop so the source is materialized once.
  EXPECT_EQ(sourceImage->asFragmentProcessorCount(), 1);
}

TGFX_TEST(TextureImageFilterTest, MaterializedFilterSourceIsReused) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 128, 96);
  ASSERT_TRUE(surface != nullptr);
  Paint paint = {};
  paint.setColor(Color::Red());
  surface->getCanvas()->drawRect(Rect::MakeWH(128.0f, 96.0f), paint);
  context->flushAndSubmit(true);
  auto textureImage = surface->makeImageSnapshot();
  ASSERT_TRUE(textureImage != nullptr);
  auto blurred = textureImage->makeWithFilter(ImageFilter::Blur(4.0f, 4.0f));
  ASSERT_TRUE(blurred != nullptr);

  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 8.0f, Point::Make(64.0f, 48.0f), 3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  FPArgs fpArgs(context, 0, Rect::MakeXYWH(32.0f, 24.0f, 64.0f, 48.0f));
  auto fp = filter->asFragmentProcessor(blurred, fpArgs,
                                        SamplingOptions(FilterMode::Linear, MipmapMode::None),
                                        SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(fp != nullptr);
  auto grain = static_cast<const TextureGrainFragmentProcessor*>(fp.get());
  ASSERT_EQ(grain->numChildProcessors(), 4U);
  auto displaced = grain->childProcessor(0);
  auto unshifted = grain->childProcessor(1);
  auto attenuated = grain->childProcessor(2);
  EXPECT_TRUE(displaced->isTextureSampler());
  EXPECT_TRUE(unshifted->isTextureSampler());
  EXPECT_TRUE(attenuated->isTextureSampler());
  ASSERT_GT(displaced->numTextureSamplers(), 0U);
  ASSERT_GT(unshifted->numTextureSamplers(), 0U);
  ASSERT_GT(attenuated->numTextureSamplers(), 0U);
  EXPECT_EQ(displaced->textureAt(0), unshifted->textureAt(0));
  EXPECT_EQ(displaced->textureAt(0), attenuated->textureAt(0));
}

TGFX_TEST(TextureImageFilterTest, SourceBudgetIsAppliedBeforeMaterializingFilter) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = CountingImage::Make(MakeLargePatternImage(10000, 200));
  ASSERT_TRUE(source != nullptr);
  auto blurred = source->makeWithFilter(ImageFilter::Blur(2.0f, 2.0f));
  ASSERT_TRUE(blurred != nullptr);
  auto params = MakeTextureGrainParams(16.0f, 16.0f, 2000.0f, Point::Make(5000.0f, 100.0f), 3491,
                                       1.0f, false);
  auto filter = std::make_shared<TextureImageFilter>(params);
  FPArgs args(context, 0, Rect::MakeXYWH(4950.0f, 90.0f, 100.0f, 20.0f), 1.0f);
  auto fragment = filter->asFragmentProcessor(blurred, args, SamplingOptions(),
                                              SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(fragment != nullptr);
  ASSERT_FALSE(source->drawScales().empty());
  for (auto scale : source->drawScales()) {
    EXPECT_LT(scale, 1.0f);
  }
}

TGFX_TEST(TextureImageFilterTest, NoiseParametersAreStable) {
  EXPECT_EQ(TextureGrainTableSize, 256);
  EXPECT_EQ(TextureGrainOctaveCount, 3);
  EXPECT_FLOAT_EQ(TextureGrainWeightSum(), 1.75f);
  EXPECT_FLOAT_EQ(TextureGrainMaximumOctaveScale(), 4.0f);
  EXPECT_EQ(StableHash(TextureGrainGradientTable()), 0x66462086ff97aef0ULL);
  EXPECT_EQ(TextureGrainSeedOffset(3491, 0), Point::Make(228.0f, 93.0f));
  EXPECT_EQ(TextureGrainSeedOffset(3491, 2), Point::Make(141.0f, 56.0f));
  EXPECT_EQ(TextureGrainSeed(3491), 7269341U);
  EXPECT_NE(TextureGrainSeed(0), 0U);
  EXPECT_LE(TextureGrainSeed(0xFFFFFFFFU), 0xFFFFFFU);
  EXPECT_NE(TextureGrainSeed(0xF1234567U), TextureGrainSeed(0x71234567U));
}

TGFX_TEST(TextureImageFilterTest, VisualCalibrationAndClip) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto params = MakeTextureGrainParams(25.0f, 25.0f, 50.0f, Point::Make(250.0f, 250.0f), 3491);
  EXPECT_FLOAT_EQ(params.frequencyX, 0.04f);
  EXPECT_FLOAT_EQ(params.frequencyY, 0.04f);
  EXPECT_FALSE(params.preserveInputAlpha);

  auto source = MakeOrangeCircle();
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height));
  auto unclippedBounds = std::make_shared<TextureImageFilter>(params)->filterBounds(sourceBounds);
  EXPECT_GT(unclippedBounds.width(), sourceBounds.width());
  auto sourceImage = MakeImage(source);
  auto unclippedFilter = std::make_shared<TextureImageFilter>(params);
  TestImage unclippedBlank = {static_cast<int>(unclippedBounds.width()),
                              static_cast<int>(unclippedBounds.height()),
                              {}};
  unclippedBlank.pixels.resize(static_cast<size_t>(unclippedBlank.width) *
                               static_cast<size_t>(unclippedBlank.height) * 4);
  auto unclipped =
      RenderOnGPU(context, sourceImage, unclippedBlank, unclippedFilter, unclippedBounds);
  auto unclippedOriginal =
      RenderImageOnGPU(context, sourceImage, unclippedBlank.width, unclippedBlank.height, nullptr,
                       -unclippedBounds.left, -unclippedBounds.top);
  EXPECT_GT(Compare(unclipped, unclippedOriginal).meanDifference, 0.1);
  ExpectPremultiplied(unclipped);

  params.preserveInputAlpha = true;
  auto clipBounds = std::make_shared<TextureImageFilter>(params)->filterBounds(sourceBounds);
  EXPECT_EQ(clipBounds, sourceBounds);
  auto clippedFilter = std::make_shared<TextureImageFilter>(params);
  TestImage clippedBlank = {source.width, source.height, {}};
  clippedBlank.pixels.resize(static_cast<size_t>(clippedBlank.width) *
                             static_cast<size_t>(clippedBlank.height) * 4);
  auto clipped = RenderOnGPU(context, sourceImage, clippedBlank, clippedFilter, clipBounds);
  auto original = RenderImageOnGPU(context, sourceImage, source.width, source.height);
  EXPECT_EQ(CountAlphaOutsideCircle(clipped, clipBounds, Point::Make(250.0f, 250.0f), 250.5f), 0);
  EXPECT_LE(MaxAlphaDifference(clipped, original), 1);
  EXPECT_EQ(CountDarkCoveragePixels(clipped, 16), 0);
}

TGFX_TEST(TextureImageFilterTest, ClipKeepsRectangleSilhouette) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeOpaqueRectangle();
  auto params = MakeTextureGrainParams(25.0f, 25.0f, 20.0f,
                                       Point::Make(static_cast<float>(source.width) * 0.5f,
                                                   static_cast<float>(source.height) * 0.5f),
                                       3491);
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height));
  auto unclippedBounds = std::make_shared<TextureImageFilter>(params)->filterBounds(sourceBounds);
  EXPECT_GT(unclippedBounds.width(), sourceBounds.width());
  params.preserveInputAlpha = true;
  auto clippedBounds = std::make_shared<TextureImageFilter>(params)->filterBounds(sourceBounds);
  EXPECT_EQ(clippedBounds, sourceBounds);

  auto sourceImage = MakeImage(source);
  auto clippedFilter = std::make_shared<TextureImageFilter>(params);
  TestImage clippedBlank = {source.width, source.height, {}};
  clippedBlank.pixels.resize(static_cast<size_t>(clippedBlank.width) *
                             static_cast<size_t>(clippedBlank.height) * 4);
  auto clipped = RenderOnGPU(context, sourceImage, clippedBlank, clippedFilter, clippedBounds);
  auto original = RenderImageOnGPU(context, sourceImage, source.width, source.height);
  EXPECT_LE(MaxAlphaDifference(clipped, original), 1);
  EXPECT_EQ(CountDarkCoveragePixels(clipped, 16), 0);
  EXPECT_LE(MaxSolidColorError(clipped, 249, 190, 113), 2);
}

TGFX_TEST(TextureImageFilterTest, AlphaOnlyPaintModulation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeAlphaOnlyImage(64, 64);
  ASSERT_TRUE(source != nullptr);
  EXPECT_TRUE(source->isAlphaOnly());
  auto params = MakeTextureGrainParams(12.0f, 12.0f, 8.0f, Point::Make(32.0f, 32.0f), 3491);
  auto filter = std::make_shared<TextureImageFilter>(params);
  auto bounds = filter->filterBounds(
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height())));
  TestImage expected = {static_cast<int>(bounds.width()), static_cast<int>(bounds.height()), {}};
  Paint paint;
  paint.setColor(Color::FromRGBA(200, 80, 40, 128));
  auto result = RenderOnGPU(context, source, expected, filter, bounds, &paint);

  int maximumAlpha = 0;
  int maximumPremultipliedError = 0;
  std::vector<int> alphaValues = {};
  for (size_t offset = 0; offset < result.pixels.size(); offset += 4) {
    auto alpha = static_cast<int>(result.pixels[offset + 3]);
    maximumAlpha = std::max(maximumAlpha, alpha);
    constexpr int expectedColor[3] = {200, 80, 40};
    for (size_t channel = 0; channel < 3; ++channel) {
      auto expected = (expectedColor[channel] * alpha + 127) / 255;
      maximumPremultipliedError =
          std::max(maximumPremultipliedError,
                   std::abs(static_cast<int>(result.pixels[offset + channel]) - expected));
    }
    if (std::find(alphaValues.begin(), alphaValues.end(), alpha) == alphaValues.end()) {
      alphaValues.push_back(alpha);
    }
  }
  EXPECT_NEAR(maximumAlpha, 128, 1);
  EXPECT_LE(maximumPremultipliedError, 3);
  EXPECT_GT(alphaValues.size(), 8U);
  ExpectPremultiplied(result);

  params.preserveInputAlpha = true;
  auto preservedFilter = std::make_shared<TextureImageFilter>(params);
  auto preservedBounds = preservedFilter->filterBounds(
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height())));
  TestImage preservedExpected = {source->width(), source->height(), {}};
  auto preserved =
      RenderOnGPU(context, source, preservedExpected, preservedFilter, preservedBounds, &paint);
  auto original =
      RenderImageOnGPU(context, source, preservedExpected.width, preservedExpected.height, &paint);
  EXPECT_EQ(Compare(preserved, original).maxDifference, 0);
}

TGFX_TEST(TextureImageFilterTest, ClipPreservesTransparentHoles) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeOpaqueMotif();
  auto params = MakeTextureGrainParams(18.0f, 18.0f, 14.0f, Point::Make(160.0f, 120.0f), 3491);
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height));
  auto unclippedBounds = std::make_shared<TextureImageFilter>(params)->filterBounds(sourceBounds);
  EXPECT_GT(unclippedBounds.width(), sourceBounds.width());
  params.preserveInputAlpha = true;
  auto clippedBounds = std::make_shared<TextureImageFilter>(params)->filterBounds(sourceBounds);
  EXPECT_EQ(clippedBounds, sourceBounds);

  auto sourceImage = MakeImage(source);
  auto clippedFilter = std::make_shared<TextureImageFilter>(params);
  TestImage clippedBlank = {source.width, source.height, {}};
  clippedBlank.pixels.resize(static_cast<size_t>(clippedBlank.width) *
                             static_cast<size_t>(clippedBlank.height) * 4);
  auto clipped = RenderOnGPU(context, sourceImage, clippedBlank, clippedFilter, clippedBounds);
  auto original = RenderImageOnGPU(context, sourceImage, source.width, source.height);
  auto holeX = static_cast<int>(std::lround(62.5f - clippedBounds.left));
  auto holeY = static_cast<int>(std::lround(120.5f - clippedBounds.top));
  EXPECT_EQ(PixelAt(original, holeX, holeY)[3], 0);
  EXPECT_EQ(PixelAt(clipped, holeX, holeY)[3], 0);
  EXPECT_LE(MaxAlphaDifference(clipped, original), 1);
  EXPECT_EQ(CountDarkCoveragePixels(clipped, 16), 0);
  EXPECT_GT(Compare(clipped, original).fractionOverFour, 0.01);
  ExpectPremultiplied(clipped);
}

TGFX_TEST(TextureImageFilterTest, ClipOnColorFallbackIsContinuous) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto allocator = context->drawingAllocator();
  auto originalColor = RGBA4f<AlphaType::Unpremultiplied>::FromRGBA(255, 0, 0, 128).premultiply();
  auto displacedColor = RGBA4f<AlphaType::Unpremultiplied>::FromRGBA(0, 0, 255, 128).premultiply();
  auto attenuatedColor = RGBA4f<AlphaType::Unpremultiplied>::FromRGBA(0, 0, 255, 2).premultiply();
  auto original = allocator->make<FixedColorWithTransformProcessor>(originalColor);
  auto displaced = allocator->make<FixedColorWithTransformProcessor>(displacedColor);
  auto attenuated = allocator->make<FixedColorWithTransformProcessor>(attenuatedColor);
  auto noise = allocator->make<FixedColorWithTransformProcessor>(PMColor::FromRGBA(0, 0, 0, 255));
  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 8.0f, Point::Make(0.5f, 0.5f), 3491, 1.0f, true);
  auto grain =
      TextureGrainFragmentProcessor::Make(allocator, std::move(displaced), std::move(original),
                                          std::move(attenuated), std::move(noise), params, false);
  ASSERT_TRUE(grain != nullptr);

  auto target = RenderTargetProxy::Make(context, 1, 1, false, 1, false, ImageOrigin::TopLeft,
                                        BackingFit::Exact);
  ASSERT_TRUE(target != nullptr);
  ASSERT_TRUE(context->drawingManager()->fillRTWithFP(target, std::move(grain), 0));
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto backing = target->getRenderTarget();
  ASSERT_TRUE(backing != nullptr);
  auto surface =
      Surface::MakeFrom(context, backing->getBackendRenderTarget(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  auto color = surface->getColor(0, 0);
  EXPECT_NEAR(color.alpha, 128.0f / 255.0f, 1.0f / 255.0f);
  auto unpremultiplied = color.unpremultiply();
  EXPECT_GT(unpremultiplied.red, 0.95f);
  EXPECT_LT(unpremultiplied.blue, 0.03f);
}

TGFX_TEST(TextureImageFilterTest, LargeCropKeepsFullResolution) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int sourceWidth = 3072;
  constexpr int sourceHeight = 64;
  TestImage checkerboard = {sourceWidth, sourceHeight, {}};
  checkerboard.pixels.resize(static_cast<size_t>(sourceWidth) * sourceHeight * 4);
  for (int y = 0; y < sourceHeight; ++y) {
    for (int x = 0; x < sourceWidth; ++x) {
      auto alpha = (x + y) % 2 == 0 ? 255 : 0;
      SetPremultipliedPixel(&checkerboard, x, y, 220, 40, 50, alpha);
    }
  }
  auto source = MakeImage(checkerboard);
  ASSERT_TRUE(source != nullptr);

  auto crop = Rect::MakeXYWH(136.0f, 0.0f, 2800.0f, static_cast<float>(sourceHeight));
  auto params = MakeTextureGrainParams(
      16.0f, 16.0f, 1.0f, Point::Make(sourceWidth * 0.5f, sourceHeight * 0.5f), 3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset, &crop);
  ASSERT_TRUE(filtered != nullptr);
  EXPECT_EQ(offset.x, crop.left);
  EXPECT_EQ(offset.y, crop.top);
  EXPECT_EQ(filtered->width(), static_cast<int>(crop.width()));
  EXPECT_EQ(filtered->height(), static_cast<int>(crop.height()));

  auto result = RenderImageOnGPU(context, filtered, filtered->width(), filtered->height(), nullptr,
                                 0.0f, 0.0f, SamplingOptions(FilterMode::Nearest));
  int maximumAlphaDifference = 0;
  for (int y = 2; y < result.height - 2; ++y) {
    for (int x = 2; x < result.width - 2; ++x) {
      auto alpha = PixelAt(result, x, y)[3];
      auto expected = PixelAt(checkerboard, static_cast<int>(crop.left) + x, y)[3];
      maximumAlphaDifference = std::max(maximumAlphaDifference, std::abs(alpha - expected));
    }
  }
  EXPECT_LE(maximumAlphaDifference, 1);
}

TGFX_TEST(TextureImageFilterTest, ScaledLargePictureImageWithPreserveAlphaStaysVisible) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  // Keep the lazy source above the GPU limit while the final 0.25x draw still fits.
  auto maxTextureSize = context->gpu()->limits()->maxTextureDimension2D;
  auto sourceWidth = maxTextureSize + 4096;
  constexpr int sourceHeight = 64;
  auto source = MakeLargePatternImage(sourceWidth, sourceHeight);
  ASSERT_TRUE(source != nullptr);

  auto countMissingInteriorPixels = [&](bool preserveInputAlpha) {
    auto params = MakeTextureGrainParams(16.0f, 16.0f, 1.0f,
                                         Point::Make(static_cast<float>(sourceWidth) * 0.5f,
                                                     static_cast<float>(sourceHeight) * 0.5f),
                                         3491, 1.0f, preserveInputAlpha);
    auto filter = std::make_shared<TextureImageFilter>(params);
    Point offset = {};
    auto filtered = source->makeWithFilter(filter, &offset);
    if (filtered == nullptr) {
      return -1;
    }
    constexpr float drawScale = 0.25f;
    auto surfaceWidth =
        std::max(1, static_cast<int>(std::lround(static_cast<float>(sourceWidth) * drawScale)));
    auto surfaceHeight =
        std::max(1, static_cast<int>(std::lround(static_cast<float>(sourceHeight) * drawScale)));
    auto surface = Surface::Make(context, surfaceWidth, surfaceHeight, false, 1, false, 0,
                                 filtered->colorSpace());
    if (surface == nullptr) {
      return -2;
    }
    auto canvas = surface->getCanvas();
    canvas->scale(drawScale, drawScale);
    canvas->drawImage(filtered, offset.x, offset.y);

    TestImage result = {surfaceWidth, surfaceHeight, {}};
    result.pixels.resize(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) *
                         4);
    auto info = ImageInfo::Make(result.width, result.height, ColorType::RGBA_8888,
                                AlphaType::Premultiplied);
    if (!surface->readPixels(info, result.pixels.data())) {
      return -3;
    }
    // The source is opaque and the interior is farther than the maximum displacement from its
    // edges, so every interior pixel must retain full alpha.
    auto inset =
        static_cast<int>(std::ceil(TextureGrainMaximumDisplacement(params) * drawScale)) + 1;
    if (result.width <= 2 * inset || result.height <= 2 * inset) {
      return -4;
    }
    int missingPixels = 0;
    for (int y = inset; y < result.height - inset; ++y) {
      for (int x = inset; x < result.width - inset; ++x) {
        auto alphaOffset =
            (static_cast<size_t>(y) * static_cast<size_t>(result.width) + static_cast<size_t>(x)) *
                4 +
            3;
        missingPixels += result.pixels[alphaOffset] != 255;
      }
    }
    return missingPixels;
  };

  EXPECT_EQ(countMissingInteriorPixels(false), 0);
  EXPECT_EQ(countMissingInteriorPixels(true), 0);
}

TGFX_TEST(TextureImageFilterTest, ThinPictureImageUsesAnisotropicRasterScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;
  auto sourceWidth = textureLimit + 4096;
  auto source = MakeThinPictureImage(sourceWidth, 1);
  ASSERT_TRUE(source != nullptr);
  auto params = MakeTextureGrainParams(16.0f, 16.0f, 1.0f,
                                       Point::Make(static_cast<float>(sourceWidth) * 0.5f, 0.5f),
                                       3491, 1.0f, false);
  Point offset = {};
  auto filtered = source->makeWithFilter(std::make_shared<TextureImageFilter>(params), &offset);
  ASSERT_TRUE(filtered != nullptr);
  ASSERT_GT(filtered->width(), textureLimit);

  constexpr int outputWidth = 128;
  auto surface = Surface::Make(context, outputWidth, 1);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->scale(static_cast<float>(outputWidth) / static_cast<float>(filtered->width()), 1.0f);
  canvas->drawImage(filtered, offset.x, offset.y);

  TestImage result = {outputWidth, 1, {}};
  result.pixels.resize(static_cast<size_t>(outputWidth) * 4);
  auto info = ImageInfo::Make(outputWidth, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  ASSERT_TRUE(surface->readPixels(info, result.pixels.data()));
  int visiblePixels = 0;
  for (int x = 0; x < outputWidth; ++x) {
    visiblePixels += PixelAt(result, x, 0)[3] != 0;
  }
  EXPECT_EQ(visiblePixels, outputWidth);
}

TGFX_TEST(TextureImageFilterTest, ExplicitSourceRasterPolicyIgnoresDrawRect) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto sourceImage = MakeLargePatternImage(10000, 200);
  ASSERT_TRUE(sourceImage != nullptr);
  auto source = CountingImage::Make(sourceImage);
  ASSERT_TRUE(source != nullptr);
  auto params = MakeTextureGrainParams(16.0f, 16.0f, 2000.0f, Point::Make(5000.0f, 100.0f), 3491,
                                       1.0f, false);
  TextureSourceRasterPolicy policy = {};
  policy.scale = 0.125f;
  auto filter = std::make_shared<TextureImageFilter>(params, policy);
  auto sampling = SamplingOptions(FilterMode::Linear, MipmapMode::None);

  FPArgs largeDraw(context, 0, Rect::MakeXYWH(4900.0f, 90.0f, 128.0f, 20.0f), 1.0f);
  auto largeFragment =
      filter->asFragmentProcessor(source, largeDraw, sampling, SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(largeFragment != nullptr);
  EXPECT_FLOAT_EQ(source->lastDrawScale(), policy.scale);

  FPArgs smallDraw(context, 0, Rect::MakeXYWH(4900.0f, 90.0f, 64.0f, 10.0f), 1.0f);
  auto smallFragment =
      filter->asFragmentProcessor(source, smallDraw, sampling, SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(smallFragment != nullptr);
  EXPECT_FLOAT_EQ(source->lastDrawScale(), policy.scale);
}

TGFX_TEST(TextureImageFilterTest, DisplacementBasisUsesSourcePixelUnits) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = CountingImage::Make(MakeLargePatternImage(320, 240));
  ASSERT_TRUE(source != nullptr);
  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 8.0f, Point::Make(160.0f, 120.0f), 3491, 1.0f, false);
  auto filter = std::make_shared<TextureImageFilter>(params);
  Matrix sourceFromDraw = Matrix::MakeScale(2.0f);
  FPArgs args(context, 0, Rect::MakeWH(160.0f, 120.0f));
  auto fragment = filter->asFragmentProcessor(source, args,
                                              SamplingOptions(FilterMode::Linear, MipmapMode::None),
                                              SrcRectConstraint::Fast, &sourceFromDraw);
  ASSERT_TRUE(fragment != nullptr);

  auto grain = static_cast<const TextureGrainFragmentProcessor*>(fragment.get());
  auto displaced = grain->childProcessor(0);
  auto noise = grain->childProcessor(grain->numChildProcessors() - 1);
  ASSERT_EQ(displaced->numCoordTransforms(), 1U);
  ASSERT_EQ(noise->numCoordTransforms(), 1U);

  auto noiseFromDraw = noise->coordTransform(0)->getTotalMatrix();
  Matrix drawFromSource = Matrix::I();
  ASSERT_TRUE(noiseFromDraw.invert(&drawFromSource));
  auto expectedSourceToTexture = displaced->coordTransform(0)->getTotalMatrix();
  expectedSourceToTexture.preConcat(drawFromSource);
  TextureGrainOffsetBasis actualBasis = {};
  ASSERT_TRUE(TextureGrainFragmentProcessor::ComputeOffsetBasis(
      displaced->coordTransform(0)->getTotalMatrix(), noiseFromDraw, &actualBasis));
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
  expectedSourceToTexture.mapPoints(points, 3);
  EXPECT_NEAR(actualBasis.x.x, points[1].x - points[0].x, 1.0e-6f);
  EXPECT_NEAR(actualBasis.x.y, points[1].y - points[0].y, 1.0e-6f);
  EXPECT_NEAR(actualBasis.y.x, points[2].x - points[0].x, 1.0e-6f);
  EXPECT_NEAR(actualBasis.y.y, points[2].y - points[0].y, 1.0e-6f);

  auto sourceToTexture = expectedSourceToTexture;
  Matrix textureToSource = Matrix::I();
  ASSERT_TRUE(sourceToTexture.invert(&textureToSource));
  auto radiusSource = params.radius * params.sourcePixelsPerLayerUnit;
  Point texturePoints[] = {
      {0.0f, 0.0f},
      {actualBasis.x.x * radiusSource, actualBasis.x.y * radiusSource},
  };
  textureToSource.mapPoints(texturePoints, 2);
  EXPECT_NEAR(texturePoints[1].x - texturePoints[0].x, radiusSource, 1.0e-3f);
  EXPECT_NEAR(texturePoints[1].y - texturePoints[0].y, 0.0f, 1.0e-3f);
}

TGFX_TEST(TextureImageFilterTest, SourceRasterGridStaysAlignedAtSourceBoundary) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = CountingImage::Make(MakeLargePatternImage(900, 760));
  ASSERT_TRUE(source != nullptr);
  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 10.0f, Point::Make(450.0f, 380.0f), 3491, 9.0f, false);
  TextureSourceRasterPolicy policy = {};
  policy.scale = 0.25f;
  auto filter = std::make_shared<TextureImageFilter>(params, policy);
  auto sampling = SamplingOptions(FilterMode::Linear, MipmapMode::None);

  const Rect drawRects[] = {
      Rect::MakeXYWH(0.0f, 100.0f, 128.0f, 64.0f),
      Rect::MakeXYWH(128.0f, 100.0f, 128.0f, 64.0f),
      Rect::MakeXYWH(256.0f, 100.0f, 128.0f, 64.0f),
  };
  for (const auto& drawRect : drawRects) {
    FPArgs args(context, 0, drawRect);
    auto fragment =
        filter->asFragmentProcessor(source, args, sampling, SrcRectConstraint::Fast, nullptr);
    ASSERT_TRUE(fragment != nullptr);
    ASSERT_FALSE(source->uvOrigins().empty());
    auto origin = source->uvOrigins().back();
    auto step = 1.0f / policy.scale;
    EXPECT_NEAR(origin.x / step, std::round(origin.x / step), 1.0e-5f);
    EXPECT_NEAR(origin.y / step, std::round(origin.y / step), 1.0e-5f);
  }
}

TGFX_TEST(TextureImageFilterTest, ClipAlphaUsesOriginalSamplingBasisWhenReduced) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int sourceHeight = 64;
  constexpr int holeWidth = 4;
  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;
  auto sourceWidth = textureLimit + 4096;
  auto holeLeft = sourceWidth / 2;
  auto source = MakeHoleyPictureImage(sourceWidth, sourceHeight, holeLeft, holeWidth);
  ASSERT_TRUE(source != nullptr);
  auto params = MakeTextureGrainParams(
      16.0f, 16.0f, 0.1f, Point::Make(static_cast<float>(sourceWidth) * 0.5f, sourceHeight * 0.5f),
      3491, 1.0f, true);
  Point offset = {};
  auto filtered = source->makeWithFilter(std::make_shared<TextureImageFilter>(params), &offset);
  ASSERT_TRUE(filtered != nullptr);

  constexpr float drawScale = 0.25f;
  auto outputWidth = static_cast<int>(std::lround(static_cast<float>(sourceWidth) * drawScale));
  auto outputHeight = static_cast<int>(std::lround(static_cast<float>(sourceHeight) * drawScale));
  auto surface = Surface::Make(context, outputWidth, outputHeight);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->scale(drawScale, drawScale);
  canvas->drawImage(filtered, offset.x, offset.y);

  TestImage result = {outputWidth, outputHeight, {}};
  result.pixels.resize(static_cast<size_t>(outputWidth) * static_cast<size_t>(outputHeight) * 4);
  auto info =
      ImageInfo::Make(outputWidth, outputHeight, ColorType::RGBA_8888, AlphaType::Premultiplied);
  ASSERT_TRUE(surface->readPixels(info, result.pixels.data()));
  auto holeOutputLeft = static_cast<int>(std::floor(static_cast<float>(holeLeft) * drawScale));
  auto holeOutputRight =
      static_cast<int>(std::ceil(static_cast<float>(holeLeft + holeWidth) * drawScale));
  auto midY = outputHeight / 2;
  int minimumHoleAlpha = 255;
  for (int x = holeOutputLeft; x < holeOutputRight; ++x) {
    minimumHoleAlpha = std::min(minimumHoleAlpha, static_cast<int>(PixelAt(result, x, midY)[3]));
  }
  EXPECT_LT(minimumHoleAlpha, 220);
  EXPECT_EQ(PixelAt(result, holeOutputLeft - 2, midY)[3], 255);
  EXPECT_EQ(PixelAt(result, holeOutputRight + 1, midY)[3], 255);
}

TGFX_TEST(TextureImageFilterTest, AnisotropicCropUsesLinearSampling) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  TestImage sourcePixels = {1, 100, {}};
  sourcePixels.pixels.resize(static_cast<size_t>(sourcePixels.width) *
                             static_cast<size_t>(sourcePixels.height) * 4);
  for (int y = 0; y < sourcePixels.height; ++y) {
    SetPremultipliedPixel(&sourcePixels, 0, y, 255, 255, 255, (y & 1) ? 0 : 255);
  }
  auto source = CountingImage::Make(MakeImage(sourcePixels));
  ASSERT_TRUE(source != nullptr);
  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 0.001f, Point::Make(0.5f, 50.0f), 3491, 1.0f, true);
  auto filtered = source->makeWithFilter(std::make_shared<TextureImageFilter>(params));
  ASSERT_TRUE(filtered != nullptr);

  auto surface = Surface::Make(context, 1, 50);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->scale(0.5f, 0.5f);
  canvas->drawImage(filtered);
  context->flush();

  EXPECT_GT(source->asFragmentProcessorCount(), 0);
  EXPECT_EQ(source->lastFilterMode(), FilterMode::Linear);
}

TGFX_TEST(TextureImageFilterTest, ScaledDrawUsesUnscaledSourceCrop) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeOpaqueMotif();
  auto sourceImage = MakeImage(source);
  ASSERT_TRUE(sourceImage != nullptr);

  auto params =
      MakeTextureGrainParams(18.0f, 18.0f, 0.001f, Point::Make(160.0f, 120.0f), 3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  Point offset = {};
  auto filtered = sourceImage->makeWithFilter(filter, &offset);
  ASSERT_TRUE(filtered != nullptr);
  EXPECT_EQ(offset, Point::Zero());

  auto renderScaled = [&](const std::shared_ptr<Image>& image) {
    TestImage result = {source.width / 2, source.height / 2, {}};
    result.pixels.resize(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) *
                         4);
    auto surface = Surface::Make(context, result.width, result.height, false, 1, false, 0,
                                 image->colorSpace());
    if (surface == nullptr) {
      return result;
    }
    auto canvas = surface->getCanvas();
    canvas->scale(0.5f, 0.5f);
    canvas->drawImage(image);
    auto info = ImageInfo::Make(result.width, result.height, ColorType::RGBA_8888,
                                AlphaType::Premultiplied);
    if (!surface->readPixels(info, result.pixels.data())) {
      result.pixels.assign(result.pixels.size(), 0);
    }
    return result;
  };

  auto direct = renderScaled(filtered);
  auto original = renderScaled(sourceImage);

  auto metrics = Compare(direct, original);
  EXPECT_LE(metrics.meanDifference, 0.1);
  EXPECT_LE(metrics.fractionOverFour, 0.001);
  EXPECT_LE(metrics.maxDifference, 4);
}

TGFX_TEST(TextureImageFilterTest, ScaledCropUsesRoundedDrawScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int sourceWidth = 320;
  constexpr int sourceHeight = 240;
  constexpr float drawScale = 0.37f;
  auto source = CountingImage::Make(MakeImage(MakeOpaqueMotif()));
  ASSERT_TRUE(source != nullptr);

  auto params = MakeTextureGrainParams(
      18.0f, 18.0f, 2.0f, Point::Make(sourceWidth * 0.5f, sourceHeight * 0.5f), 3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset);
  ASSERT_TRUE(filtered != nullptr);
  EXPECT_EQ(offset, Point::Zero());

  auto outputWidth =
      std::max(1, static_cast<int>(std::lround(static_cast<float>(sourceWidth) * drawScale)));
  auto outputHeight =
      std::max(1, static_cast<int>(std::lround(static_cast<float>(sourceHeight) * drawScale)));
  auto surface = Surface::Make(context, outputWidth, outputHeight);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();
  canvas->scale(drawScale, drawScale);
  canvas->drawImage(filtered);
  context->flush();

  auto expectedScale =
      std::max(std::ceil(static_cast<float>(sourceWidth) * drawScale) / sourceWidth,
               std::ceil(static_cast<float>(sourceHeight) * drawScale) / sourceHeight);
  EXPECT_GT(source->asFragmentProcessorCount(), 0);
  EXPECT_FLOAT_EQ(source->lastDrawScale(), expectedScale);
}

TGFX_TEST(TextureImageFilterTest, MaxParametersComplexImageClipPair) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = LoadScaledImage("resources/assets/bridge.jpg", 500);
  ASSERT_FALSE(source.pixels.empty());
  auto center = Point::Make(static_cast<float>(source.width) * 0.5f,
                            static_cast<float>(source.height) * 0.5f);
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height));
  auto render = [&](bool preserveInputAlpha) {
    auto params =
        MakeTextureGrainParams(100.0f, 100.0f, 100.0f, center, 3491, 1.0f, preserveInputAlpha);
    auto filter = std::make_shared<TextureImageFilter>(params);
    auto bounds = filter->filterBounds(sourceBounds);
    TestImage blank = {static_cast<int>(bounds.width()), static_cast<int>(bounds.height()), {}};
    blank.pixels.resize(static_cast<size_t>(blank.width) * static_cast<size_t>(blank.height) * 4);
    auto result = RenderOnGPU(context, source, blank, filter, bounds);
    return std::make_pair(std::move(result), bounds);
  };

  auto clipped = render(true);
  auto unclipped = render(false);
  EXPECT_EQ(clipped.second, sourceBounds);
  EXPECT_GT(unclipped.second.width(), clipped.second.width());
  EXPECT_EQ(
      CountAlphaOutsideSourceBounds(clipped.first, clipped.second, source.width, source.height), 0);
  EXPECT_GT(
      CountAlphaOutsideSourceBounds(unclipped.first, unclipped.second, source.width, source.height),
      0);
  auto sourceImage = MakeImage(source);
  auto original = RenderImageOnGPU(context, sourceImage, source.width, source.height);
  EXPECT_GT(Compare(clipped.first, original).meanDifference, 0.1);
}

TGFX_TEST(TextureImageFilterTest, LocalCropMatchesFullRender) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto filterWithCrop = [&](const std::shared_ptr<Image>& sourceImage,
                            const std::shared_ptr<ImageFilter>& filter, const Rect& crop) {
    Point offset = {};
    auto filtered = sourceImage->makeWithFilter(filter, &offset, &crop);
    EXPECT_EQ(offset.x, crop.left);
    EXPECT_EQ(offset.y, crop.top);
    return filtered;
  };

  SCOPED_TRACE("source within texture limit");
  auto source = MakeOpaqueMotif();
  auto sourceImage = MakeImage(source);
  ASSERT_TRUE(sourceImage != nullptr);
  auto params = MakeTextureGrainParams(18.0f, 18.0f, 30.0f, Point::Make(160.0f, 120.0f), 3491);
  auto filter = std::make_shared<TextureImageFilter>(params);
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source.width), static_cast<float>(source.height));
  auto fullBounds = filter->filterBounds(sourceBounds);
  TestImage fullBlank = {static_cast<int>(fullBounds.width()),
                         static_cast<int>(fullBounds.height()),
                         {}};
  fullBlank.pixels.resize(static_cast<size_t>(fullBlank.width) *
                          static_cast<size_t>(fullBlank.height) * 4);
  auto full = RenderOnGPU(context, source, fullBlank, filter, fullBounds);
  ASSERT_EQ(full.width, fullBlank.width);

  Rect cropRect = Rect::MakeXYWH(80.0f, 60.0f, 160.0f, 120.0f);
  auto croppedImage = filterWithCrop(sourceImage, filter, cropRect);
  ASSERT_TRUE(croppedImage != nullptr);
  EXPECT_EQ(croppedImage->width(), static_cast<int>(cropRect.width()));
  EXPECT_EQ(croppedImage->height(), static_cast<int>(cropRect.height()));
  auto cropped =
      RenderImageOnGPU(context, croppedImage, croppedImage->width(), croppedImage->height());

  const auto expectedWidth = static_cast<int>(cropRect.width());
  const auto expectedHeight = static_cast<int>(cropRect.height());
  TestImage expected = {expectedWidth, expectedHeight, {}};
  expected.pixels.resize(static_cast<size_t>(expectedWidth) * static_cast<size_t>(expectedHeight) *
                         4);
  auto fullLeft = static_cast<int>(cropRect.left - fullBounds.left);
  auto fullTop = static_cast<int>(cropRect.top - fullBounds.top);
  for (int y = 0; y < expected.height; ++y) {
    for (int x = 0; x < expected.width; ++x) {
      auto pixel = PixelAt(full, fullLeft + x, fullTop + y);
      auto offset =
          (static_cast<size_t>(y) * static_cast<size_t>(expected.width) + static_cast<size_t>(x)) *
          4;
      expected.pixels[offset] = pixel[0];
      expected.pixels[offset + 1] = pixel[1];
      expected.pixels[offset + 2] = pixel[2];
      expected.pixels[offset + 3] = pixel[3];
    }
  }

  auto metrics = Compare(cropped, expected);
  EXPECT_LE(metrics.meanDifference, 0.1);
  EXPECT_LE(metrics.fractionOverFour, 0.0001);
  EXPECT_LE(metrics.maxDifference, 8);
  {
    SCOPED_TRACE("source above texture limit");
    auto side = std::max(context->gpu()->limits()->maxTextureDimension2D + 128, 4096);
    auto image = MakeLargePatternImage(side, side);
    ASSERT_TRUE(image != nullptr);
    auto params = MakeTextureGrainParams(18.0f, 14.0f, 9.0f, Point::Make(260.0f, 260.0f), 3491);
    auto filter = std::make_shared<TextureImageFilter>(params);
    auto crop = Rect::MakeXYWH(512.0f, 768.0f, 2300.0f, 256.0f);
    auto filtered = filterWithCrop(image, filter, crop);
    ASSERT_TRUE(filtered != nullptr);

    auto verifyPattern = [&](const TestImage& result) {
      int maxDifference = 0;
      int samples = 0;
      auto firstCellX =
          static_cast<int>(std::floor(crop.left / LargePatternCellSize)) * LargePatternCellSize +
          LargePatternCellSize / 2;
      auto firstCellY =
          static_cast<int>(std::floor(crop.top / LargePatternCellSize)) * LargePatternCellSize +
          LargePatternCellSize / 2;
      if (firstCellX < static_cast<int>(crop.left)) {
        firstCellX += LargePatternCellSize;
      }
      if (firstCellY < static_cast<int>(crop.top)) {
        firstCellY += LargePatternCellSize;
      }
      for (int sourceY = firstCellY; sourceY < static_cast<int>(crop.bottom);
           sourceY += LargePatternCellSize) {
        for (int sourceX = firstCellX; sourceX < static_cast<int>(crop.right);
             sourceX += LargePatternCellSize) {
          auto outputX = sourceX - static_cast<int>(crop.left);
          auto outputY = sourceY - static_cast<int>(crop.top);
          auto expected = LargePatternColorAt(sourceX, sourceY);
          auto actual = PixelAt(result, outputX, outputY);
          for (size_t channel = 0; channel < 3; ++channel) {
            maxDifference = std::max(maxDifference, std::abs(actual[channel] - expected[channel]));
          }
          samples++;
        }
      }
      EXPECT_GT(samples, 0);
      EXPECT_LE(maxDifference, 2);
    };

    auto linear = RenderImageOnGPU(context, filtered, filtered->width(), filtered->height());
    verifyPattern(linear);
    auto nearest = RenderImageOnGPU(context, filtered, filtered->width(), filtered->height(),
                                    nullptr, 0.0f, 0.0f, SamplingOptions(FilterMode::Nearest));
    verifyPattern(nearest);
  }
}

}  // namespace tgfx
