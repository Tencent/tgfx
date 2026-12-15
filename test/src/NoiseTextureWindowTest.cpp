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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include "core/filters/NoiseCompositeImageFilter.h"
#include "core/images/FilterImage.h"
#include "core/images/NoiseFilterImage.h"
#include "core/utils/Types.h"
#include "gpu/DrawingManager.h"
#include "gpu/FilterEvaluationContext.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/NoiseCompositeFragmentProcessor.h"
#include "gpu/processors/NoiseOverlayFragmentProcessor.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gtest/gtest.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/PictureRecorder.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/filters/BlurFilter.h"
#include "tgfx/layers/filters/LayerFilter.h"
#include "tgfx/layers/filters/NoiseFilter.h"
#include "tgfx/layers/filters/TextureFilter.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {

struct TestImage {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels = {};
};

struct FilteredImage {
  std::shared_ptr<Image> image = nullptr;
  Point offset = {};
};

FilteredImage ApplyFilters(std::shared_ptr<Image> image, float scale, const Rect& contentBounds,
                           const std::vector<std::shared_ptr<LayerFilter>>& filters) {
  Point totalOffset = {};
  auto currentBounds = contentBounds;
  for (const auto& filter : filters) {
    Point filterOffset = {};
    image = filter->filterImage(std::move(image), scale, currentBounds, &filterOffset);
    if (image == nullptr) {
      return {};
    }
    totalOffset.offset(filterOffset.x, filterOffset.y);
    currentBounds.offset(-filterOffset.x, -filterOffset.y);
  }
  return {std::move(image), totalOffset};
}

std::shared_ptr<Image> MakePatternImage(int width, int height) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setAntiAlias(false);
  paint.setColor(Color::FromRGBA(232, 142, 48));
  canvas->drawRect(Rect::MakeXYWH(24.0f, 18.0f, static_cast<float>(width) - 48.0f,
                                  static_cast<float>(height) - 36.0f),
                   paint);
  paint.setColor(Color::FromRGBA(42, 118, 224));
  canvas->drawRect(
      Rect::MakeXYWH(static_cast<float>(width) * 0.55f, 34.0f, static_cast<float>(width) * 0.25f,
                     static_cast<float>(height) * 0.48f),
      paint);
  paint.setBlendMode(BlendMode::Clear);
  canvas->drawRect(Rect::MakeXYWH(static_cast<float>(width) * 0.38f,
                                  static_cast<float>(height) * 0.4f, 36.0f, 28.0f),
                   paint);
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
}

std::shared_ptr<Image> MakeSolidPictureImage(int width, int height) {
  PictureRecorder recorder;
  auto* canvas = recorder.beginRecording();
  Paint paint = {};
  paint.setColor(Color::FromRGBA(220, 64, 48));
  canvas->drawRect(Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)), paint);
  return Image::MakeFrom(recorder.finishRecordingAsPicture(), width, height);
}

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
    return Type::Buffer;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs&) const override {
    return nullptr;
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override {
    ++count;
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
};

class CountingEmitFragmentProcessor : public FragmentProcessor {
 public:
  static PlacementPtr<CountingEmitFragmentProcessor> Make(BlockAllocator* allocator, int* count) {
    return allocator->make<CountingEmitFragmentProcessor>(count);
  }

  std::string name() const override {
    return "CountingEmitFragmentProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  explicit CountingEmitFragmentProcessor(int* count)
      : FragmentProcessor(ClassID()), count(count) {
  }

  void emitCode(EmitArgs& args) const override {
    ++(*count);
    args.fragBuilder->codeAppendf("%s = vec4(0.5);", args.outputColor.c_str());
  }

 private:
  int* count = nullptr;
};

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
    result.pixels.clear();
  }
  return result;
}

TestImage RenderFragment(Context* context, const std::shared_ptr<Image>& image,
                         const Matrix& uvMatrix, int width, int height,
                         FilterEvaluationContext* filterContext,
                         SrcRectConstraint constraint = SrcRectConstraint::Fast) {
  auto target = RenderTargetProxy::Make(context, width, height, false, 1, false,
                                        ImageOrigin::TopLeft, BackingFit::Exact);
  if (target == nullptr) {
    return {};
  }
  FPArgs args = {context, 0, Rect::MakeWH(static_cast<float>(width), static_cast<float>(height)),
                 1.0f};
  args.filterContext = filterContext;
  auto fragment =
      FragmentProcessor::Make(image, args, SamplingOptions(FilterMode::Linear, MipmapMode::None),
                              constraint, &uvMatrix);
  if (fragment == nullptr) {
    return {};
  }
  if (!context->drawingManager()->fillRTWithFP(target, std::move(fragment), 0) ||
      !context->flushAndSubmit(true)) {
    return {};
  }
  auto backing = target->getRenderTarget();
  if (backing == nullptr) {
    return {};
  }
  auto surface =
      Surface::MakeFrom(context, backing->getBackendRenderTarget(), ImageOrigin::TopLeft);
  return ReadSurface(surface.get());
}

TestImage RenderProcessor(Context* context, PlacementPtr<FragmentProcessor> processor, int width,
                          int height) {
  if (context == nullptr || processor == nullptr) {
    return {};
  }
  auto target = RenderTargetProxy::Make(context, width, height, false, 1, false,
                                        ImageOrigin::TopLeft, BackingFit::Exact);
  if (target == nullptr) {
    return {};
  }
  if (!context->drawingManager()->fillRTWithFP(target, std::move(processor), 0) ||
      !context->flushAndSubmit(true)) {
    return {};
  }
  auto backing = target->getRenderTarget();
  if (backing == nullptr) {
    return {};
  }
  auto surface =
      Surface::MakeFrom(context, backing->getBackendRenderTarget(), ImageOrigin::TopLeft);
  return ReadSurface(surface.get());
}

TestImage RenderCanvasRegion(Context* context, const std::shared_ptr<Image>& image, float left,
                             float top, int width, int height) {
  auto surface = Surface::Make(context, width, height, false, 1, false, 0, image->colorSpace());
  if (surface == nullptr) {
    return {};
  }
  auto canvas = surface->getCanvas();
  canvas->translate(-left, -top);
  canvas->drawImage(image, 0.0f, 0.0f, SamplingOptions(FilterMode::Linear, MipmapMode::None));
  return ReadSurface(surface.get());
}

std::shared_ptr<NoiseCompositeImageFilter> GetNoiseCompositeFilter(
    const std::shared_ptr<Image>& image) {
  if (image == nullptr || Types::Get(image.get()) != Types::ImageType::Rasterized) {
    return nullptr;
  }
  std::shared_ptr<FilterImage> innerFilter = nullptr;
  TGFX_PRIVATE_ACCESS({
    innerFilter = static_cast<NoiseFilterImage*>(image.get())->filterImage;
  })
  if (innerFilter == nullptr || innerFilter->filter == nullptr) {
    return nullptr;
  }
  return std::static_pointer_cast<NoiseCompositeImageFilter>(innerFilter->filter);
}

int CountVisiblePixels(const TestImage& image) {
  int count = 0;
  for (size_t offset = 3; offset < image.pixels.size(); offset += 4) {
    count += image.pixels[offset] != 0;
  }
  return count;
}

int MaxDifference(const TestImage& first, const TestImage& second) {
  if (first.width != second.width || first.height != second.height ||
      first.pixels.size() != second.pixels.size() || first.pixels.empty()) {
    return 255;
  }
  int maximum = 0;
  for (size_t index = 0; index < first.pixels.size(); ++index) {
    maximum = std::max(maximum, std::abs(static_cast<int>(first.pixels[index]) -
                                         static_cast<int>(second.pixels[index])));
  }
  return maximum;
}

long CountPixelsOverFour(const TestImage& first, const TestImage& second) {
  if (first.width != second.width || first.height != second.height ||
      first.pixels.size() != second.pixels.size() || first.pixels.empty()) {
    return static_cast<long>(first.width) * first.height;
  }
  long count = 0;
  auto pixelCount = first.pixels.size() / 4;
  for (size_t pixel = 0; pixel < pixelCount; ++pixel) {
    int maximum = 0;
    for (size_t channel = 0; channel < 4; ++channel) {
      auto offset = pixel * 4 + channel;
      maximum = std::max(maximum, std::abs(static_cast<int>(first.pixels[offset]) -
                                           static_cast<int>(second.pixels[offset])));
    }
    count += maximum > 4;
  }
  return count;
}

}  // namespace

TGFX_TEST(NoiseTextureWindowTest, ChainedNoiseUsesLinearBoundedWindows) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int imageWidth = 768;
  constexpr int imageHeight = 512;
  auto source = MakePatternImage(imageWidth, imageHeight);
  ASSERT_NE(source, nullptr);
  ASSERT_EQ(Types::Get(source.get()), Types::ImageType::Picture);

  for (int layerCount : {1, 2, 5, 10}) {
    SCOPED_TRACE(layerCount);
    std::shared_ptr<Image> image = source;
    auto contentBounds =
        Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight));
    for (int layer = 0; layer < layerCount; ++layer) {
      Point offset = {};
      auto noiseFilter =
          NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(236, 178, 72, 210), 42.0f);
      image = noiseFilter->filterImage(std::move(image), 1.0f, contentBounds, &offset);
      ASSERT_NE(image, nullptr);
      contentBounds.offset(-offset.x, -offset.y);
    }

    FilterEvaluationContext evaluation = {};
    FPArgs args = {context, 0, Rect::MakeXYWH(320.0f, 220.0f, 96.0f, 64.0f), 1.0f};
    args.filterContext = &evaluation;
    auto fragment =
        FragmentProcessor::Make(image, args, SamplingOptions(FilterMode::Linear, MipmapMode::None));
    ASSERT_NE(fragment, nullptr);
    EXPECT_FALSE(evaluation.hasError());
    EXPECT_EQ(evaluation.materializationCount(), layerCount + 1);

    int pictureWindows = 0;
    for (int index = 0; index < evaluation.materializationCount(); ++index) {
      const auto& key = evaluation.materializationKey(index);
      EXPECT_LE(key.width, 98 + 2 * layerCount);
      EXPECT_LE(key.height, 66 + 2 * layerCount);
      EXPECT_LT(key.width, imageWidth / 2);
      EXPECT_LT(key.height, imageHeight / 2);
      pictureWindows += key.producer == source.get();
    }
    EXPECT_EQ(pictureWindows, 1);
  }
}

TGFX_TEST(NoiseTextureWindowTest, NoiseTexturePairsMatchFullSourceEvaluation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int imageWidth = 512;
  constexpr int imageHeight = 384;
  auto source = MakePatternImage(imageWidth, imageHeight);
  ASSERT_NE(source, nullptr);
  auto sourceBounds = Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight));
  auto uvMatrix = Matrix::MakeTrans(96.25f, 72.5f);
  constexpr int outputWidth = 96;
  constexpr int outputHeight = 72;
  auto bare = RenderFragment(context, source, uvMatrix, outputWidth, outputHeight, nullptr);
  ASSERT_GT(CountVisiblePixels(bare), 0);

  for (bool noiseFirst : {true, false}) {
    for (bool preserveInputAlpha : {false, true}) {
      SCOPED_TRACE(noiseFirst ? "noise then texture" : "texture then noise");
      SCOPED_TRACE(preserveInputAlpha);
      auto noiseFilter =
          NoiseFilter::MakeMono(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220), 42.0f);
      auto textureFilter = TextureFilter::Make(24.0f, 24.0f, 8.0f, 3491, preserveInputAlpha);
      std::vector<std::shared_ptr<LayerFilter>> filters = {};
      if (noiseFirst) {
        filters.push_back(noiseFilter);
        filters.push_back(textureFilter);
      } else {
        filters.push_back(textureFilter);
        filters.push_back(noiseFilter);
      }
      auto filtered = ApplyFilters(source, 1.0f, sourceBounds, filters);
      ASSERT_NE(filtered.image, nullptr);

      FilterEvaluationContext evaluation = {};
      auto windowed =
          RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight, &evaluation);
      ASSERT_GT(CountVisiblePixels(windowed), 0);
      EXPECT_FALSE(evaluation.hasError());
      EXPECT_GT(evaluation.materializationCount(), 0);
      auto full =
          RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight, nullptr);
      ASSERT_GT(CountVisiblePixels(full), 0);
      EXPECT_LE(MaxDifference(windowed, full), 2);
      auto canvasOutput =
          RenderCanvasRegion(context, filtered.image, 96.25f, 72.5f, outputWidth, outputHeight);
      EXPECT_LE(MaxDifference(canvasOutput, full), 2);
      EXPECT_GT(CountPixelsOverFour(windowed, bare), 64);
    }
  }
}

TGFX_TEST(NoiseTextureWindowTest, NoiseTextureReusesRasterizedWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int imageWidth = 512;
  constexpr int imageHeight = 384;
  auto source = MakePatternImage(imageWidth, imageHeight);
  ASSERT_NE(source, nullptr);
  auto sourceBounds = Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight));
  // Include the transparent hole in the pattern so clip-on alpha cannot pass by sampling a solid
  // region.
  auto uvMatrix = Matrix::MakeTrans(176.25f, 128.5f);
  constexpr int outputWidth = 96;
  constexpr int outputHeight = 72;

  auto noiseFilter =
      NoiseFilter::MakeMono(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220), 42.0f);

  for (bool preserveInputAlpha : {false, true}) {
    SCOPED_TRACE(preserveInputAlpha);
    auto textureFilter = TextureFilter::Make(24.0f, 24.0f, 8.0f, 3491, preserveInputAlpha);
    auto filtered = ApplyFilters(source, 1.0f, sourceBounds, {noiseFilter, textureFilter});
    ASSERT_NE(filtered.image, nullptr);

    FilterEvaluationContext evaluation = {};
    auto windowed = RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight,
                                   &evaluation);
    ASSERT_GT(CountVisiblePixels(windowed), 0);
    EXPECT_FALSE(evaluation.hasError());
    if (preserveInputAlpha) {
      EXPECT_LT(CountVisiblePixels(windowed), outputWidth * outputHeight);
    }
    // The Picture and Noise windows are the only intermediate rasterizations required when the
    // Texture filter consumes the Noise window directly.
    EXPECT_EQ(evaluation.materializationCount(), 2);
    if (evaluation.materializationCount() == 2) {
      const auto& first = evaluation.materializationKey(0);
      const auto& second = evaluation.materializationKey(1);
      EXPECT_EQ(first.sourceRect, second.sourceRect);
      EXPECT_EQ(first.width, second.width);
      EXPECT_EQ(first.height, second.height);
    }

    // Without a FilterEvaluationContext, TextureImageFilter keeps the full/fixed-grid reference
    // path instead of reusing the upstream window.
    auto full = RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight, nullptr);
    ASSERT_GT(CountVisiblePixels(full), 0);
    EXPECT_LE(MaxDifference(windowed, full), 2);

    auto repeated = RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight,
                                   &evaluation);
    ASSERT_GT(CountVisiblePixels(repeated), 0);
    EXPECT_FALSE(evaluation.hasError());
    EXPECT_EQ(evaluation.materializationCount(), 2);
    EXPECT_LE(MaxDifference(windowed, repeated), 0);
  }

  {
    SCOPED_TRACE("Strict constraint");
    auto textureFilter = TextureFilter::Make(24.0f, 24.0f, 8.0f, 3491, true);
    auto filtered = ApplyFilters(source, 1.0f, sourceBounds, {noiseFilter, textureFilter});
    ASSERT_NE(filtered.image, nullptr);

    FilterEvaluationContext evaluation = {};
    auto windowed = RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight,
                                   &evaluation, SrcRectConstraint::Strict);
    ASSERT_GT(CountVisiblePixels(windowed), 0);
    EXPECT_FALSE(evaluation.hasError());
    auto full = RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight,
                               nullptr, SrcRectConstraint::Strict);
    ASSERT_GT(CountVisiblePixels(full), 0);
    EXPECT_LE(MaxDifference(windowed, full), 2);
  }

  {
    SCOPED_TRACE("full image window");
    auto smallSource = MakeSolidPictureImage(64, 48);
    ASSERT_NE(smallSource, nullptr);
    auto smallBounds = Rect::MakeWH(64.0f, 48.0f);
    auto textureFilter = TextureFilter::Make(24.0f, 24.0f, 8.0f, 3491, true);
    auto filtered =
        ApplyFilters(smallSource, 1.0f, smallBounds, {noiseFilter, textureFilter});
    ASSERT_NE(filtered.image, nullptr);

    FilterEvaluationContext evaluation = {};
    auto uvMatrix = Matrix::I();
    auto windowed =
        RenderFragment(context, filtered.image, uvMatrix, 64, 48, &evaluation);
    ASSERT_GT(CountVisiblePixels(windowed), 0);
    EXPECT_FALSE(evaluation.hasError());
    auto full = RenderFragment(context, filtered.image, uvMatrix, 64, 48, nullptr);
    ASSERT_GT(CountVisiblePixels(full), 0);
    EXPECT_LE(MaxDifference(windowed, full), 2);
  }
}

TGFX_TEST(NoiseTextureWindowTest, NoiseTextureWindowMatchesFullWithBlurUpstream) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  constexpr int imageWidth = 512;
  constexpr int imageHeight = 384;
  auto source = MakePatternImage(imageWidth, imageHeight);
  ASSERT_NE(source, nullptr);
  auto sourceBounds = Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight));
  auto uvMatrix = Matrix::MakeTrans(176.25f, 128.5f);
  constexpr int outputWidth = 96;
  constexpr int outputHeight = 72;

  auto blurFilter = BlurFilter::Make(9.0f, 7.0f, TileMode::Decal);
  auto noiseFilter =
      NoiseFilter::MakeMono(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220), 42.0f);
  for (bool preserveInputAlpha : {false, true}) {
    SCOPED_TRACE(preserveInputAlpha);
    auto textureFilter = TextureFilter::Make(24.0f, 24.0f, 8.0f, 3491, preserveInputAlpha);
    auto filtered = ApplyFilters(source, 1.0f, sourceBounds,
                                 {blurFilter, noiseFilter, textureFilter});
    ASSERT_NE(filtered.image, nullptr);

    FilterEvaluationContext evaluation = {};
    auto windowed = RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight,
                                   &evaluation);
    ASSERT_GT(CountVisiblePixels(windowed), 0);
    EXPECT_FALSE(evaluation.hasError());
    auto full =
        RenderFragment(context, filtered.image, uvMatrix, outputWidth, outputHeight, nullptr);
    ASSERT_GT(CountVisiblePixels(full), 0);
    EXPECT_LE(MaxDifference(windowed, full), 4);
  }
}

TGFX_TEST(NoiseTextureWindowTest, NoiseFragmentProcessorsEmitChildrenOnce) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  NoiseOverlayParams params = {};
  params.darkLowerThreshold = 0.25f;
  params.darkUpperThreshold = 0.75f;
  int overlayNoiseEmits = 0;
  auto overlayNoise = CountingEmitFragmentProcessor::Make(context->drawingAllocator(),
                                                          &overlayNoiseEmits);
  auto overlay = NoiseOverlayFragmentProcessor::Make(
      context->drawingAllocator(), std::move(overlayNoise), params,
      PMColor(0.5f, 0.25f, 0.25f, 0.5f), PMColor(0.2f, 0.2f, 0.4f, 0.4f));
  ASSERT_NE(overlay, nullptr);
  ASSERT_EQ(RenderProcessor(context, std::move(overlay), 1, 1).width, 1);
  EXPECT_EQ(overlayNoiseEmits, 1);

  int sourceEmits = 0;
  int compositeNoiseEmits = 0;
  auto source = CountingEmitFragmentProcessor::Make(context->drawingAllocator(), &sourceEmits);
  auto noise = CountingEmitFragmentProcessor::Make(context->drawingAllocator(),
                                                   &compositeNoiseEmits);
  auto composite = NoiseCompositeFragmentProcessor::Make(
      context->drawingAllocator(), std::move(source), std::move(noise), BlendMode::SrcOver);
  ASSERT_NE(composite, nullptr);
  ASSERT_EQ(RenderProcessor(context, std::move(composite), 1, 1).width, 1);
  EXPECT_EQ(sourceEmits, 1);
  EXPECT_EQ(compositeNoiseEmits, 1);
}

TGFX_TEST_PRIVATE(NoiseTextureWindowTest, NoiseFilterProductionGraphUsesSinglePerlin) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  constexpr int imageWidth = 256;
  constexpr int imageHeight = 192;
  auto picture = MakePatternImage(imageWidth, imageHeight);
  ASSERT_NE(picture, nullptr);
  auto bounds = Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight));
  std::vector<std::shared_ptr<NoiseFilter>> filters = {
      NoiseFilter::MakeMono(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220), 42.0f),
      NoiseFilter::MakeDuo(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220),
                           Color::FromRGBA(42, 118, 224, 180), 42.0f),
      NoiseFilter::MakeMulti(12.0f, 0.5f, 0.5f, 42.0f, BlendMode::Overlay)};
  for (size_t index = 0; index < filters.size(); ++index) {
    SCOPED_TRACE(index);
    auto source = CountingImage::Make(picture);
    ASSERT_NE(source, nullptr);
    Point offset = {};
    auto image = filters[index]->filterImage(source, 1.0f, bounds, &offset);
    ASSERT_NE(image, nullptr);
    auto composite = GetNoiseCompositeFilter(image);
    ASSERT_NE(composite, nullptr);

    FPArgs args(context, 0, bounds, 1.0f);
    PlacementPtr<FragmentProcessor> fused = nullptr;
    TGFX_PRIVATE_ACCESS({
      fused = composite->asFragmentProcessor(source, args, SamplingOptions(),
                                             SrcRectConstraint::Fast, nullptr);
    })
    ASSERT_NE(fused, nullptr);
    EXPECT_EQ(source->asFragmentProcessorCount(), 1);

    int perlinCount = 0;
    size_t samplerCount = 0;
    FragmentProcessor::Iter iter(fused.get());
    while (const auto* child = iter.next()) {
      perlinCount += child->name() == "PerlinNoiseFragmentProcessor" ? 1 : 0;
      samplerCount += child->numTextureSamplers();
    }
    EXPECT_EQ(perlinCount, 1);
    // One source sampler plus the two Perlin lookup textures.
    EXPECT_EQ(samplerCount, 3U);

    // Non-default sampling must still take the legacy path and keep both source samples.
    auto beforeFallback = source->asFragmentProcessorCount();
    PlacementPtr<FragmentProcessor> fallback = nullptr;
    TGFX_PRIVATE_ACCESS({
      fallback = composite->asFragmentProcessor(
          source, args, SamplingOptions(FilterMode::Nearest, MipmapMode::None),
          SrcRectConstraint::Fast, nullptr);
    })
    ASSERT_NE(fallback, nullptr);
    EXPECT_EQ(source->asFragmentProcessorCount(), beforeFallback + 2);
  }
}

TGFX_TEST(NoiseTextureWindowTest, NoiseFilterEvaluatesSourceOnce) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  constexpr int imageWidth = 256;
  constexpr int imageHeight = 192;
  auto picture = MakePatternImage(imageWidth, imageHeight);
  ASSERT_NE(picture, nullptr);
  auto bounds = Rect::MakeWH(static_cast<float>(imageWidth), static_cast<float>(imageHeight));

  std::vector<std::shared_ptr<NoiseFilter>> filters = {
      NoiseFilter::MakeMono(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220), 42.0f),
      NoiseFilter::MakeDuo(12.0f, 0.5f, Color::FromRGBA(255, 170, 36, 220),
                           Color::FromRGBA(42, 118, 224, 180), 42.0f),
      NoiseFilter::MakeMulti(12.0f, 0.5f, 0.5f, 42.0f, BlendMode::Overlay)};
  for (size_t index = 0; index < filters.size(); ++index) {
    SCOPED_TRACE(index);
    auto source = CountingImage::Make(picture);
    ASSERT_NE(source, nullptr);
    Point offset = {};
    auto noiseImage = filters[index]->filterImage(source, 1.0f, bounds, &offset);
    ASSERT_NE(noiseImage, nullptr);

    FilterEvaluationContext evaluation = {};
    FPArgs args = {context, 0, Rect::MakeXYWH(64.0f, 48.0f, 96.0f, 72.0f), 1.0f};
    args.filterContext = &evaluation;
    auto fragment = FragmentProcessor::Make(
        noiseImage, args, SamplingOptions(FilterMode::Linear, MipmapMode::None));
    ASSERT_NE(fragment, nullptr);
    EXPECT_FALSE(evaluation.hasError());
    EXPECT_EQ(source->asFragmentProcessorCount(), 1);
  }
}

TGFX_TEST_PRIVATE(NoiseTextureWindowTest, NoiseCompositeMatchesLegacyBlendPipeline) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);

  constexpr int width = 96;
  constexpr int height = 72;
  auto source = MakePatternImage(width, height);
  ASSERT_NE(source, nullptr);
  auto bounds = Rect::MakeWH(static_cast<float>(width), static_cast<float>(height));
  FPArgs args(context, 0, bounds, 1.0f);

  auto bareProcessor =
      FragmentProcessor::Make(source, args, SamplingOptions(), SrcRectConstraint::Fast, nullptr);
  auto bare = RenderProcessor(context, std::move(bareProcessor), width, height);
  ASSERT_GT(CountVisiblePixels(bare), 0);

  const std::vector<BlendMode> modes = {
      BlendMode::Clear,   BlendMode::Src,      BlendMode::Dst,      BlendMode::SrcOver,
      BlendMode::DstOver, BlendMode::SrcIn,    BlendMode::DstIn,    BlendMode::SrcOut,
      BlendMode::DstOut,  BlendMode::SrcATop,  BlendMode::DstATop,  BlendMode::Xor,
      BlendMode::PlusLighter, BlendMode::Modulate, BlendMode::Overlay, BlendMode::Hue,
      BlendMode::Luminosity};
  for (auto blendMode : modes) {
    SCOPED_TRACE(static_cast<int>(blendMode));
    auto noiseFilter = NoiseFilter::MakeMono(12.0f, 0.65f,
                                             Color::FromRGBA(255, 170, 36, 220), 42.0f,
                                             blendMode);
    ASSERT_NE(noiseFilter, nullptr);
    Point offset = {};
    auto image = noiseFilter->filterImage(source, 1.0f, bounds, &offset);
    ASSERT_NE(image, nullptr);
    auto composite = GetNoiseCompositeFilter(image);
    ASSERT_NE(composite, nullptr);

    PlacementPtr<FragmentProcessor> fusedProcessor = nullptr;
    PlacementPtr<FragmentProcessor> legacyProcessor = nullptr;
    TGFX_PRIVATE_ACCESS({
      fusedProcessor = composite->asFragmentProcessor(source, args, SamplingOptions(),
                                                      SrcRectConstraint::Fast, nullptr);
      legacyProcessor = composite->BlendImageFilter::asFragmentProcessor(
          source, args, SamplingOptions(), SrcRectConstraint::Fast, nullptr);
    })
    ASSERT_NE(fusedProcessor, nullptr);
    ASSERT_NE(legacyProcessor, nullptr);
    auto fused = RenderProcessor(context, std::move(fusedProcessor), width, height);
    auto legacy = RenderProcessor(context, std::move(legacyProcessor), width, height);
    ASSERT_EQ(fused.width, width);
    ASSERT_EQ(fused.height, height);
    ASSERT_EQ(legacy.width, width);
    ASSERT_EQ(legacy.height, height);
    EXPECT_LE(MaxDifference(fused, legacy), 1);

    if (blendMode == BlendMode::Clear) {
      EXPECT_EQ(CountVisiblePixels(fused), 0);
      EXPECT_EQ(CountVisiblePixels(legacy), 0);
    } else if (blendMode == BlendMode::Src) {
      EXPECT_GT(CountPixelsOverFour(fused, bare), 32);
    } else if (blendMode == BlendMode::Dst) {
      EXPECT_LE(MaxDifference(fused, bare), 1);
    }
  }
}

TGFX_TEST(NoiseTextureWindowTest, WindowLimitsAndFallbacksStayExplicit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto textureLimit = context->gpu()->limits()->maxTextureDimension2D;

  auto largeSource = MakeSolidPictureImage(textureLimit + 1, 8);
  ASSERT_NE(largeSource, nullptr);
  auto noiseFilter = NoiseFilter::MakeMono(8.0f, 0.5f, Color::FromRGBA(255, 80, 40, 200), 42.0f);
  Point noiseOffset = {};
  auto largeNoise = noiseFilter->filterImage(
      largeSource, 1.0f, Rect::MakeWH(static_cast<float>(textureLimit + 1), 8.0f), &noiseOffset);
  ASSERT_NE(largeNoise, nullptr);

  FilterEvaluationContext smallEvaluation = {};
  FPArgs smallArgs = {context, 0, Rect::MakeXYWH(32.0f, 0.0f, 64.0f, 8.0f), 1.0f};
  smallArgs.filterContext = &smallEvaluation;
  auto smallFragment =
      FragmentProcessor::Make(largeNoise, smallArgs, SamplingOptions(FilterMode::Linear));
  ASSERT_NE(smallFragment, nullptr);
  EXPECT_FALSE(smallEvaluation.hasError());
  EXPECT_EQ(smallEvaluation.materializationCount(), 2);

  FilterEvaluationContext fullEvaluation = {};
  FPArgs fullArgs = {context, 0, Rect::MakeWH(static_cast<float>(textureLimit + 1), 8.0f), 1.0f};
  fullArgs.filterContext = &fullEvaluation;
  auto fullFragment =
      FragmentProcessor::Make(largeNoise, fullArgs, SamplingOptions(FilterMode::Linear));
  EXPECT_EQ(fullFragment, nullptr);
  EXPECT_TRUE(fullEvaluation.hasError());

  auto oversizedTexture =
      TextureFilter::Make(16.0f, 16.0f, static_cast<float>(textureLimit), 3491, true);
  Point textureOffset = {};
  auto textured = oversizedTexture->filterImage(
      largeNoise, 1.0f, Rect::MakeWH(static_cast<float>(textureLimit + 1), 8.0f), &textureOffset);
  ASSERT_NE(textured, nullptr);
  FilterEvaluationContext textureEvaluation = {};
  FPArgs textureArgs = {context, 0, Rect::MakeXYWH(32.0f, 0.0f, 64.0f, 8.0f), 1.0f};
  textureArgs.filterContext = &textureEvaluation;
  auto textureFragment =
      FragmentProcessor::Make(textured, textureArgs, SamplingOptions(FilterMode::Linear));
  EXPECT_EQ(textureFragment, nullptr);
  EXPECT_TRUE(textureEvaluation.hasError());

  auto smallSource = MakeSolidPictureImage(64, 48);
  ASSERT_NE(smallSource, nullptr);
  Point offset = {};
  auto smallNoise =
      noiseFilter->filterImage(smallSource, 1.0f, Rect::MakeWH(64.0f, 48.0f), &offset);
  ASSERT_NE(smallNoise, nullptr);
  auto snapshot = smallNoise->makeRasterized();
  ASSERT_NE(snapshot, nullptr);
  FilterEvaluationContext snapshotEvaluation = {};
  FPArgs snapshotArgs = {context, 0, Rect::MakeXYWH(16.0f, 12.0f, 32.0f, 24.0f), 1.0f};
  snapshotArgs.filterContext = &snapshotEvaluation;
  auto snapshotFragment =
      FragmentProcessor::Make(snapshot, snapshotArgs, SamplingOptions(FilterMode::Linear));
  ASSERT_NE(snapshotFragment, nullptr);
  bool sawFullSnapshot = false;
  for (int index = 0; index < snapshotEvaluation.materializationCount(); ++index) {
    const auto& key = snapshotEvaluation.materializationKey(index);
    if (key.producer == smallSource.get() && key.width == 64 && key.height == 48) {
      sawFullSnapshot = true;
    }
  }
  EXPECT_TRUE(sawFullSnapshot);

  FilterEvaluationContext repeatEvaluation = {};
  FPArgs repeatArgs = {context, 0, Rect::MakeXYWH(16.0f, 12.0f, 32.0f, 24.0f), 1.0f};
  repeatArgs.filterContext = &repeatEvaluation;
  auto repeatFragment =
      FragmentProcessor::Make(smallNoise, repeatArgs, TileMode::Repeat, TileMode::Repeat,
                              SamplingOptions(), SrcRectConstraint::Fast);
  ASSERT_NE(repeatFragment, nullptr);
  EXPECT_FALSE(repeatEvaluation.hasError());
  bool sawFullPicture = false;
  for (int index = 0; index < repeatEvaluation.materializationCount(); ++index) {
    const auto& key = repeatEvaluation.materializationKey(index);
    if (key.producer == smallSource.get()) {
      sawFullPicture = true;
      EXPECT_EQ(key.width, 64);
      EXPECT_EQ(key.height, 48);
    }
  }
  EXPECT_TRUE(sawFullPicture);
}

}  // namespace tgfx
