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
#include <limits>
#include <locale>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "core/filters/TextureImageFilter.h"
#include "core/images/FilterImage.h"
#include "core/images/TextureImage.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "gpu/DrawingManager.h"
#include "gpu/TPArgs.h"
#include "gpu/glsl/processors/GLSLConstColorProcessor.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gtest/gtest.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageCodec.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/YUVData.h"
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

class TextureImageFilterTestPeer : public TextureImageFilter {
 public:
  using TextureImageFilter::asFragmentProcessor;

  explicit TextureImageFilterTestPeer(const TextureGrainParams& params)
      : TextureImageFilter(params) {
  }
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
    // This wrapper exercises generic fragment processor paths, not PictureImage replay.
    return Type::Buffer;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs&) const override {
    return nullptr;
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override {
    count++;
    _lastDrawScale = args.drawScale;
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
};

class CountingImageFilter : public ImageFilter {
 public:
  mutable int lockCount = 0;
  mutable Rect lastLockBounds = {};

 protected:
  Type type() const override {
    return Type::Color;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection) const override {
    return rect;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(std::shared_ptr<Image> source,
                                                 const Rect& renderBounds,
                                                 const TPArgs& args) const override {
    lockCount++;
    lastLockBounds = renderBounds;
    return ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override {
    return FragmentProcessor::Make(std::move(source), args, sampling, constraint, uvMatrix);
  }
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

// Independent CPU mirror of the GLSL grain field used to validate conservative window bounds.
struct GrainGradient {
  Point x = Point::Zero();
  Point y = Point::Zero();
};

int WrapGrainCell(float value) {
  auto result = std::fmod(value, static_cast<float>(TextureGrainTableSize));
  if (result < 0.0f) {
    result += TextureGrainTableSize;
  }
  return static_cast<int>(result);
}

GrainGradient GetGrainGradient(const Point& cell, const Point& seedOffset) {
  auto x = WrapGrainCell(cell.x + seedOffset.x);
  auto y = WrapGrainCell(cell.y + seedOffset.y);
  const auto& table = TextureGrainGradientTable();
  auto offset = (static_cast<size_t>(y) * TextureGrainTableSize + static_cast<size_t>(x)) * 4;
  auto decode = [](uint8_t value) { return static_cast<float>(value) * (2.0f / 255.0f) - 1.0f; };
  GrainGradient result = {};
  result.x = Point::Make(decode(table[offset]), decode(table[offset + 1]));
  result.y = Point::Make(decode(table[offset + 2]), decode(table[offset + 3]));
  return result;
}

Point EvaluateGrainNoise(const TextureGrainParams& params, const Point& sourcePoint) {
  auto position = Point::Make((sourcePoint.x - params.centerInSourcePixels.x) * params.frequencyX /
                                  params.sourcePixelsPerLayerUnit,
                              (sourcePoint.y - params.centerInSourcePixels.y) * params.frequencyY /
                                  params.sourcePixelsPerLayerUnit);
  Point result = Point::Zero();
  float weight = 1.0f;
  float scale = 1.0f;
  for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
    auto noisePosition = Point::Make(position.x * scale, position.y * scale);
    auto base = Point::Make(std::floor(noisePosition.x), std::floor(noisePosition.y));
    auto fraction = Point::Make(noisePosition.x - base.x, noisePosition.y - base.y);
    auto smoothX = fraction.x * fraction.x * (3.0f - 2.0f * fraction.x);
    auto smoothY = fraction.y * fraction.y * (3.0f - 2.0f * fraction.y);
    auto seedOffset = TextureGrainSeedOffset(params.seed, octave);
    auto g00 = GetGrainGradient(base, seedOffset);
    auto g10 = GetGrainGradient(Point::Make(base.x + 1.0f, base.y), seedOffset);
    auto g01 = GetGrainGradient(Point::Make(base.x, base.y + 1.0f), seedOffset);
    auto g11 = GetGrainGradient(Point::Make(base.x + 1.0f, base.y + 1.0f), seedOffset);
    auto offsetX = Point::Make(fraction.x - 1.0f, fraction.y);
    auto offsetY = Point::Make(fraction.x, fraction.y - 1.0f);
    auto offsetXY = Point::Make(fraction.x - 1.0f, fraction.y - 1.0f);
    auto bottomLeft = Point::Make(g00.x.x * fraction.x + g00.x.y * fraction.y,
                                  g00.y.x * fraction.x + g00.y.y * fraction.y);
    auto bottomRight = Point::Make(g10.x.x * offsetX.x + g10.x.y * offsetX.y,
                                   g10.y.x * offsetX.x + g10.y.y * offsetX.y);
    auto topLeft = Point::Make(g01.x.x * offsetY.x + g01.x.y * offsetY.y,
                               g01.y.x * offsetY.x + g01.y.y * offsetY.y);
    auto topRight = Point::Make(g11.x.x * offsetXY.x + g11.x.y * offsetXY.y,
                                g11.y.x * offsetXY.x + g11.y.y * offsetXY.y);
    auto bottom = Point::Make(bottomLeft.x + (bottomRight.x - bottomLeft.x) * smoothX,
                              bottomLeft.y + (bottomRight.y - bottomLeft.y) * smoothX);
    auto top = Point::Make(topLeft.x + (topRight.x - topLeft.x) * smoothX,
                           topLeft.y + (topRight.y - topLeft.y) * smoothX);
    auto value = Point::Make(bottom.x + (top.x - bottom.x) * smoothY,
                             bottom.y + (top.y - bottom.y) * smoothY);
    result.x += value.x * weight;
    result.y += value.y * weight;
    weight *= TextureGrainPersistence;
    scale *= TextureGrainOctaveScale;
  }
  return result;
}

bool SampleDisplacementBounds(const TextureGrainParams& params, const Rect& drawRect,
                              float drawScale, const Matrix* uvMatrix,
                              TextureGrainDisplacementBounds* bounds) {
  if (bounds == nullptr || !(drawScale > 0.0f) || !std::isfinite(drawScale)) {
    return false;
  }
  auto countX = static_cast<int>(std::ceil(static_cast<double>(drawRect.width()) * drawScale));
  auto countY = static_cast<int>(std::ceil(static_cast<double>(drawRect.height()) * drawScale));
  if (countX <= 0 || countY <= 0) {
    return false;
  }
  *bounds = {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
             std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
  auto step = 1.0f / drawScale;
  auto radiusSource = params.radius * params.sourcePixelsPerLayerUnit;
  for (int y = 0; y < countY; ++y) {
    auto localY = drawRect.top + (static_cast<float>(y) + 0.5f) * step;
    for (int x = 0; x < countX; ++x) {
      auto localX = drawRect.left + (static_cast<float>(x) + 0.5f) * step;
      auto sourcePoint =
          uvMatrix == nullptr ? Point::Make(localX, localY) : uvMatrix->mapXY(localX, localY);
      auto noise = EvaluateGrainNoise(params, sourcePoint);
      auto dx = radiusSource * noise.x;
      auto dy = radiusSource * noise.y;
      if (!std::isfinite(dx) || !std::isfinite(dy)) {
        return false;
      }
      bounds->minDx = std::min(bounds->minDx, dx);
      bounds->maxDx = std::max(bounds->maxDx, dx);
      bounds->minDy = std::min(bounds->minDy, dy);
      bounds->maxDy = std::max(bounds->maxDy, dy);
    }
  }
  return true;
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

std::shared_ptr<Image> MakeTextureSnapshot(Context* context, const TestImage& image,
                                           const SamplingOptions& sampling = SamplingOptions()) {
  auto source = MakeImage(image);
  if (context == nullptr || source == nullptr) {
    return nullptr;
  }
  auto surface = Surface::Make(context, image.width, image.height);
  if (surface == nullptr) {
    return nullptr;
  }
  surface->getCanvas()->drawImage(source, 0.0f, 0.0f, sampling);
  return surface->makeImageSnapshot();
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

TestImage ReadSurface(Surface* surface) {
  TestImage result = {};
  if (surface == nullptr) {
    return result;
  }
  result.width = surface->width();
  result.height = surface->height();
  result.pixels.resize(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) * 4);
  auto info =
      ImageInfo::Make(result.width, result.height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, result.pixels.data())) {
    result.pixels.assign(result.pixels.size(), 0);
  }
  return result;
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
  return ReadSurface(surface.get());
}

TestImage RenderImageScaled(Context* context, const std::shared_ptr<Image>& image, float scale,
                            const Point& offset = Point::Zero(),
                            const SamplingOptions& sampling = SamplingOptions()) {
  if (context == nullptr || image == nullptr || !std::isfinite(scale) || scale <= 0.0f) {
    return {};
  }
  auto width =
      std::max(1, static_cast<int>(std::lround(static_cast<float>(image->width()) * scale)));
  auto height =
      std::max(1, static_cast<int>(std::lround(static_cast<float>(image->height()) * scale)));
  auto surface = Surface::Make(context, width, height, false, 1, false, 0, image->colorSpace());
  if (surface == nullptr) {
    return {};
  }
  auto canvas = surface->getCanvas();
  canvas->scale(scale, scale);
  canvas->drawImage(image, offset.x, offset.y, sampling);
  return ReadSurface(surface.get());
}

int CountVisiblePixels(const TestImage& image) {
  int count = 0;
  for (size_t offset = 3; offset < image.pixels.size(); offset += 4) {
    count += image.pixels[offset] != 0;
  }
  return count;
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
  auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
  auto drawBounds = Rect::MakeWH(128.0f, 128.0f);
  auto filteredBounds = filter->filterBounds(drawBounds, MapDirection::Forward);
  EXPECT_GT(filteredBounds.width(), drawBounds.width());

  FPArgs args(context, 0, drawBounds);
  auto fragment = filter->asFragmentProcessor(source, args, SamplingOptions(),
                                              SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(fragment != nullptr);
  EXPECT_EQ(fragment->name(), "TextureGrainFragmentProcessor");
}

TGFX_TEST(TextureImageFilterTest, ClipOffDropsUnusedUnshiftedWindowAtExtremeScale) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  if (context->gpu()->limits()->maxTextureDimension2D < 4096) {
    GTEST_SKIP() << "The regression requires room for the displaced source window.";
  }

  // Clip-off samples only displaced content, so an unused unshifted window must not enlarge this
  // already oversized source crop.
  constexpr int sourceWidth = 124724;
  constexpr int sourceHeight = 160359;
  auto source = MakeThinPictureImage(sourceWidth, sourceHeight);
  ASSERT_TRUE(source != nullptr);
  auto params = MakeTextureGrainParams(26.0f, 20.0f, 16.0f, Point::Make(-81168.375f, 57412.656f),
                                       3491U, 1979.733276f, false);
  auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
  auto drawBounds = Rect::MakeXYWH(159694.156f, 159881.562f, 256.0f, 256.0f);
  FPArgs args(context, 0, drawBounds);
  Matrix uvMatrix = Matrix::MakeTrans(-79190.0f, -79190.0f);
  auto fragment = filter->asFragmentProcessor(source, args,
                                              SamplingOptions(FilterMode::Linear, MipmapMode::None),
                                              SrcRectConstraint::Fast, &uvMatrix);
  ASSERT_TRUE(fragment != nullptr);
  auto grain = static_cast<const TextureGrainFragmentProcessor*>(fragment.get());
  EXPECT_EQ(grain->numChildProcessors(), 2U);
}

TGFX_TEST(TextureImageFilterTest, ExistingTextureIsSampledDirectly) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;
  auto surface = Surface::Make(context, textureLimit, 8);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::Red());
  context->flushAndSubmit(true);
  auto textureImage = surface->makeImageSnapshot();
  ASSERT_TRUE(textureImage != nullptr);
  ASSERT_EQ(Types::Get(textureImage.get()), Types::ImageType::Texture);
  auto sourceTextureView =
      static_cast<const TextureImage*>(textureImage.get())->getTextureProxy()->getTextureView();
  ASSERT_NE(sourceTextureView, nullptr);

  auto params = MakeTextureGrainParams(
      16.0f, 16.0f, 1.0f, Point::Make(static_cast<float>(textureLimit) * 0.5f, 4.0f), 3491);
  auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
  FPArgs args(context, 0, Rect::MakeWH(static_cast<float>(textureLimit), 8.0f));
  auto fragment = filter->asFragmentProcessor(textureImage, args,
                                              SamplingOptions(FilterMode::Linear, MipmapMode::None),
                                              SrcRectConstraint::Fast, nullptr);
  ASSERT_TRUE(fragment != nullptr);
  EXPECT_EQ(fragment->name(), "TextureGrainFragmentProcessor");
  auto grain = static_cast<const TextureGrainFragmentProcessor*>(fragment.get());
  ASSERT_EQ(grain->numChildProcessors(), 2U);
  auto displaced = grain->childProcessor(0);
  ASSERT_GT(displaced->numTextureSamplers(), 0U);
  EXPECT_EQ(displaced->textureAt(0), sourceTextureView->getTexture());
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

static const FragmentProcessor* FindTextureLeaf(const FragmentProcessor* root) {
  for (FragmentProcessor::Iter it(root); const auto* fp = it.next();) {
    if (fp->numTextureSamplers() > 0) {
      return fp;
    }
  }
  return nullptr;
}

TGFX_TEST(TextureImageFilterTest, PreserveAlphaUsesOriginalSamplingBasis) {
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
  auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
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
  // FilterImage's inline wrapper adds an outer FP node around the sampled texture.
  displaced = FindTextureLeaf(displaced);
  unshifted = FindTextureLeaf(unshifted);
  attenuated = FindTextureLeaf(attenuated);
  ASSERT_NE(displaced, nullptr);
  ASSERT_NE(unshifted, nullptr);
  ASSERT_NE(attenuated, nullptr);
  EXPECT_EQ(displaced->textureAt(0), attenuated->textureAt(0));
  ASSERT_NE(displaced->textureAt(0), nullptr);
  EXPECT_NE(displaced->textureAt(0), unshifted->textureAt(0));
}

TGFX_TEST(TextureImageFilterTest, NoiseParametersAreStable) {
  EXPECT_EQ(TextureGrainTableSize, 256);
  EXPECT_EQ(TextureGrainOctaveCount, 3);
  EXPECT_FLOAT_EQ(TextureGrainWeightSum(), 1.75f);
  EXPECT_FLOAT_EQ(TextureGrainMaximumOctaveScale(), 4.0f);
  EXPECT_FLOAT_EQ(TextureGrainDisplacementScale, 1.25f);
  EXPECT_EQ(StableHash(TextureGrainGradientTable()), 0x66462086ff97aef0ULL);
  EXPECT_EQ(TextureGrainSeedOffset(3491, 0), Point::Make(228.0f, 93.0f));
  EXPECT_EQ(TextureGrainSeedOffset(3491, 2), Point::Make(141.0f, 56.0f));
  EXPECT_EQ(TextureGrainSeed(3491), 7269341U);
  EXPECT_NE(TextureGrainSeed(0), 0U);
  EXPECT_LE(TextureGrainSeed(0xFFFFFFFFU), 0xFFFFFFU);
  EXPECT_NE(TextureGrainSeed(0xF1234567U), TextureGrainSeed(0x71234567U));
}

TGFX_TEST(TextureImageFilterTest, DisplacementBoundsAreConservative) {
  auto expectContains = [](const TextureGrainDisplacementBounds& estimated,
                           const TextureGrainDisplacementBounds& sampled) {
    EXPECT_LE(estimated.minDx, sampled.minDx);
    EXPECT_GE(estimated.maxDx, sampled.maxDx);
    EXPECT_LE(estimated.minDy, sampled.minDy);
    EXPECT_GE(estimated.maxDy, sampled.maxDy);
  };
  {
    SCOPED_TRACE("current draw rect");
    auto params =
        MakeTextureGrainParams(25.0f, 19.0f, 12.0f, Point::Make(50.0f, 40.0f), 3491, 2.0f, false);
    TextureGrainDisplacementBounds first = {};
    ASSERT_TRUE(SampleDisplacementBounds(params, Rect::MakeXYWH(0.0f, 0.0f, 64.0f, 48.0f), 2.0f,
                                         nullptr, &first));
    auto maximum = TextureGrainMaximumDisplacement(params);
    EXPECT_GE(first.minDx, -maximum);
    EXPECT_LE(first.maxDx, maximum);
    EXPECT_GE(first.minDy, -maximum);
    EXPECT_LE(first.maxDy, maximum);

    TextureGrainDisplacementBounds second = {};
    ASSERT_TRUE(SampleDisplacementBounds(params, Rect::MakeXYWH(320.0f, 160.0f, 64.0f, 48.0f), 2.0f,
                                         nullptr, &second));
    EXPECT_TRUE(first.minDx != second.minDx || first.maxDx != second.maxDx ||
                first.minDy != second.minDy || first.maxDy != second.maxDy);
  }

  const std::array<Point, 4> centers = {Point::Make(50.0f, 40.0f), Point::Make(190.0f, 160.0f),
                                        Point::Make(-120.0f, 75.0f), Point::Make(2048.0f, 1536.0f)};
  for (uint32_t seed : {0U, 3491U, 0xF1234567U}) {
    for (const auto& center : centers) {
      SCOPED_TRACE(seed);
      SCOPED_TRACE(center.x);
      auto params = MakeTextureGrainParams(25.0f, 19.0f, 12.0f, center, seed, 2.0f, true);
      auto drawRect = Rect::MakeXYWH(center.x - 64.0f, center.y - 48.0f, 128.0f, 96.0f);
      Matrix matrix = Matrix::MakeScale(1.3f, 0.7f);
      matrix.postTranslate(17.0f, -9.0f);
      TextureGrainDisplacementBounds sampled = {};
      ASSERT_TRUE(SampleDisplacementBounds(params, drawRect, 2.0f, &matrix, &sampled));
      TextureGrainDisplacementBounds estimated = {};
      ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(params, drawRect, &matrix, &estimated));
      expectContains(estimated, sampled);
    }
  }

  SCOPED_TRACE("high density tile");
  auto params = MakeTextureGrainParams(22.0f, 16.0f, 12.0f, Point::Zero(), 7213U, 515.556f, true);
  auto drawRect = Rect::MakeXYWH(15300.0f, 15200.0f, 256.0f, 256.0f);
  TextureGrainDisplacementBounds sampled = {};
  ASSERT_TRUE(SampleDisplacementBounds(params, drawRect, 1.0f, nullptr, &sampled));
  TextureGrainDisplacementBounds estimated = {};
  ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(params, drawRect, nullptr, &estimated));
  expectContains(estimated, sampled);
  auto maximumDisplacement = TextureGrainMaximumDisplacement(params);
  EXPECT_LT(estimated.maxDx - estimated.minDx, maximumDisplacement);
  EXPECT_LT(estimated.maxDy - estimated.minDy, maximumDisplacement);

  SCOPED_TRACE("shader coordinate operation order");
  auto overflowParams = MakeTextureGrainParams(1.0e-37f, 1.0e-37f, 1.0f,
                                               Point::Make(-999.0f, -999.0f), 3491, 1000.0f, false);
  TextureGrainDisplacementBounds overflowBounds = {};
  ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(
      overflowParams, Rect::MakeXYWH(0.0f, 0.0f, 128.0f, 128.0f), nullptr, &overflowBounds));
  EXPECT_TRUE(std::isfinite(overflowBounds.minDx));
  EXPECT_TRUE(std::isfinite(overflowBounds.maxDx));
  EXPECT_TRUE(std::isfinite(overflowBounds.minDy));
  EXPECT_TRUE(std::isfinite(overflowBounds.maxDy));
}

TGFX_TEST(TextureImageFilterTest, ExtremeZoomEnvelopeStaysTight) {
  struct Case {
    const char* name;
    Point center;
    Point drawOrigin;
    float marginTolerance;
  };
  const std::array<Case, 2> cases = {{
      {"tileA", {-12216.3f, 7578.2f}, {5120.0f, 3900.0f}, 96.0f},
      {"tileB", {-12728.3f, 5468.2f}, {5376.0f, 5120.0f}, 200.0f},
  }};
  for (const auto& item : cases) {
    SCOPED_TRACE(item.name);
    auto params = MakeTextureGrainParams(4.0f, 4.0f, 4.0f, item.center, 0, 512.0f);
    auto drawRect = Rect::MakeXYWH(item.drawOrigin.x, item.drawOrigin.y, 256.0f, 256.0f);
    TextureGrainDisplacementBounds sampled = {};
    ASSERT_TRUE(SampleDisplacementBounds(params, drawRect, 1.0f, nullptr, &sampled));
    TextureGrainDisplacementBounds estimated = {};
    ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(params, drawRect, nullptr, &estimated));
    EXPECT_LE(estimated.minDx, sampled.minDx);
    EXPECT_GE(estimated.maxDx, sampled.maxDx);
    EXPECT_LE(estimated.minDy, sampled.minDy);
    EXPECT_GE(estimated.maxDy, sampled.maxDy);

    // Dense CPU samples validate the direct Bernstein bound. tileA's tighter limit also
    // distinguishes position/displacement correlation from the old Minkowski envelope.
    EXPECT_LE(estimated.maxDx - estimated.minDx,
              sampled.maxDx - sampled.minDx + item.marginTolerance);
    EXPECT_LE(estimated.maxDy - estimated.minDy,
              sampled.maxDy - sampled.minDy + item.marginTolerance);
  }

  SCOPED_TRACE("transformed draw");
  auto params =
      MakeTextureGrainParams(4.0f, 4.0f, 4.0f, Point::Make(-12216.3f, 7578.2f), 0, 512.0f);
  auto matrix = Matrix::MakeRotate(37.0f);
  matrix.postScale(1.2f, 0.8f);
  matrix.postTranslate(5120.0f, 3900.0f);
  auto drawRect = Rect::MakeXYWH(0.0f, 0.0f, 160.0f, 96.0f);
  TextureGrainDisplacementBounds sampled = {};
  ASSERT_TRUE(SampleDisplacementBounds(params, drawRect, 1.0f, &matrix, &sampled));
  TextureGrainDisplacementBounds estimated = {};
  ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(params, drawRect, &matrix, &estimated));
  EXPECT_LE(estimated.minDx, sampled.minDx);
  EXPECT_GE(estimated.maxDx, sampled.maxDx);
  EXPECT_LE(estimated.minDy, sampled.minDy);
  EXPECT_GE(estimated.maxDy, sampled.maxDy);

  // A large noise center can dominate float rounding even when the sampled source rect is small.
  SCOPED_TRACE("large center magnitude");
  auto largeCenterParams = MakeTextureGrainParams(1.0e9f, 1.0e9f, 1.0e8f,
                                                  Point::Make(1.0e7f, -1.0e7f), 123, 1.0f, false);
  // A large noise center can dominate float rounding even when the sampled source rect is small;
  // dense output samples cross 0.5 where float spacing at the 1e7 center changes by one pixel.
  auto largeCenterRect = Rect::MakeWH(0.502f, 0.502f);
  TextureGrainDisplacementBounds largeCenterSampled = {};
  ASSERT_TRUE(SampleDisplacementBounds(largeCenterParams, largeCenterRect, 500.0f, nullptr,
                                       &largeCenterSampled));
  TextureGrainDisplacementBounds largeCenterEstimated = {};
  ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(largeCenterParams, largeCenterRect, nullptr,
                                                     &largeCenterEstimated));
  EXPECT_LE(largeCenterEstimated.minDx, largeCenterSampled.minDx);
  EXPECT_GE(largeCenterEstimated.maxDx, largeCenterSampled.maxDx);
  EXPECT_LE(largeCenterEstimated.minDy, largeCenterSampled.minDy);
  EXPECT_GE(largeCenterEstimated.maxDy, largeCenterSampled.maxDy);
}

TGFX_TEST(TextureImageFilterTest, DirectEnvelopeCoversDenseSamplesAcrossScales) {
  auto buildCase = [](float scale, TextureGrainParams* params, Rect* drawRect) {
    auto sourceWidth = 250.0f * scale;
    auto sourceHeight = 190.0f * scale;
    auto center = Point::Make(sourceWidth * 0.5f, sourceHeight * 0.5f);
    *params = MakeTextureGrainParams(32.0f, 24.0f, 16.0f, center, 3491U, scale, true);
    *drawRect = Rect::MakeXYWH(center.x - 128.0f, center.y - 96.0f, 256.0f, 256.0f);
  };
  for (float scale : {4.0f, 13.0f, 40.0f}) {
    SCOPED_TRACE(scale);
    TextureGrainParams params = {};
    Rect drawRect = {};
    buildCase(scale, &params, &drawRect);
    TextureGrainDisplacementBounds sampled = {};
    ASSERT_TRUE(SampleDisplacementBounds(params, drawRect, 1.0f, nullptr, &sampled));
    TextureGrainDisplacementBounds estimated = {};
    TextureGrainEnvelopeStats stats = {};
    ASSERT_TRUE(
        EstimateTextureGrainDisplacementBounds(params, drawRect, nullptr, &estimated, &stats));
    EXPECT_LE(estimated.minDx, sampled.minDx);
    EXPECT_GE(estimated.maxDx, sampled.maxDx);
    EXPECT_LE(estimated.minDy, sampled.minDy);
    EXPECT_GE(estimated.maxDy, sampled.maxDy);
    EXPECT_FALSE(stats.globalFallback);
    EXPECT_LE(stats.rootCells, 256);
    EXPECT_LE(stats.evaluatedCells, 256 + 4 * 128);
    EXPECT_LE(stats.splits, 4 * 128);
    EXPECT_GT(stats.evaluatedCells, stats.rootCells);
    // The denser scales require actual 2D splits; scale 40 is resolved by the monotonicity shortcut.
    if (scale < 40.0f) {
      EXPECT_GT(stats.splits, 0);
    }
    auto maximumDisplacement = TextureGrainMaximumDisplacement(params);
    EXPECT_LT(estimated.maxDx - estimated.minDx, 2.0f * maximumDisplacement);
    EXPECT_LT(estimated.maxDy - estimated.minDy, 2.0f * maximumDisplacement);
  }
  {
    SCOPED_TRACE("global fallback above root-cell budget");
    TextureGrainParams params = {};
    Rect drawRect = {};
    buildCase(2.0f, &params, &drawRect);
    TextureGrainDisplacementBounds estimated = {};
    TextureGrainEnvelopeStats stats = {};
    ASSERT_TRUE(
        EstimateTextureGrainDisplacementBounds(params, drawRect, nullptr, &estimated, &stats));
    auto maximumDisplacement = TextureGrainMaximumDisplacement(params);
    EXPECT_GT(stats.rootCells, 256);
    EXPECT_TRUE(stats.globalFallback);
    EXPECT_EQ(stats.evaluatedCells, 0);
    EXPECT_EQ(stats.splits, 0);
    EXPECT_FLOAT_EQ(estimated.minDx, -maximumDisplacement);
    EXPECT_FLOAT_EQ(estimated.maxDx, maximumDisplacement);
    EXPECT_FLOAT_EQ(estimated.minDy, -maximumDisplacement);
    EXPECT_FLOAT_EQ(estimated.maxDy, maximumDisplacement);
  }
}

TGFX_TEST(TextureImageFilterTest, SampledSourceWindowIsTightAndConservative) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  constexpr int sourceSize = 10752;
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setColor(Color::FromRGBA(220, 120, 40));
  canvas->drawRect(Rect::MakeWH(static_cast<float>(sourceSize), static_cast<float>(sourceSize)),
                   paint);
  auto source = Image::MakeFrom(recorder.finishRecordingAsPicture(), sourceSize, sourceSize);
  ASSERT_NE(source, nullptr);

  constexpr float centerX = -12728.3f;
  constexpr float centerY = 5468.2f;
  auto sampling = SamplingOptions(FilterMode::Linear, MipmapMode::None);

  auto runCase = [&](const char* name, const Rect& drawRect, const Matrix& uvMatrix,
                     float drawScale, bool checkTightness) {
    SCOPED_TRACE(name);
    for (bool preserveInputAlpha : {false, true}) {
      SCOPED_TRACE(preserveInputAlpha);
      auto params = MakeTextureGrainParams(4.0f, 4.0f, 4.0f, Point::Make(centerX, centerY), 0,
                                           512.0f, preserveInputAlpha);
      auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
      FPArgs args(context, 0, drawRect, drawScale);
      auto fragment =
          filter->asFragmentProcessor(source, args, sampling, SrcRectConstraint::Fast, &uvMatrix);
      ASSERT_NE(fragment, nullptr);
      auto grain = static_cast<const TextureGrainFragmentProcessor*>(fragment.get());
      ASSERT_EQ(grain->numChildProcessors(), preserveInputAlpha ? 4U : 2U);
      auto displaced = grain->childProcessor(0);
      ASSERT_GT(displaced->numTextureSamplers(), 0U);
      auto texture = displaced->textureAt(0);
      ASSERT_NE(texture, nullptr);
      ASSERT_GT(displaced->numCoordTransforms(), 0U);
      Matrix normalizedToLayer = {};
      ASSERT_TRUE(displaced->coordTransform(0)->getTotalMatrix().invert(&normalizedToLayer));
      const std::array<Point, 4> normalizedCorners = {
          Point::Make(0.0f, 0.0f), Point::Make(1.0f, 0.0f), Point::Make(1.0f, 1.0f),
          Point::Make(0.0f, 1.0f)};
      auto minX = std::numeric_limits<float>::infinity();
      auto minY = std::numeric_limits<float>::infinity();
      auto maxX = -std::numeric_limits<float>::infinity();
      auto maxY = -std::numeric_limits<float>::infinity();
      for (const auto& corner : normalizedCorners) {
        auto layerPoint = normalizedToLayer.mapXY(corner.x, corner.y);
        auto sourcePoint = uvMatrix.mapXY(layerPoint.x, layerPoint.y);
        minX = std::min(minX, sourcePoint.x);
        minY = std::min(minY, sourcePoint.y);
        maxX = std::max(maxX, sourcePoint.x);
        maxY = std::max(maxY, sourcePoint.y);
      }
      auto windowInSource = Rect::MakeLTRB(minX, minY, maxX, maxY);
      auto windowScale = std::min(drawScale, 1.0f);
      EXPECT_NEAR(windowInSource.width() * windowScale, static_cast<float>(texture->width()),
                  0.05f);
      EXPECT_NEAR(windowInSource.height() * windowScale, static_cast<float>(texture->height()),
                  0.05f);
      if (windowScale < 1.0f) {
        auto gridStep = 1.0f / windowScale;
        auto gridX = (windowInSource.left - centerX) / gridStep;
        auto gridY = (windowInSource.top - centerY) / gridStep;
        EXPECT_NEAR(gridX, std::round(gridX), 0.01f);
        EXPECT_NEAR(gridY, std::round(gridY), 0.01f);
      }

      auto radiusSource = params.radius * params.sourcePixelsPerLayerUnit;
      auto sampleMin = Point::Make(std::numeric_limits<float>::infinity(),
                                   std::numeric_limits<float>::infinity());
      auto sampleMax = Point::Make(-std::numeric_limits<float>::infinity(),
                                   -std::numeric_limits<float>::infinity());
      auto step = 1.0f / drawScale;
      auto countX = static_cast<int>(std::ceil(static_cast<double>(drawRect.width()) * drawScale));
      auto countY = static_cast<int>(std::ceil(static_cast<double>(drawRect.height()) * drawScale));
      for (int y = 0; y < countY; ++y) {
        auto localY = drawRect.top + (static_cast<float>(y) + 0.5f) * step;
        for (int x = 0; x < countX; ++x) {
          auto localX = drawRect.left + (static_cast<float>(x) + 0.5f) * step;
          auto sourcePoint = uvMatrix.mapXY(localX, localY);
          auto noise = EvaluateGrainNoise(params, sourcePoint);
          auto sampleX = sourcePoint.x + noise.x * radiusSource;
          auto sampleY = sourcePoint.y + noise.y * radiusSource;
          sampleMin.x = std::min(sampleMin.x, sampleX);
          sampleMax.x = std::max(sampleMax.x, sampleX);
          sampleMin.y = std::min(sampleMin.y, sampleY);
          sampleMax.y = std::max(sampleMax.y, sampleY);
        }
      }
      EXPECT_LE(windowInSource.left, sampleMin.x + 0.05f);
      EXPECT_GE(windowInSource.right, sampleMax.x - 0.05f);
      EXPECT_LE(windowInSource.top, sampleMin.y + 0.05f);
      EXPECT_GE(windowInSource.bottom, sampleMax.y - 0.05f);

      auto drawSourceRect = uvMatrix.mapRect(drawRect);
      if (preserveInputAlpha) {
        EXPECT_LE(windowInSource.left, drawSourceRect.left + 0.05f);
        EXPECT_GE(windowInSource.right, drawSourceRect.right - 0.05f);
        EXPECT_LE(windowInSource.top, drawSourceRect.top + 0.05f);
        EXPECT_GE(windowInSource.bottom, drawSourceRect.bottom - 0.05f);
      }
      if (checkTightness) {
        TextureGrainDisplacementBounds displacement = {};
        ASSERT_TRUE(
            EstimateTextureGrainDisplacementBounds(params, drawRect, &uvMatrix, &displacement));
        auto minDy = preserveInputAlpha ? std::min(displacement.minDy, 0.0f) : displacement.minDy;
        auto maxDy = preserveInputAlpha ? std::max(displacement.maxDy, 0.0f) : displacement.maxDy;
        auto displacementHeight = drawSourceRect.height() + (maxDy - minDy) + 2.0f;
        auto limit = preserveInputAlpha ? 0.9f : 0.75f;
        EXPECT_LT(windowInSource.height(), displacementHeight * limit);
      }
    }
  };

  runCase("axis-aligned", Rect::MakeWH(256.0f, 256.0f), Matrix::MakeTrans(5376.0f, 5120.0f), 1.0f,
          true);
  auto transformed = Matrix::MakeRotate(37.0f);
  transformed.postScale(1.2f, 0.8f);
  transformed.postTranslate(5200.0f, 5000.0f);
  runCase("transformed", Rect::MakeWH(160.0f, 96.0f), transformed, 1.0f, false);
  runCase("downscaled fixed grid", Rect::MakeWH(512.0f, 512.0f),
          Matrix::MakeTrans(4096.0f, 4096.0f), 0.5f, false);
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
  auto sourceWidth = maxTextureSize + 1;
  constexpr int sourceHeight = 64;
  auto source = MakeLargePatternImage(sourceWidth, sourceHeight);
  ASSERT_TRUE(source != nullptr);

  auto verifyInterior = [&](bool preserveInputAlpha) {
    auto params = MakeTextureGrainParams(16.0f, 16.0f, 1.0f,
                                         Point::Make(static_cast<float>(sourceWidth) * 0.5f,
                                                     static_cast<float>(sourceHeight) * 0.5f),
                                         3491, 1.0f, preserveInputAlpha);
    auto filter = std::make_shared<TextureImageFilter>(params);
    Point offset = {};
    auto filtered = source->makeWithFilter(filter, &offset);
    ASSERT_NE(filtered, nullptr);
    constexpr float drawScale = 0.25f;
    auto surfaceWidth =
        std::max(1, static_cast<int>(std::lround(static_cast<float>(sourceWidth) * drawScale)));
    auto surfaceHeight =
        std::max(1, static_cast<int>(std::lround(static_cast<float>(sourceHeight) * drawScale)));
    auto surface = Surface::Make(context, surfaceWidth, surfaceHeight, false, 1, false, 0,
                                 filtered->colorSpace());
    ASSERT_NE(surface, nullptr);
    auto canvas = surface->getCanvas();
    canvas->scale(drawScale, drawScale);
    canvas->drawImage(filtered, offset.x, offset.y);
    auto result = ReadSurface(surface.get());
    ASSERT_EQ(result.width, surfaceWidth);
    ASSERT_EQ(result.height, surfaceHeight);
    // The source is opaque and the interior is farther than the maximum displacement from its
    // edges, so every interior pixel must retain full alpha.
    auto inset =
        static_cast<int>(std::ceil(TextureGrainMaximumDisplacement(params) * drawScale)) + 1;
    ASSERT_GT(result.width, 2 * inset);
    ASSERT_GT(result.height, 2 * inset);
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
    EXPECT_EQ(missingPixels, 0);
  };

  verifyInterior(false);
  verifyInterior(true);
}

TGFX_TEST(TextureImageFilterTest, DisplacementBasisUsesSourcePixelUnits) {
  {
    SCOPED_TRACE("source pixel units");
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_TRUE(context != nullptr);

    auto source = CountingImage::Make(MakeLargePatternImage(320, 240));
    ASSERT_TRUE(source != nullptr);
    auto params =
        MakeTextureGrainParams(16.0f, 16.0f, 8.0f, Point::Make(160.0f, 120.0f), 3491, 1.0f, false);
    auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
    Matrix sourceFromDraw = Matrix::MakeScale(2.0f);
    FPArgs args(context, 0, Rect::MakeWH(160.0f, 120.0f));
    auto fragment = filter->asFragmentProcessor(
        source, args, SamplingOptions(FilterMode::Linear, MipmapMode::None),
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

  SCOPED_TRACE("large translation");
  auto verify = [](int width, int height, float cropLeft, float cropTop) {
    auto surfaceToSource = Matrix::MakeTrans(-79190.0f, -79190.0f);
    auto sourceToTexture =
        Matrix::MakeScale(1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    sourceToTexture.postTranslate((cropLeft - 79190.0f) / static_cast<float>(width),
                                  (cropTop - 79190.0f) / static_cast<float>(height));
    TextureGrainOffsetBasis basis = {};
    ASSERT_TRUE(TextureGrainFragmentProcessor::ComputeOffsetBasis(sourceToTexture, surfaceToSource,
                                                                  &basis));
    // The basis maps one source pixel into normalized texture coordinates. Large crop
    // translations must cancel through the linear terms instead of losing precision first.
    EXPECT_NEAR(basis.x.x, 1.0f / static_cast<float>(width), 1.0e-8f);
    EXPECT_NEAR(basis.x.y, 0.0f, 1.0e-8f);
    EXPECT_NEAR(basis.y.x, 0.0f, 1.0e-8f);
    EXPECT_NEAR(basis.y.y, 1.0f / static_cast<float>(height), 1.0e-8f);
  };

  verify(2408, 2255, 79782.0f, 86007.0f);
  verify(2658, 2431, 80030.0f, 85643.0f);
}

TGFX_TEST(TextureImageFilterTest, SourceMarginMatchesTransparentPadding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int sourceSize = 128;
  constexpr int padding = 16;
  constexpr int paddedSize = sourceSize + padding;
  TestImage source = {sourceSize, sourceSize, {}};
  source.pixels.resize(static_cast<size_t>(source.width) * static_cast<size_t>(source.height) * 4);
  TestImage padded = {paddedSize, paddedSize, {}};
  padded.pixels.resize(static_cast<size_t>(padded.width) * static_cast<size_t>(padded.height) * 4);
  for (int y = 0; y < sourceSize; ++y) {
    for (int x = 0; x < sourceSize; ++x) {
      auto red = (x & 1) ? 235 : 35;
      auto green = (y & 1) ? 180 : 60;
      auto blue = ((x + y) & 1) ? 210 : 45;
      SetPremultipliedPixel(&source, x, y, red, green, blue, 255);
      SetPremultipliedPixel(&padded, x, y, red, green, blue, 255);
    }
  }

  auto render = [&](const TestImage& input, const Point& center, const Rect& crop) {
    auto sourceImage = MakeImage(input);
    auto params = MakeTextureGrainParams(16.0f, 16.0f, 4.0f, center, 3491, 1.0f, false);
    auto filter = std::make_shared<TextureImageFilter>(params);
    Point offset = {};
    auto filtered = sourceImage->makeWithFilter(filter, &offset, &crop);
    EXPECT_TRUE(filtered != nullptr);
    if (filtered == nullptr) {
      return TestImage{};
    }
    EXPECT_EQ(offset, Point::Make(crop.left, crop.top));
    return RenderImageOnGPU(context, filtered, static_cast<int>(crop.width()),
                            static_cast<int>(crop.height()));
  };

  auto compact = render(source, Point::Make(64.0f, 64.0f), Rect::MakeWH(sourceSize, sourceSize));
  auto transparentMargin =
      render(padded, Point::Make(64.0f, 64.0f), Rect::MakeWH(sourceSize, sourceSize));
  ASSERT_FALSE(compact.pixels.empty());
  ASSERT_FALSE(transparentMargin.pixels.empty());
  ASSERT_GT(CountVisiblePixels(compact), 0);
  ASSERT_GT(CountVisiblePixels(transparentMargin), 0);
  auto difference = Compare(compact, transparentMargin);
  EXPECT_EQ(difference.fractionOverFour, 0.0);
  EXPECT_LE(difference.maxDifference, 4);
}

TGFX_TEST(TextureImageFilterTest, TextureSourceWindowKeepsClipAlphaBasis) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int sourceHeight = 64;
  constexpr int holeWidth = 4;
  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;
  auto sourceWidth = textureLimit + 1;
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
  auto result = RenderImageScaled(context, filtered, drawScale, offset);
  auto bare = RenderImageScaled(context, source, drawScale);
  ASSERT_FALSE(result.pixels.empty());
  ASSERT_FALSE(bare.pixels.empty());
  EXPECT_LE(MaxAlphaDifference(result, bare), 2);

  auto outputHeight = result.height;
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

TGFX_TEST(TextureImageFilterTest, PlanarYUVRendersThroughClampedCopy) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int width = 64;
  constexpr int height = 32;
  std::vector<uint8_t> yPlane(static_cast<size_t>(width) * height);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      yPlane[static_cast<size_t>(y) * width + static_cast<size_t>(x)] =
          ((x / 4 + y / 4) & 1) ? 40 : 220;
    }
  }
  std::vector<uint8_t> uPlane(static_cast<size_t>(width) * height / 4, 128);
  std::vector<uint8_t> vPlane(static_cast<size_t>(width) * height / 4, 128);
  const void* addresses[3] = {yPlane.data(), uPlane.data(), vPlane.data()};
  const size_t rowBytes[3] = {width, width / 2, width / 2};
  auto yuvData = YUVData::MakeFrom(width, height, addresses, rowBytes, YUVData::I420_PLANE_COUNT);
  ASSERT_TRUE(yuvData != nullptr);
  auto source = Image::MakeI420(std::move(yuvData));
  ASSERT_TRUE(source != nullptr);
  auto original = RenderImageOnGPU(context, source, width, height);
  EXPECT_EQ(CountVisiblePixels(original), width * height);
  auto center = PixelAt(original, width / 2, height / 2);
  EXPECT_EQ(center[3], 255);
  EXPECT_GT(center[0], 0);

  auto params =
      MakeTextureGrainParams(8.0f, 8.0f, 6.0f, Point::Make(32.0f, 16.0f), 3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  auto bounds =
      filter->filterBounds(Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)));
  TestImage blank = {static_cast<int>(bounds.width()), static_cast<int>(bounds.height()), {}};
  blank.pixels.resize(static_cast<size_t>(blank.width) * static_cast<size_t>(blank.height) * 4);
  auto result = RenderOnGPU(context, source, blank, filter, bounds);

  EXPECT_EQ(CountVisiblePixels(result), width * height);
  auto difference = Compare(result, original);
  EXPECT_GT(difference.meanDifference, 1.0) << "max=" << difference.maxDifference;
  EXPECT_GT(difference.maxDifference, 20);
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

TGFX_TEST(TextureImageFilterTest, ScaledCropUsesCurrentDrawScale) {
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

  auto rendered = RenderImageScaled(context, filtered, drawScale);
  ASSERT_FALSE(rendered.pixels.empty());

  EXPECT_GT(source->asFragmentProcessorCount(), 0);
  EXPECT_NEAR(source->lastDrawScale(), drawScale, 0.0001f);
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
    auto side = context->gpu()->limits()->maxTextureDimension2D + 128;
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

TGFX_TEST(TextureImageFilterTest, ChainedFilterSourceDoesNotMaterializeFullBounds) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeImage(MakeOpaqueRectangle());
  ASSERT_TRUE(source != nullptr);
  auto countingFilter = std::make_shared<CountingImageFilter>();
  auto filteredSource = FilterImage::MakeFrom(source, countingFilter);
  ASSERT_TRUE(filteredSource != nullptr);

  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 4.0f, Point::Make(32.0f, 32.0f), 3491, 1.0f, false);
  auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
  // A small draw window must not force a full-bounds materialization of the upstream filter.
  FPArgs args(context, 0, Rect::MakeXYWH(0.0f, 0.0f, 64.0f, 64.0f), 0.5f);
  auto fragment = filter->asFragmentProcessor(filteredSource, args, SamplingOptions(),
                                              SrcRectConstraint::Fast, nullptr);
  ASSERT_NE(fragment, nullptr);
  // The upstream filter can be evaluated directly into the window without locking; if it does
  // materialize, it must stay within the requested window rather than the full source bounds.
  if (countingFilter->lockCount > 0) {
    EXPECT_LE(countingFilter->lastLockBounds.width(), 128.0f)
        << "materialized bounds: " << countingFilter->lastLockBounds.width() << "x"
        << countingFilter->lastLockBounds.height();
    EXPECT_LE(countingFilter->lastLockBounds.height(), 128.0f);
  }
}

TGFX_TEST(TextureImageFilterTest, FixedGridSlowPathKeepsMipmapSampling) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto base = MakeImage(MakeOpaqueRectangle());
  ASSERT_TRUE(base != nullptr);
  auto mipmapped = base->makeMipmapped(true);
  ASSERT_TRUE(mipmapped != nullptr);
  ASSERT_TRUE(mipmapped->hasMipmaps());
  auto source = FilterImage::MakeFrom(mipmapped, ImageFilter::ColorFilter(ColorFilter::Luma()));
  ASSERT_TRUE(source != nullptr);
  ASSERT_TRUE(source->hasMipmaps());

  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 4.0f, Point::Make(120.0f, 80.0f), 3491, 1.0f, false);
  auto filter = std::make_shared<TextureImageFilterTestPeer>(params);
  FPArgs args(context, 0, Rect::MakeWH(240.0f, 160.0f), 0.5f);
  auto fragment = filter->asFragmentProcessor(
      source, args, SamplingOptions(FilterMode::Linear, MipmapMode::Linear),
      SrcRectConstraint::Fast, nullptr);
  ASSERT_NE(fragment, nullptr);
  auto grain = static_cast<const TextureGrainFragmentProcessor*>(fragment.get());
  ASSERT_EQ(grain->numChildProcessors(), 2U);
  auto displaced = grain->childProcessor(0);
  ASSERT_GT(displaced->numTextureSamplers(), 0U);
  auto displacedTexture = displaced->textureAt(0);
  ASSERT_NE(displacedTexture, nullptr);
  EXPECT_GT(displacedTexture->mipLevelCount(), 1);
  // Finish the upload and mipmap work before returning this context to the shared pool.
  fragment.reset();
  context->flushAndSubmit(true);
}

TGFX_TEST(TextureImageFilterTest, FixedGridSlowPathKeepsNearestSampling) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int size = 64;
  TestImage checker = {size, size, {}};
  checker.pixels.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      auto value = ((x + y) & 1) != 0 ? 255 : 0;
      SetPremultipliedPixel(&checker, x, y, value, value, value, 255);
    }
  }
  auto nearest = SamplingOptions(FilterMode::Nearest, MipmapMode::None);
  auto textureSource = MakeTextureSnapshot(context, checker, nearest);
  ASSERT_TRUE(textureSource != nullptr);
  ASSERT_TRUE(textureSource->isTextureBacked());
  auto slowSource = CountingImage::Make(textureSource);
  ASSERT_TRUE(slowSource != nullptr);
  ASSERT_FALSE(slowSource->isTextureBacked());

  auto countMidGray = [](const TestImage& image) {
    int count = 0;
    for (size_t offset = 0; offset < image.pixels.size(); offset += 4) {
      if (image.pixels[offset + 3] < 128) {
        continue;
      }
      auto red = image.pixels[offset];
      auto green = image.pixels[offset + 1];
      auto blue = image.pixels[offset + 2];
      if (red > 32 && red < 223 && green > 32 && green < 223 && blue > 32 && blue < 223) {
        count++;
      }
    }
    return count;
  };
  // The full-resolution texture is the control; the filtered path must not add Linear prefiltering
  // when the caller explicitly requested Nearest.
  auto halfOriginal = RenderImageScaled(context, textureSource, 0.5f, Point::Zero(), nearest);
  ASSERT_FALSE(halfOriginal.pixels.empty());
  EXPECT_GT(CountVisiblePixels(halfOriginal), 0);
  EXPECT_EQ(countMidGray(halfOriginal), 0);
  auto filter = std::make_shared<TextureImageFilter>(
      MakeTextureGrainParams(16.0f, 16.0f, 0.001f, Point::Make(32.0f, 32.0f), 3491, 1.0f, true));
  auto slowFiltered = slowSource->makeWithFilter(filter);
  ASSERT_TRUE(slowFiltered != nullptr);
  auto halfFiltered = RenderImageScaled(context, slowFiltered, 0.5f, Point::Zero(), nearest);
  ASSERT_FALSE(halfFiltered.pixels.empty());
  EXPECT_GT(CountVisiblePixels(halfFiltered), 0);
  EXPECT_EQ(countMidGray(halfFiltered), 0);
}

TGFX_TEST(TextureImageFilterTest, LargePictureSourceUsesBoundedWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;

  auto source = MakeThinPictureImage(textureLimit + 1, 4);
  ASSERT_TRUE(source != nullptr);
  ASSERT_EQ(Types::Get(source.get()), Types::ImageType::Picture);
  auto params =
      MakeTextureGrainParams(16.0f, 16.0f, 1.0f, Point::Make(32.0f, 2.0f), 3491, 1.0f, true);
  auto filter = std::make_shared<TextureImageFilter>(params);
  Point offset = {};
  Rect crop = Rect::MakeXYWH(0.0f, 0.0f, 64.0f, 4.0f);
  auto filtered = source->makeWithFilter(filter, &offset, &crop);
  ASSERT_NE(filtered, nullptr);
  auto result = RenderImageOnGPU(context, filtered, 64, 4);
  EXPECT_GT(CountVisiblePixels(result), 0);
}

TGFX_TEST(TextureImageFilterTest, FixedGridDownscaleMatchesTextureBackedPath) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int size = 64;
  TestImage pattern = {size, size, {}};
  pattern.pixels.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      auto value = ((x / 2) & 1) != 0 ? 240 : 20;
      SetPremultipliedPixel(&pattern, x, y, value, value, value, 255);
    }
  }
  auto nearest = SamplingOptions(FilterMode::Nearest, MipmapMode::None);
  auto textureSource = MakeTextureSnapshot(context, pattern, nearest);
  ASSERT_TRUE(textureSource != nullptr);
  ASSERT_TRUE(textureSource->isTextureBacked());
  auto slowSource = CountingImage::Make(textureSource);
  ASSERT_TRUE(slowSource != nullptr);
  ASSERT_FALSE(slowSource->isTextureBacked());

  auto filter = std::make_shared<TextureImageFilter>(
      MakeTextureGrainParams(16.0f, 16.0f, 0.001f, Point::Make(32.0f, 32.0f), 3491, 1.0f, true));
  auto slowFiltered = slowSource->makeWithFilter(filter);
  auto fastFiltered = textureSource->makeWithFilter(filter);
  ASSERT_TRUE(slowFiltered != nullptr);
  ASSERT_TRUE(fastFiltered != nullptr);

  auto linear = SamplingOptions(FilterMode::Linear, MipmapMode::None);
  // Both sources use the same full-resolution texture; only the fixed-grid path differs.
  auto originalSlow = RenderImageScaled(context, slowSource, 0.5f, Point::Zero(), linear);
  auto originalTexture = RenderImageScaled(context, textureSource, 0.5f, Point::Zero(), linear);
  ASSERT_FALSE(originalSlow.pixels.empty());
  ASSERT_FALSE(originalTexture.pixels.empty());
  ASSERT_LE(Compare(originalSlow, originalTexture).meanDifference, 1.0);

  auto slowOutput = RenderImageScaled(context, slowFiltered, 0.5f, Point::Zero(), linear);
  auto textureOutput = RenderImageScaled(context, fastFiltered, 0.5f, Point::Zero(), linear);
  ASSERT_FALSE(slowOutput.pixels.empty());
  ASSERT_FALSE(textureOutput.pixels.empty());
  auto metrics = Compare(slowOutput, textureOutput);
  EXPECT_LE(metrics.meanDifference, 2.0) << "max=" << metrics.maxDifference;
  EXPECT_LE(metrics.maxDifference, 8);
}

TGFX_TEST(TextureImageFilterTest, PictureAndFixedGridSourcesKeepSameWindowMargin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int size = 64;
  auto contentSurface = Surface::Make(context, size, size);
  ASSERT_TRUE(contentSurface != nullptr);
  contentSurface->getCanvas()->clear(Color::FromRGBA(220, 40, 40));
  auto textureSource = contentSurface->makeImageSnapshot();
  ASSERT_TRUE(textureSource != nullptr);
  ASSERT_TRUE(textureSource->isTextureBacked());
  auto fixedGridSource = CountingImage::Make(textureSource);
  ASSERT_TRUE(fixedGridSource != nullptr);
  ASSERT_FALSE(fixedGridSource->isTextureBacked());

  PictureRecorder recorder;
  auto* pictureCanvas = recorder.beginRecording();
  Paint paint = {};
  paint.setColor(Color::FromRGBA(220, 40, 40));
  auto contentRect = Rect::MakeWH(size, size);
  pictureCanvas->drawRect(contentRect, paint);
  auto pictureSource = Image::MakeFrom(recorder.finishRecordingAsPicture(), size, size);
  ASSERT_TRUE(pictureSource != nullptr);
  ASSERT_EQ(Types::Get(pictureSource.get()), Types::ImageType::Picture);

  auto filter = std::make_shared<TextureImageFilter>(
      MakeTextureGrainParams(8.0f, 8.0f, 8.0f, Point::Make(12.0f, 12.0f), 3491, 1.0f, false));
  auto linear = SamplingOptions(FilterMode::Linear, MipmapMode::None);
  auto unfilteredPicture = RenderImageScaled(context, pictureSource, 0.375f, Point::Zero(), linear);
  auto unfilteredRaster =
      RenderImageScaled(context, fixedGridSource, 0.375f, Point::Zero(), linear);
  ASSERT_FALSE(unfilteredPicture.pixels.empty());
  ASSERT_FALSE(unfilteredRaster.pixels.empty());
  ASSERT_LE(Compare(unfilteredPicture, unfilteredRaster).maxDifference, 2);

  // PictureImage clears and clips outside the real source; the fixed-grid copy must preserve the
  // same transparent margin.
  auto pictureOutput = RenderImageScaled(context, pictureSource->makeWithFilter(filter), 0.375f,
                                         Point::Zero(), linear);
  auto rasterOutput = RenderImageScaled(context, fixedGridSource->makeWithFilter(filter), 0.375f,
                                        Point::Zero(), linear);
  ASSERT_FALSE(pictureOutput.pixels.empty());
  ASSERT_FALSE(rasterOutput.pixels.empty());
  auto metrics = Compare(pictureOutput, rasterOutput);
  EXPECT_LE(metrics.maxDifference, 4) << "mean=" << metrics.meanDifference;
}

TGFX_TEST(TextureImageFilterTest, ClipOnKeepsContentWhenDisplacementLeavesSource) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto source = MakeImage(MakeOpaqueRectangle());
  ASSERT_TRUE(source != nullptr);
  auto params =
      MakeTextureGrainParams(64.0f, 64.0f, 100.0f, Point::Make(16.0f, 16.0f), 0, 1.0f, true);
  Rect drawRect = Rect::MakeXYWH(0.0f, 0.0f, 2.0f, 2.0f);
  TextureGrainDisplacementBounds bounds = {};
  ASSERT_TRUE(EstimateTextureGrainDisplacementBounds(params, drawRect, nullptr, &bounds));
  constexpr float margin = 1.0f;
  auto overlapsX = drawRect.right + bounds.maxDx + margin >= 0.0f &&
                   drawRect.left + bounds.minDx - margin <= static_cast<float>(source->width());
  auto overlapsY = drawRect.bottom + bounds.maxDy + margin >= 0.0f &&
                   drawRect.top + bounds.minDy - margin <= static_cast<float>(source->height());
  EXPECT_FALSE(overlapsX && overlapsY) << "dx=[" << bounds.minDx << "," << bounds.maxDx << "] dy=["
                                       << bounds.minDy << "," << bounds.maxDy << "]";

  // The draw is inside the source, but the displaced range is disjoint from it. Clip-on includes
  // the undisplaced endpoint, so the visible source must still be sampled.
  auto filter = std::make_shared<TextureImageFilter>(params);
  Point offset = {};
  auto filtered = source->makeWithFilter(filter, &offset, &drawRect);
  ASSERT_NE(filtered, nullptr);
  auto result = RenderImageOnGPU(context, filtered, filtered->width(), filtered->height());
  EXPECT_GT(CountVisiblePixels(result), 0);
}

}  // namespace tgfx
