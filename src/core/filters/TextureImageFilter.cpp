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

#include "core/filters/TextureImageFilter.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include "core/ClipStack.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/images/PictureImage.h"
#include "core/shaders/TextureGrainNoiseShader.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "gpu/DrawingManager.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/TextureProxy.h"

namespace tgfx {

namespace {

// Quantized gradient vectors can slightly exceed unit length.
constexpr float QuantizedGradientMagnitudeBound = 1.008f;
constexpr float FractionDiagonalMagnitudeBound = 1.41421356f;
constexpr float GradientDecodeScale = 2.0f / 255.0f;
constexpr float GradientNoiseComponentBound =
    QuantizedGradientMagnitudeBound * FractionDiagonalMagnitudeBound;
// Bounds interval traversal for pathological frequency values; the global octave interval is still
// conservative when this limit is exceeded.
constexpr int MaxIntervalCellsPerOctave = 4096;
// Beyond this range double cannot represent every integer cell index exactly.
constexpr double MaxSafeIntervalCellIndex = 9.0e15;
static_assert(QuantizedGradientMagnitudeBound * FractionDiagonalMagnitudeBound *
                  TextureGrainWeightSum() <
              TextureGrainDisplacementScale);

struct TextureSourceWindow {
  Rect sourceRect = {};
  int rasterWidth = 0;
  int rasterHeight = 0;
};

enum class TextureSourceWindowStatus {
  Success,
  Empty,
  Invalid,
  ExceedsLimit,
};

struct TextureGrainGradient {
  Point x = Point::Zero();
  Point y = Point::Zero();
};

struct ScalarInterval {
  float low = 0.0f;
  float high = 0.0f;
};

struct PointInterval {
  ScalarInterval x = {};
  ScalarInterval y = {};
};

ScalarInterval MakeInterval(float first, float second) {
  return {std::min(first, second), std::max(first, second)};
}

ScalarInterval JoinIntervals(const ScalarInterval& first, const ScalarInterval& second) {
  return {std::min(first.low, second.low), std::max(first.high, second.high)};
}

ScalarInterval AddIntervals(const ScalarInterval& first, const ScalarInterval& second) {
  return {first.low + second.low, first.high + second.high};
}

ScalarInterval SubtractIntervals(const ScalarInterval& first, const ScalarInterval& second) {
  return {first.low - second.high, first.high - second.low};
}

ScalarInterval MultiplyIntervals(const ScalarInterval& first, const ScalarInterval& second) {
  auto lowLow = first.low * second.low;
  auto lowHigh = first.low * second.high;
  auto highLow = first.high * second.low;
  auto highHigh = first.high * second.high;
  return {std::min({lowLow, lowHigh, highLow, highHigh}),
          std::max({lowLow, lowHigh, highLow, highHigh})};
}

ScalarInterval ScaleInterval(const ScalarInterval& interval, float scale) {
  return MakeInterval(interval.low * scale, interval.high * scale);
}

ScalarInterval LerpIntervals(const ScalarInterval& first, const ScalarInterval& second,
                             const ScalarInterval& factor) {
  return AddIntervals(first, MultiplyIntervals(SubtractIntervals(second, first), factor));
}

ScalarInterval ClampInterval(const ScalarInterval& interval, float magnitude) {
  return {std::clamp(interval.low, -magnitude, magnitude),
          std::clamp(interval.high, -magnitude, magnitude)};
}

ScalarInterval SmoothstepInterval(const ScalarInterval& fraction) {
  auto evaluate = [](float value) { return value * value * (3.0f - 2.0f * value); };
  return MakeInterval(evaluate(fraction.low), evaluate(fraction.high));
}

int WrapGradientCell(int64_t value) {
  auto result = value % static_cast<int64_t>(TextureGrainTableSize);
  return static_cast<int>(result < 0 ? result + TextureGrainTableSize : result);
}

TextureGrainGradient GetGradient(int64_t cellX, int64_t cellY, const Point& seedOffset) {
  auto x = WrapGradientCell(cellX + static_cast<int64_t>(seedOffset.x));
  auto y = WrapGradientCell(cellY + static_cast<int64_t>(seedOffset.y));
  const auto& table = TextureGrainGradientTable();
  auto offset = (static_cast<size_t>(y) * TextureGrainTableSize + static_cast<size_t>(x)) * 4;
  auto decode = [](uint8_t value) {
    return static_cast<float>(value) * GradientDecodeScale - 1.0f;
  };
  TextureGrainGradient result = {};
  result.x = Point::Make(decode(table[offset]), decode(table[offset + 1]));
  result.y = Point::Make(decode(table[offset + 2]), decode(table[offset + 3]));
  return result;
}

PointInterval ComputeGradientNoiseCellInterval(int64_t cellX, int64_t cellY,
                                               const Point& seedOffset, const ScalarInterval& u,
                                               const ScalarInterval& v) {
  auto g00 = GetGradient(cellX, cellY, seedOffset);
  auto g10 = GetGradient(cellX + 1, cellY, seedOffset);
  auto g01 = GetGradient(cellX, cellY + 1, seedOffset);
  auto g11 = GetGradient(cellX + 1, cellY + 1, seedOffset);
  auto smoothU = SmoothstepInterval(u);
  auto smoothV = SmoothstepInterval(v);
  auto uMinusOne = MakeInterval(u.low - 1.0f, u.high - 1.0f);
  auto vMinusOne = MakeInterval(v.low - 1.0f, v.high - 1.0f);
  auto dot = [](const Point& gradient, const ScalarInterval& x, const ScalarInterval& y) {
    return AddIntervals(ScaleInterval(x, gradient.x), ScaleInterval(y, gradient.y));
  };
  auto bottomLeft = dot(g00.x, u, v);
  auto bottomRight = dot(g10.x, uMinusOne, v);
  auto topLeft = dot(g01.x, u, vMinusOne);
  auto topRight = dot(g11.x, uMinusOne, vMinusOne);
  auto bottom = LerpIntervals(bottomLeft, bottomRight, smoothU);
  auto top = LerpIntervals(topLeft, topRight, smoothU);
  PointInterval result = {};
  result.x = LerpIntervals(bottom, top, smoothV);

  bottomLeft = dot(g00.y, u, v);
  bottomRight = dot(g10.y, uMinusOne, v);
  topLeft = dot(g01.y, u, vMinusOne);
  topRight = dot(g11.y, uMinusOne, vMinusOne);
  bottom = LerpIntervals(bottomLeft, bottomRight, smoothU);
  top = LerpIntervals(topLeft, topRight, smoothU);
  result.y = LerpIntervals(bottom, top, smoothV);
  return result;
}

bool ComputeGradientNoiseOctaveInterval(const TextureGrainParams& params, int octave,
                                        const Rect& noiseRect, PointInterval* result) {
  auto scale = 1.0f;
  for (int index = 0; index < octave; ++index) {
    scale *= TextureGrainOctaveScale;
  }
  auto scaledRect = noiseRect;
  scaledRect.scale(scale, scale);
  if (scaledRect.isEmpty()) {
    *result = {};
    return true;
  }
  auto startX = std::floor(static_cast<double>(scaledRect.left));
  auto endX = std::ceil(static_cast<double>(scaledRect.right));
  auto startY = std::floor(static_cast<double>(scaledRect.top));
  auto endY = std::ceil(static_cast<double>(scaledRect.bottom));
  if (std::abs(startX) > MaxSafeIntervalCellIndex || std::abs(endX) > MaxSafeIntervalCellIndex ||
      std::abs(startY) > MaxSafeIntervalCellIndex || std::abs(endY) > MaxSafeIntervalCellIndex) {
    *result = {{-GradientNoiseComponentBound, GradientNoiseComponentBound},
               {-GradientNoiseComponentBound, GradientNoiseComponentBound}};
    return true;
  }
  auto cellCountX = static_cast<long double>(endX - startX);
  auto cellCountY = static_cast<long double>(endY - startY);
  if (cellCountX <= 0.0L || cellCountY <= 0.0L) {
    *result = {};
    return true;
  }
  if (cellCountX * cellCountY > static_cast<long double>(MaxIntervalCellsPerOctave)) {
    *result = {{-GradientNoiseComponentBound, GradientNoiseComponentBound},
               {-GradientNoiseComponentBound, GradientNoiseComponentBound}};
    return true;
  }
  auto seedOffset = TextureGrainSeedOffset(params.seed, octave);
  PointInterval joined = {
      {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()},
      {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}};
  for (auto cellY = static_cast<int64_t>(startY); cellY < static_cast<int64_t>(endY); ++cellY) {
    auto cellTop = static_cast<double>(cellY);
    auto lowV = std::max(static_cast<double>(scaledRect.top), cellTop);
    auto highV = std::min(static_cast<double>(scaledRect.bottom), cellTop + 1.0);
    if (lowV > highV) {
      continue;
    }
    auto v = MakeInterval(static_cast<float>(lowV - cellTop), static_cast<float>(highV - cellTop));
    for (auto cellX = static_cast<int64_t>(startX); cellX < static_cast<int64_t>(endX); ++cellX) {
      auto cellLeft = static_cast<double>(cellX);
      auto lowU = std::max(static_cast<double>(scaledRect.left), cellLeft);
      auto highU = std::min(static_cast<double>(scaledRect.right), cellLeft + 1.0);
      if (lowU > highU) {
        continue;
      }
      auto u =
          MakeInterval(static_cast<float>(lowU - cellLeft), static_cast<float>(highU - cellLeft));
      auto cellInterval = ComputeGradientNoiseCellInterval(cellX, cellY, seedOffset, u, v);
      joined.x = JoinIntervals(joined.x, cellInterval.x);
      joined.y = JoinIntervals(joined.y, cellInterval.y);
    }
  }
  joined.x = ClampInterval(joined.x, GradientNoiseComponentBound);
  joined.y = ClampInterval(joined.y, GradientNoiseComponentBound);
  *result = joined;
  return true;
}

bool EstimateGrainEnvelope(const TextureGrainParams& params, const Rect& drawRect,
                           const Matrix* uvMatrix, TextureGrainDisplacementBounds* envelope,
                           Rect* sourceRect) {
  if (envelope == nullptr || sourceRect == nullptr || drawRect.isEmpty()) {
    return false;
  }
  *sourceRect = uvMatrix == nullptr ? drawRect : uvMatrix->mapRect(drawRect);
  if (sourceRect->isEmpty() || !std::isfinite(sourceRect->left) ||
      !std::isfinite(sourceRect->top) || !std::isfinite(sourceRect->right) ||
      !std::isfinite(sourceRect->bottom)) {
    return false;
  }
  auto sourcePixelsPerLayerUnit =
      std::isfinite(params.sourcePixelsPerLayerUnit) && params.sourcePixelsPerLayerUnit > 0.0f
          ? params.sourcePixelsPerLayerUnit
          : 1.0f;
  auto noiseRect = Rect::MakeLTRB((sourceRect->left - params.centerInSourcePixels.x) *
                                      params.frequencyX / sourcePixelsPerLayerUnit,
                                  (sourceRect->top - params.centerInSourcePixels.y) *
                                      params.frequencyY / sourcePixelsPerLayerUnit,
                                  (sourceRect->right - params.centerInSourcePixels.x) *
                                      params.frequencyX / sourcePixelsPerLayerUnit,
                                  (sourceRect->bottom - params.centerInSourcePixels.y) *
                                      params.frequencyY / sourcePixelsPerLayerUnit);
  if (!std::isfinite(noiseRect.left) || !std::isfinite(noiseRect.top) ||
      !std::isfinite(noiseRect.right) || !std::isfinite(noiseRect.bottom)) {
    return false;
  }
  PointInterval noiseInterval = {};
  float weight = 1.0f;
  for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
    PointInterval octaveInterval = {};
    if (!ComputeGradientNoiseOctaveInterval(params, octave, noiseRect, &octaveInterval)) {
      return false;
    }
    noiseInterval.x = AddIntervals(noiseInterval.x, ScaleInterval(octaveInterval.x, weight));
    noiseInterval.y = AddIntervals(noiseInterval.y, ScaleInterval(octaveInterval.y, weight));
    weight *= TextureGrainPersistence;
  }
  noiseInterval.x = ClampInterval(noiseInterval.x, TextureGrainDisplacementScale);
  noiseInterval.y = ClampInterval(noiseInterval.y, TextureGrainDisplacementScale);
  auto radiusSource = params.radius * sourcePixelsPerLayerUnit;
  *envelope = {};
  auto displacementX = ScaleInterval(noiseInterval.x, radiusSource);
  auto displacementY = ScaleInterval(noiseInterval.y, radiusSource);
  envelope->minDx = displacementX.low;
  envelope->maxDx = displacementX.high;
  envelope->minDy = displacementY.low;
  envelope->maxDy = displacementY.high;
  return true;
}

bool HasRepresentableGrainCoordinates(const TextureGrainParams& params, const Rect& sourceBounds) {
  auto checkAxis = [&](float low, float high, float center, float frequency) {
    auto localFrequency = frequency / params.sourcePixelsPerLayerUnit;
    auto lowGrain = (low - center) * localFrequency;
    auto highGrain = (high - center) * localFrequency;
    return std::isfinite(lowGrain) && std::isfinite(highGrain) &&
           std::isfinite(lowGrain * TextureGrainMaximumOctaveScale()) &&
           std::isfinite(highGrain * TextureGrainMaximumOctaveScale());
  };
  return checkAxis(sourceBounds.left, sourceBounds.right, params.centerInSourcePixels.x,
                   params.frequencyX) &&
         checkAxis(sourceBounds.top, sourceBounds.bottom, params.centerInSourcePixels.y,
                   params.frequencyY);
}

void AlignCropToTexelCenter(Rect* crop, float scaleX, float scaleY, const Point& center) {
  auto alignAxis = [](float* low, float* high, float scale, float center) {
    if (!(scale > 0.0f) || scale >= 1.0f || !std::isfinite(scale)) {
      return;
    }
    auto step = 1.0f / scale;
    auto boundary = center - step * 0.5f;
    *low = std::floor((*low - boundary) / step) * step + boundary;
    *high = std::ceil((*high - boundary) / step) * step + boundary;
  };
  alignAxis(&crop->left, &crop->right, scaleX, center.x);
  alignAxis(&crop->top, &crop->bottom, scaleY, center.y);
}

TextureSourceWindowStatus ComputeTextureSourceWindow(const TextureGrainParams& params,
                                                     const Rect& drawRect, float scaleX,
                                                     float scaleY, const Matrix* uvMatrix,
                                                     const Rect& sourceBounds,
                                                     int maximumTextureDimension,
                                                     TextureSourceWindow* window) {
  if (window == nullptr || drawRect.isEmpty() || sourceBounds.isEmpty() ||
      maximumTextureDimension <= 0) {
    return TextureSourceWindowStatus::Invalid;
  }
  TextureGrainDisplacementBounds envelope = {};
  Rect drawSourceBounds = {};
  if (!EstimateGrainEnvelope(params, drawRect, uvMatrix, &envelope, &drawSourceBounds)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto marginX = std::max(1.0f, 1.0f / scaleX);
  auto marginY = std::max(1.0f, 1.0f / scaleY);
  auto sourceRect = Rect::MakeLTRB(drawSourceBounds.left + envelope.minDx - marginX,
                                   drawSourceBounds.top + envelope.minDy - marginY,
                                   drawSourceBounds.right + envelope.maxDx + marginX,
                                   drawSourceBounds.bottom + envelope.maxDy + marginY);
  if (params.preserveInputAlpha) {
    // Clip-on samples the displaced and original positions. The shared proxy must cover both.
    sourceRect.join(Rect::MakeLTRB(drawSourceBounds.left - marginX, drawSourceBounds.top - marginY,
                                   drawSourceBounds.right + marginX,
                                   drawSourceBounds.bottom + marginY));
  }
  if (!sourceRect.intersect(sourceBounds)) {
    return TextureSourceWindowStatus::Empty;
  }
  AlignCropToTexelCenter(&sourceRect, scaleX, scaleY, params.centerInSourcePixels);
  sourceRect.roundOut();
  auto width = std::ceil(static_cast<double>(sourceRect.width()) * scaleX);
  auto height = std::ceil(static_cast<double>(sourceRect.height()) * scaleY);
  if (!(width > 0.0) || !(height > 0.0) ||
      width > static_cast<double>(std::numeric_limits<int>::max()) ||
      height > static_cast<double>(std::numeric_limits<int>::max())) {
    return TextureSourceWindowStatus::Invalid;
  }
  window->sourceRect = sourceRect;
  window->rasterWidth = static_cast<int>(width);
  window->rasterHeight = static_cast<int>(height);
  if (window->rasterWidth > maximumTextureDimension ||
      window->rasterHeight > maximumTextureDimension) {
    return TextureSourceWindowStatus::ExceedsLimit;
  }
  return TextureSourceWindowStatus::Success;
}

void ReportTextureSourceWindowFailure(TextureSourceWindowStatus status, const Rect& drawRect,
                                      float scaleX, float scaleY, const TextureSourceWindow& window,
                                      int maximumTextureDimension) {
  if (status == TextureSourceWindowStatus::ExceedsLimit) {
    LOGE(
        "TextureImageFilter source window %dx%d exceeds GPU texture limit %d "
        "(draw %.2fx%.2f, scale %.3fx%.3f)",
        window.rasterWidth, window.rasterHeight, maximumTextureDimension, drawRect.width(),
        drawRect.height(), scaleX, scaleY);
  } else if (status == TextureSourceWindowStatus::Invalid) {
    LOGE("TextureImageFilter cannot represent source window for draw %.2fx%.2f", drawRect.width(),
         drawRect.height());
  }
}

struct FixedGridRaster {
  std::shared_ptr<RenderTargetProxy> target = nullptr;
  Matrix sourceToTarget = Matrix::I();
  float scaleX = 1.0f;
  float scaleY = 1.0f;
};

FixedGridRaster MakeFixedGridRaster(const std::shared_ptr<Image>& source, const FPArgs& args,
                                    const Rect& crop, float scaleX, float scaleY) {
  FixedGridRaster result = {};
  if (source == nullptr || args.context == nullptr || !(scaleX > 0.0f) || !(scaleY > 0.0f) ||
      !std::isfinite(scaleX) || !std::isfinite(scaleY)) {
    return result;
  }
  auto width = static_cast<int>(std::ceil(crop.width() * scaleX));
  auto height = static_cast<int>(std::ceil(crop.height() * scaleY));
  width = std::max(width, 1);
  height = std::max(height, 1);
  result.target = RenderTargetProxy::Make(args.context, width, height, source->isAlphaOnly(), 1,
                                          false, ImageOrigin::TopLeft, BackingFit::Exact);
  if (result.target == nullptr) {
    return result;
  }
  result.scaleX = static_cast<float>(width) / crop.width();
  result.scaleY = static_cast<float>(height) / crop.height();
  result.sourceToTarget = Matrix::MakeScale(result.scaleX, result.scaleY);
  result.sourceToTarget.preTranslate(-crop.left, -crop.top);
  return result;
}

std::shared_ptr<TextureProxy> MakePictureTextureProxy(const std::shared_ptr<Image>& source,
                                                      const FPArgs& args, const Rect& crop,
                                                      float scaleX, float scaleY,
                                                      const Rect& sourceBounds) {
  auto pictureImage = Types::Get(source.get()) == Types::ImageType::Picture
                          ? static_cast<PictureImage*>(source.get())
                          : nullptr;
  if (pictureImage == nullptr) {
    return nullptr;
  }
  auto raster = MakeFixedGridRaster(source, args, crop, scaleX, scaleY);
  if (raster.target == nullptr) {
    return nullptr;
  }
  // The target texel centers and the source lattice use this single affine transform. The clip
  // only removes content outside the real input image; the target's transparent margin remains
  // part of the lattice.
  ClipStack clip = {};
  clip.clipRect(sourceBounds, raster.sourceToTarget, false);
  if (!pictureImage->drawPictureWithClip(raster.target, args.renderFlags, &raster.sourceToTarget,
                                         clip)) {
    return nullptr;
  }
  return raster.target->asTextureProxy();
}

std::shared_ptr<TextureProxy> MakeFixedGridTextureProxy(const std::shared_ptr<Image>& source,
                                                        const FPArgs& args, const Rect& crop,
                                                        float scaleX, float scaleY,
                                                        const Rect& sourceBounds) {
  auto raster = MakeFixedGridRaster(source, args, crop, scaleX, scaleY);
  if (raster.target == nullptr) {
    return nullptr;
  }
  auto effectiveCrop = crop;
  if (!effectiveCrop.intersect(sourceBounds)) {
    return nullptr;
  }
  auto copyFilterMode =
      FloatNearlyEqual(raster.scaleX, 1.0f) && FloatNearlyEqual(raster.scaleY, 1.0f)
          ? FilterMode::Nearest
          : FilterMode::Linear;
  auto copySampling = SamplingOptions(copyFilterMode, MipmapMode::None);
  auto sourceMatrix = raster.sourceToTarget;
  if (!sourceMatrix.invert(&sourceMatrix)) {
    return nullptr;
  }
  auto targetBounds = Rect::MakeWH(raster.target->width(), raster.target->height());
  FPArgs sourceArgs(args.context, args.renderFlags, targetBounds, raster.scaleX, raster.scaleY);
  auto processor = FragmentProcessor::Make(source, sourceArgs, TileMode::Decal, TileMode::Decal,
                                           copySampling, SrcRectConstraint::Fast, &sourceMatrix);
  std::optional<Rect> partialFillBounds = std::nullopt;
  if (processor == nullptr) {
    // Planar YUV views cannot use Decal sampling, so restrict Clamp sampling to the real source
    // bounds and clear the lattice margin.
    processor = FragmentProcessor::Make(source, sourceArgs, TileMode::Clamp, TileMode::Clamp,
                                        copySampling, SrcRectConstraint::Fast, &sourceMatrix);
    partialFillBounds = raster.sourceToTarget.mapRect(effectiveCrop);
  }
  if (processor == nullptr) {
    return nullptr;
  }
  auto filled = partialFillBounds.has_value()
                    ? args.context->drawingManager()->fillRTWithFP(
                          raster.target, std::move(processor), args.renderFlags, *partialFillBounds)
                    : args.context->drawingManager()->fillRTWithFP(
                          raster.target, std::move(processor), args.renderFlags);
  if (!filled) {
    return nullptr;
  }
  return raster.target->asTextureProxy();
}

}  // namespace

bool EstimateTextureGrainDisplacementBounds(const TextureGrainParams& params, const Rect& drawRect,
                                            const Matrix* uvMatrix,
                                            TextureGrainDisplacementBounds* bounds) {
  Rect sourceRect = {};
  return EstimateGrainEnvelope(params, drawRect, uvMatrix, bounds, &sourceRect);
}

TextureGrainParams MakeTextureGrainParams(float sizeX, float sizeY, float radius,
                                          const Point& centerInSourcePixels, uint32_t seed,
                                          float sourcePixelsPerLayerUnit, bool preserveInputAlpha) {
  TextureGrainParams params = {};
  auto frequencyX = std::isfinite(sizeX) && sizeX > 0.0f ? 1.0f / sizeX : 0.0f;
  auto frequencyY = std::isfinite(sizeY) && sizeY > 0.0f ? 1.0f / sizeY : 0.0f;
  params.frequencyX = std::isfinite(frequencyX) ? frequencyX : 0.0f;
  params.frequencyY = std::isfinite(frequencyY) ? frequencyY : 0.0f;
  params.radius = radius;
  params.seed = seed;
  params.centerInSourcePixels = centerInSourcePixels;
  params.sourcePixelsPerLayerUnit = sourcePixelsPerLayerUnit;
  params.preserveInputAlpha = preserveInputAlpha;
  return params;
}

float TextureGrainMaximumDisplacement(const TextureGrainParams& params) {
  return std::abs(params.radius) * params.sourcePixelsPerLayerUnit * TextureGrainDisplacementScale;
}

bool IsTextureGrainIdentity(const TextureGrainParams& params, const Rect& sourceBounds) {
  auto maximumDisplacement = TextureGrainMaximumDisplacement(params);
  // Both forward output and reverse sampling bounds must fit Image's integer dimensions.
  // Use doubles for bounds arithmetic so adding a finite displacement cannot overflow.
  auto outset = static_cast<double>(maximumDisplacement);
  auto integerLimit = static_cast<double>(MaxS32FitsInFloat);
  auto boundsRepresentable =
      sourceBounds.left - outset >= -integerLimit && sourceBounds.top - outset >= -integerLimit &&
      sourceBounds.right + outset <= integerLimit && sourceBounds.bottom + outset <= integerLimit &&
      sourceBounds.width() + 2.0 * outset <= integerLimit &&
      sourceBounds.height() + 2.0 * outset <= integerLimit;
  return params.radius == 0.0f || params.frequencyX <= 0.0f || params.frequencyY <= 0.0f ||
         !std::isfinite(maximumDisplacement) || !boundsRepresentable ||
         !HasRepresentableGrainCoordinates(params, sourceBounds);
}

bool ContainsTextureImageFilter(const std::shared_ptr<ImageFilter>& filter) {
  if (filter == nullptr) {
    return false;
  }
  auto type = Types::Get(filter.get());
  if (type == Types::ImageFilterType::Texture) {
    return true;
  }
  if (type != Types::ImageFilterType::Compose) {
    return false;
  }
  const auto composeFilter = static_cast<const ComposeImageFilter*>(filter.get());
  for (const auto& child : composeFilter->filters) {
    if (ContainsTextureImageFilter(child)) {
      return true;
    }
  }
  return false;
}

TextureImageFilter::TextureImageFilter(const TextureGrainParams& params) : params(params) {
  if (!std::isfinite(this->params.sourcePixelsPerLayerUnit) ||
      this->params.sourcePixelsPerLayerUnit <= 0.0f) {
    this->params.sourcePixelsPerLayerUnit = 1.0f;
  }
}

Rect TextureImageFilter::onFilterBounds(const Rect& rect, MapDirection direction) const {
  if (IsTextureGrainIdentity(params, rect) ||
      (params.preserveInputAlpha && direction == MapDirection::Forward)) {
    return rect;
  }
  // Reverse is the source-sampling direction. It must account for displaced reads outside the
  // requested output, even when Forward output bounds intentionally stay clipped.
  auto outset = TextureGrainMaximumDisplacement(params);
  return rect.makeOutset(outset, outset);
}

std::shared_ptr<TextureProxy> TextureImageFilter::lockTextureProxy(std::shared_ptr<Image> source,
                                                                   const Rect& renderBounds,
                                                                   const TPArgs& args) const {
  if (source == nullptr || args.context == nullptr || renderBounds.isEmpty()) {
    return nullptr;
  }
  if ((params.preserveInputAlpha && source->isAlphaOnly()) ||
      IsTextureGrainIdentity(params, renderBounds)) {
    return ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  }
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height()));
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  auto scale = std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  TextureSourceWindow window = {};
  auto status = ComputeTextureSourceWindow(params, renderBounds, scale, scale, nullptr,
                                           sourceBounds, maximumTextureDimension, &window);
  if (status != TextureSourceWindowStatus::Success) {
    ReportTextureSourceWindowFailure(status, renderBounds, scale, scale, window,
                                     maximumTextureDimension);
    return nullptr;
  }
  auto result = ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  if (result == nullptr) {
    LOGE("TextureImageFilter failed to render filtered texture %.2fx%.2f at scale %.3f",
         renderBounds.width(), renderBounds.height(), scale);
  }
  return result;
}

PlacementPtr<FragmentProcessor> TextureImageFilter::asFragmentProcessor(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  if (source == nullptr || args.context == nullptr) {
    return nullptr;
  }
  auto sourceType = Types::Get(source.get());
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  if (params.preserveInputAlpha && source->isAlphaOnly()) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }
  if (args.drawRect.isEmpty()) {
    return nullptr;
  }
  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height()));
  auto mappedDrawRect = args.drawRect;
  if (uvMatrix != nullptr) {
    mappedDrawRect = uvMatrix->mapRect(mappedDrawRect);
  }
  if (IsTextureGrainIdentity(params, mappedDrawRect)) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }

  auto scaleX = std::isfinite(args.drawScaleX) && args.drawScaleX > 0.0f ? args.drawScaleX : 1.0f;
  auto scaleY = std::isfinite(args.drawScaleY) && args.drawScaleY > 0.0f ? args.drawScaleY : 1.0f;
  TextureSourceWindow window = {};
  auto status = ComputeTextureSourceWindow(params, args.drawRect, scaleX, scaleY, uvMatrix,
                                           sourceBounds, maximumTextureDimension, &window);
  if (status != TextureSourceWindowStatus::Success) {
    ReportTextureSourceWindowFailure(status, args.drawRect, scaleX, scaleY, window,
                                     maximumTextureDimension);
    return nullptr;
  }
  auto samplingArgs = SamplingArgs(TileMode::Decal, TileMode::Decal, sampling, constraint);
  auto allocator = args.context->drawingAllocator();
  auto finishProcessor = [&](PlacementPtr<FragmentProcessor> displacedSourceFragment,
                             PlacementPtr<FragmentProcessor> unshiftedSourceFragment,
                             PlacementPtr<FragmentProcessor> attenuatedSourceFragment)
      -> PlacementPtr<FragmentProcessor> {
    auto noiseShader = TextureGrainNoiseShader::Make(params);
    auto noiseFragment = noiseShader == nullptr
                             ? PlacementPtr<FragmentProcessor>(nullptr)
                             : FragmentProcessor::Make(noiseShader, args, uvMatrix);
    if (displacedSourceFragment == nullptr || noiseFragment == nullptr ||
        (params.preserveInputAlpha &&
         (unshiftedSourceFragment == nullptr || attenuatedSourceFragment == nullptr))) {
      return PlacementPtr<FragmentProcessor>(nullptr);
    }
    return TextureGrainFragmentProcessor::Make(
        allocator, std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
        std::move(attenuatedSourceFragment), std::move(noiseFragment), params,
        source->isAlphaOnly());
  };
  auto sourceFitsTextureLimit =
      source->width() <= maximumTextureDimension && source->height() <= maximumTextureDimension;
  if (sourceFitsTextureLimit &&
      (sourceType == Types::ImageType::Buffer || sourceType == Types::ImageType::Texture ||
       source->isTextureBacked())) {
    auto displacedSourceFragment = FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
    if (displacedSourceFragment != nullptr && displacedSourceFragment->numCoordTransforms() == 1) {
      PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
      PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
      if (params.preserveInputAlpha) {
        unshiftedSourceFragment =
            displacedSourceFragment->makeTextureSampler(allocator, samplingArgs);
        attenuatedSourceFragment =
            displacedSourceFragment->makeTextureSampler(allocator, samplingArgs);
      }
      auto result =
          finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                          std::move(attenuatedSourceFragment));
      if (result != nullptr) {
        return result;
      }
    }
  }
  std::shared_ptr<TextureProxy> sourceProxy = nullptr;
  if (sourceType == Types::ImageType::Picture) {
    sourceProxy =
        MakePictureTextureProxy(source, args, window.sourceRect, scaleX, scaleY, sourceBounds);
  } else {
    sourceProxy =
        MakeFixedGridTextureProxy(source, args, window.sourceRect, scaleX, scaleY, sourceBounds);
  }
  if (sourceProxy == nullptr) {
    LOGE("TextureImageFilter failed to allocate source window %dx%d (GPU limit %d)",
         window.rasterWidth, window.rasterHeight, maximumTextureDimension);
    return nullptr;
  }
  auto makeProxyFragment = [&](const std::shared_ptr<TextureProxy>& proxy, const Rect& targetCrop) {
    auto cropMatrix = Matrix::MakeScale(static_cast<float>(proxy->width()) / targetCrop.width(),
                                        static_cast<float>(proxy->height()) / targetCrop.height());
    cropMatrix.preTranslate(-targetCrop.left, -targetCrop.top);
    if (uvMatrix != nullptr) {
      cropMatrix.preConcat(*uvMatrix);
    }
    return TiledTextureEffect::Make(allocator, proxy, samplingArgs, &cropMatrix,
                                    source->isAlphaOnly());
  };
  auto displacedSourceFragment = makeProxyFragment(sourceProxy, window.sourceRect);
  if (displacedSourceFragment == nullptr) {
    return nullptr;
  }
  PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
  PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
  if (params.preserveInputAlpha) {
    unshiftedSourceFragment = makeProxyFragment(sourceProxy, window.sourceRect);
    attenuatedSourceFragment = displacedSourceFragment->makeTextureSampler(allocator, samplingArgs);
    if (attenuatedSourceFragment == nullptr) {
      attenuatedSourceFragment = makeProxyFragment(sourceProxy, window.sourceRect);
    }
    if (unshiftedSourceFragment == nullptr || attenuatedSourceFragment == nullptr) {
      return nullptr;
    }
  }
  auto result =
      finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                      std::move(attenuatedSourceFragment));
  return result;
}

}  // namespace tgfx
