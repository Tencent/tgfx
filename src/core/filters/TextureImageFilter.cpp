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
#include <any>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include "core/ClipStack.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/images/NoiseFilterImage.h"
#include "core/images/PictureImage.h"
#include "core/images/RasterizedImage.h"
#include "core/images/TextureImage.h"
#include "core/shaders/TextureGrainNoiseShader.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "gpu/FilterEvaluationContext.h"
#include "gpu/RenderContext.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/OverlayCompositeFragmentProcessor.h"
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
// Each octave is a smoothstep blend of four gradient dot products: the smoothstep slope is at
// most 1.5, adjacent corner values differ by at most 2 * GradientNoiseComponentBound, and each
// octave contributes scale * weight = 1. This bounds the FBM derivative in noise space.
constexpr float GrainNoiseCoordinateLipschitz =
    (QuantizedGradientMagnitudeBound + 3.0f * GradientNoiseComponentBound) * 3.0f;
// Bounds interval traversal for pathological frequency values; the global octave interval is still
// conservative when this limit is exceeded.
constexpr int MaxIntervalCellsPerOctave = 4096;
// Beyond this range double cannot represent every integer cell index exactly.
constexpr double MaxSafeIntervalCellIndex = 9.0e15;
// Bounded grid used to tighten a tile's displacement envelope and displaced sampling window; the
// Lipschitz term below covers the gap between samples.
constexpr int MaxGrainEnvelopeSamples = 4096;
constexpr float GrainEnvelopeMarginSafety = 1.01f;
constexpr float GrainEnvelopeMarginEpsilon = 0.01f;
// Clip-on samples the composited source at unshifted, displaced, and attenuated coordinates.
constexpr double ClipOnCompositeSampleCount = 3.0;
static_assert(QuantizedGradientMagnitudeBound * FractionDiagonalMagnitudeBound *
                  TextureGrainWeightSum() <
              TextureGrainDisplacementScale);

struct TextureSourceWindow {
  // The allocation covers one continuous grid interval. recordedRect is the subset backed by real
  // source pixels; the remaining texels stay transparent.
  Rect sourceRect = {};
  Rect recordedRect = {};
  int rasterWidth = 0;
  int rasterHeight = 0;
  float scale = 1.0f;
  Matrix sourceToTarget = Matrix::I();
};

enum class TextureSourceWindowStatus {
  Success,
  Empty,
  Invalid,
  ExceedsLimit,
};

struct TextureSourceWindowPlan {
  TextureSourceWindowStatus status = TextureSourceWindowStatus::Invalid;
  TextureSourceWindow window = {};
};

FilterWindowKey MakeTextureWindowKey(const void* producer, const std::shared_ptr<Image>& source,
                                     const TextureSourceWindow& window, bool mipmapped,
                                     FilterMode copyFilterMode, uint32_t renderFlags) {
  FilterWindowKey key = {};
  key.producer = producer;
  key.source = source.get();
  key.sourceRect = window.sourceRect;
  key.recordedRect = window.recordedRect;
  key.width = window.rasterWidth;
  key.height = window.rasterHeight;
  key.scale = window.scale;
  key.mipmapped = mipmapped;
  key.alphaOnly = source->isAlphaOnly();
  key.colorSpace = source->colorSpace().get();
  key.renderFlags = renderFlags;
  key.copyFilterMode = copyFilterMode;
  key.backingFit = BackingFit::Exact;
  return key;
}

struct TextureGrainGradient {
  Point x = Point::Zero();
  Point y = Point::Zero();
};

bool CoversWholeSourceWindow(const TextureSourceWindow& window) {
  return window.scale == 1.0f && window.sourceRect == window.recordedRect &&
         FloatNearlyEqual(window.sourceRect.width(), static_cast<float>(window.rasterWidth)) &&
         FloatNearlyEqual(window.sourceRect.height(), static_cast<float>(window.rasterHeight));
}

struct ScalarInterval {
  float low = 0.0f;
  float high = 0.0f;
};

struct PointInterval {
  ScalarInterval x = {};
  ScalarInterval y = {};
};

PointInterval FullGradientNoiseInterval() {
  return {{-GradientNoiseComponentBound, GradientNoiseComponentBound},
          {-GradientNoiseComponentBound, GradientNoiseComponentBound}};
}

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
  if (scaledRect.isEmpty() || !std::isfinite(scaledRect.left) || !std::isfinite(scaledRect.top) ||
      !std::isfinite(scaledRect.right) || !std::isfinite(scaledRect.bottom)) {
    // A thin draw can collapse below one float in either axis. It still has a finite coordinate and
    // can affect noise in the other axis, so the conservative interval is required.
    *result = FullGradientNoiseInterval();
    return true;
  }
  auto startX = std::floor(static_cast<double>(scaledRect.left));
  auto endX = std::ceil(static_cast<double>(scaledRect.right));
  auto startY = std::floor(static_cast<double>(scaledRect.top));
  auto endY = std::ceil(static_cast<double>(scaledRect.bottom));
  if (std::abs(startX) > MaxSafeIntervalCellIndex || std::abs(endX) > MaxSafeIntervalCellIndex ||
      std::abs(startY) > MaxSafeIntervalCellIndex || std::abs(endY) > MaxSafeIntervalCellIndex) {
    *result = FullGradientNoiseInterval();
    return true;
  }
  auto cellCountX = static_cast<long double>(endX - startX);
  auto cellCountY = static_cast<long double>(endY - startY);
  if (cellCountX <= 0.0L || cellCountY <= 0.0L) {
    *result = FullGradientNoiseInterval();
    return true;
  }
  if (cellCountX * cellCountY > static_cast<long double>(MaxIntervalCellsPerOctave)) {
    *result = FullGradientNoiseInterval();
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
  if (!std::isfinite(joined.x.low) || !std::isfinite(joined.x.high) ||
      !std::isfinite(joined.y.low) || !std::isfinite(joined.y.high)) {
    joined = FullGradientNoiseInterval();
  }
  joined.x = ClampInterval(joined.x, GradientNoiseComponentBound);
  joined.y = ClampInterval(joined.y, GradientNoiseComponentBound);
  *result = joined;
  return true;
}

bool EvaluateGrainNoiseOctave(const TextureGrainParams& params, int octave, const Point& position,
                              Point* result) {
  auto base = Point::Make(std::floor(position.x), std::floor(position.y));
  if (!std::isfinite(base.x) || !std::isfinite(base.y) ||
      std::abs(static_cast<double>(base.x)) > MaxSafeIntervalCellIndex ||
      std::abs(static_cast<double>(base.y)) > MaxSafeIntervalCellIndex) {
    return false;
  }
  auto fraction = position - base;
  auto smooth = Point::Make(fraction.x * fraction.x * (3.0f - 2.0f * fraction.x),
                            fraction.y * fraction.y * (3.0f - 2.0f * fraction.y));
  auto cellX = static_cast<int64_t>(base.x);
  auto cellY = static_cast<int64_t>(base.y);
  auto seedOffset = TextureGrainSeedOffset(params.seed, octave);
  auto g00 = GetGradient(cellX, cellY, seedOffset);
  auto g10 = GetGradient(cellX + 1, cellY, seedOffset);
  auto g01 = GetGradient(cellX, cellY + 1, seedOffset);
  auto g11 = GetGradient(cellX + 1, cellY + 1, seedOffset);
  auto offsetX = Point::Make(fraction.x - 1.0f, fraction.y);
  auto offsetY = Point::Make(fraction.x, fraction.y - 1.0f);
  auto offsetXY = Point::Make(fraction.x - 1.0f, fraction.y - 1.0f);
  auto dot = [](const Point& gradient, const Point& offset) {
    return gradient.x * offset.x + gradient.y * offset.y;
  };
  auto bottomLeft = Point::Make(dot(g00.x, fraction), dot(g00.y, fraction));
  auto bottomRight = Point::Make(dot(g10.x, offsetX), dot(g10.y, offsetX));
  auto topLeft = Point::Make(dot(g01.x, offsetY), dot(g01.y, offsetY));
  auto topRight = Point::Make(dot(g11.x, offsetXY), dot(g11.y, offsetXY));
  auto bottom = bottomLeft + (bottomRight - bottomLeft) * smooth.x;
  auto top = topLeft + (topRight - topLeft) * smooth.x;
  *result = bottom + (top - bottom) * smooth.y;
  return std::isfinite(result->x) && std::isfinite(result->y);
}

bool EvaluateGrainNoise(const TextureGrainParams& params, const Point& noisePosition,
                        Point* result) {
  Point sum = Point::Zero();
  float weight = 1.0f;
  float scale = 1.0f;
  for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
    Point octaveValue = Point::Zero();
    auto position = Point::Make(noisePosition.x * scale, noisePosition.y * scale);
    if (!EvaluateGrainNoiseOctave(params, octave, position, &octaveValue)) {
      return false;
    }
    sum.x += weight * octaveValue.x;
    sum.y += weight * octaveValue.y;
    weight *= TextureGrainPersistence;
    scale *= TextureGrainOctaveScale;
  }
  if (!std::isfinite(sum.x) || !std::isfinite(sum.y)) {
    return false;
  }
  *result = sum;
  return true;
}

struct GrainSampleGrid {
  int countX = 1;
  int countY = 1;
  float stepX = 0.0f;
  float stepY = 0.0f;
  float margin = 0.0f;
  float coordinateJitter = 0.0f;
};

GrainSampleGrid MakeGrainSampleGrid(const Rect& sourceRect, float localFrequencyX,
                                    float localFrequencyY, float radiusSource,
                                    const Point& center) {
  GrainSampleGrid grid = {};
  auto width = std::max(0.0f, sourceRect.width());
  auto height = std::max(0.0f, sourceRect.height());
  auto weightedX = std::abs(localFrequencyX) * width;
  auto weightedY = std::abs(localFrequencyY) * height;
  if (!std::isfinite(weightedX) || !std::isfinite(weightedY) || !std::isfinite(radiusSource)) {
    grid.margin = std::numeric_limits<float>::infinity();
    return grid;
  }
  if (weightedX > 0.0f && weightedY > 0.0f) {
    auto ratio = static_cast<double>(weightedX) / static_cast<double>(weightedY);
    auto countX = std::sqrt(static_cast<double>(MaxGrainEnvelopeSamples) * ratio);
    countX = std::clamp(countX, 1.0, static_cast<double>(MaxGrainEnvelopeSamples));
    auto countY = std::clamp(static_cast<double>(MaxGrainEnvelopeSamples) / countX, 1.0,
                             static_cast<double>(MaxGrainEnvelopeSamples));
    grid.countX = static_cast<int>(std::lround(countX));
    grid.countY = static_cast<int>(std::lround(countY));
  } else if (weightedX > 0.0f) {
    grid.countX = MaxGrainEnvelopeSamples;
  } else if (weightedY > 0.0f) {
    grid.countY = MaxGrainEnvelopeSamples;
  }
  while (grid.countX > 1 && grid.countY > 1 &&
         grid.countX > MaxGrainEnvelopeSamples / grid.countY) {
    if (grid.countX >= grid.countY) {
      --grid.countX;
    } else {
      --grid.countY;
    }
  }
  grid.stepX = width / static_cast<float>(grid.countX);
  grid.stepY = height / static_cast<float>(grid.countY);
  auto maxCoordinate =
      std::max({std::abs(sourceRect.left), std::abs(sourceRect.top), std::abs(sourceRect.right),
                std::abs(sourceRect.bottom), std::abs(center.x), std::abs(center.y)});
  // Cover float rounding of both the sample position and the sampled coordinate.
  auto coordinateJitter = 2.0f * maxCoordinate * std::numeric_limits<float>::epsilon();
  grid.coordinateJitter = coordinateJitter;
  grid.margin = std::abs(radiusSource) * GrainNoiseCoordinateLipschitz *
                    (std::abs(localFrequencyX) * grid.stepX * 0.5f +
                     std::abs(localFrequencyY) * grid.stepY * 0.5f +
                     (std::abs(localFrequencyX) + std::abs(localFrequencyY)) * coordinateJitter) *
                    GrainEnvelopeMarginSafety +
                std::abs(radiusSource) * 4.0f * std::numeric_limits<float>::epsilon() +
                GrainEnvelopeMarginEpsilon;
  return grid;
}

bool SampleGrainEnvelope(const TextureGrainParams& params, const Rect& sourceRect,
                         float localFrequencyX, float localFrequencyY, float radiusSource,
                         const GrainSampleGrid& grid, TextureGrainDisplacementBounds* envelope,
                         Rect* sampledSourceRect) {
  if (envelope == nullptr || grid.countX <= 0 || grid.countY <= 0 || !std::isfinite(grid.margin)) {
    return false;
  }
  if (sampledSourceRect != nullptr) {
    *sampledSourceRect = Rect::MakeEmpty();
  }
  auto maximumDisplacement = std::abs(radiusSource) * TextureGrainDisplacementScale;
  if (!std::isfinite(maximumDisplacement)) {
    return false;
  }
  auto minimum =
      Point::Make(std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity());
  auto maximum =
      Point::Make(-std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity());
  auto minimumSource =
      Point::Make(std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity());
  auto maximumSource =
      Point::Make(-std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity());
  auto trackSourceRect = sampledSourceRect != nullptr;
  for (int y = 0; y < grid.countY; ++y) {
    auto sourceY = sourceRect.top + (static_cast<float>(y) + 0.5f) * grid.stepY;
    auto noiseY = (sourceY - params.centerInSourcePixels.y) * localFrequencyY;
    for (int x = 0; x < grid.countX; ++x) {
      auto sourceX = sourceRect.left + (static_cast<float>(x) + 0.5f) * grid.stepX;
      auto noiseX = (sourceX - params.centerInSourcePixels.x) * localFrequencyX;
      Point noise = Point::Zero();
      if (!std::isfinite(noiseX) || !std::isfinite(noiseY) ||
          !EvaluateGrainNoise(params, Point::Make(noiseX, noiseY), &noise)) {
        return false;
      }
      auto dx = radiusSource * noise.x;
      auto dy = radiusSource * noise.y;
      if (!std::isfinite(dx) || !std::isfinite(dy)) {
        return false;
      }
      minimum.x = std::min(minimum.x, dx);
      maximum.x = std::max(maximum.x, dx);
      minimum.y = std::min(minimum.y, dy);
      maximum.y = std::max(maximum.y, dy);
      if (trackSourceRect) {
        // Track where each output sample lands in the source, preserving the correlation between
        // the output coordinate and its displacement.
        auto sampleX = sourceX + dx;
        auto sampleY = sourceY + dy;
        if (!std::isfinite(sampleX) || !std::isfinite(sampleY)) {
          return false;
        }
        minimumSource.x = std::min(minimumSource.x, sampleX);
        maximumSource.x = std::max(maximumSource.x, sampleX);
        minimumSource.y = std::min(minimumSource.y, sampleY);
        maximumSource.y = std::max(maximumSource.y, sampleY);
      }
    }
  }
  if (!std::isfinite(minimum.x) || !std::isfinite(maximum.x) || !std::isfinite(minimum.y) ||
      !std::isfinite(maximum.y)) {
    return false;
  }
  envelope->minDx = std::max(-maximumDisplacement, minimum.x - grid.margin);
  envelope->maxDx = std::min(maximumDisplacement, maximum.x + grid.margin);
  envelope->minDy = std::max(-maximumDisplacement, minimum.y - grid.margin);
  envelope->maxDy = std::min(maximumDisplacement, maximum.y + grid.margin);
  if (trackSourceRect) {
    // s(p) = p + d(p): the cell also varies by half a grid step in each axis from p itself.
    auto sourceMarginX =
        grid.margin + grid.stepX * 0.5f * GrainEnvelopeMarginSafety + grid.coordinateJitter;
    auto sourceMarginY =
        grid.margin + grid.stepY * 0.5f * GrainEnvelopeMarginSafety + grid.coordinateJitter;
    auto sampledRect =
        Rect::MakeLTRB(minimumSource.x - sourceMarginX, minimumSource.y - sourceMarginY,
                       maximumSource.x + sourceMarginX, maximumSource.y + sourceMarginY);
    if (std::isfinite(sampledRect.left) && std::isfinite(sampledRect.top) &&
        std::isfinite(sampledRect.right) && std::isfinite(sampledRect.bottom)) {
      *sampledSourceRect = sampledRect;
    }
  }
  return envelope->minDx <= envelope->maxDx && envelope->minDy <= envelope->maxDy;
}

bool SetGlobalGrainEnvelope(const TextureGrainParams& params, float sourcePixelsPerLayerUnit,
                            TextureGrainDisplacementBounds* envelope) {
  auto extent = std::abs(params.radius) * sourcePixelsPerLayerUnit * TextureGrainDisplacementScale;
  if (!std::isfinite(extent)) {
    return false;
  }
  *envelope = {-extent, extent, -extent, extent};
  return true;
}

bool EstimateGrainEnvelope(const TextureGrainParams& params, const Rect& drawRect,
                           const Matrix* uvMatrix, TextureGrainDisplacementBounds* envelope,
                           Rect* sourceRect, Rect* sampledSourceRect = nullptr) {
  if (envelope == nullptr || sourceRect == nullptr || drawRect.isEmpty()) {
    return false;
  }
  if (sampledSourceRect != nullptr) {
    *sampledSourceRect = Rect::MakeEmpty();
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
  auto localFrequencyX = params.frequencyX / sourcePixelsPerLayerUnit;
  auto localFrequencyY = params.frequencyY / sourcePixelsPerLayerUnit;
  if (!std::isfinite(params.radius)) {
    return false;
  }
  if (!std::isfinite(localFrequencyX) || !std::isfinite(localFrequencyY) ||
      !std::isfinite(params.centerInSourcePixels.x) ||
      !std::isfinite(params.centerInSourcePixels.y)) {
    return SetGlobalGrainEnvelope(params, sourcePixelsPerLayerUnit, envelope);
  }
  auto maxCoordinate =
      std::max({std::abs(sourceRect->left), std::abs(sourceRect->top), std::abs(sourceRect->right),
                std::abs(sourceRect->bottom), std::abs(params.centerInSourcePixels.x),
                std::abs(params.centerInSourcePixels.y)});
  auto coordinateJitter = 2.0f * maxCoordinate * std::numeric_limits<float>::epsilon();
  auto intervalSourceRect = *sourceRect;
  intervalSourceRect.outset(coordinateJitter, coordinateJitter);
  // Match the shader's uniform operation order: (source - center) * (frequency / density).
  auto noiseRect =
      Rect::MakeLTRB((intervalSourceRect.left - params.centerInSourcePixels.x) * localFrequencyX,
                     (intervalSourceRect.top - params.centerInSourcePixels.y) * localFrequencyY,
                     (intervalSourceRect.right - params.centerInSourcePixels.x) * localFrequencyX,
                     (intervalSourceRect.bottom - params.centerInSourcePixels.y) * localFrequencyY);
  if (!std::isfinite(noiseRect.left) || !std::isfinite(noiseRect.top) ||
      !std::isfinite(noiseRect.right) || !std::isfinite(noiseRect.bottom)) {
    return SetGlobalGrainEnvelope(params, sourcePixelsPerLayerUnit, envelope);
  }
  PointInterval noiseInterval = {};
  float weight = 1.0f;
  for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
    PointInterval octaveInterval = {};
    if (!ComputeGradientNoiseOctaveInterval(params, octave, noiseRect, &octaveInterval)) {
      noiseInterval = FullGradientNoiseInterval();
      break;
    }
    noiseInterval.x = AddIntervals(noiseInterval.x, ScaleInterval(octaveInterval.x, weight));
    noiseInterval.y = AddIntervals(noiseInterval.y, ScaleInterval(octaveInterval.y, weight));
    if (!std::isfinite(noiseInterval.x.low) || !std::isfinite(noiseInterval.x.high) ||
        !std::isfinite(noiseInterval.y.low) || !std::isfinite(noiseInterval.y.high)) {
      noiseInterval = FullGradientNoiseInterval();
      break;
    }
    weight *= TextureGrainPersistence;
  }
  noiseInterval.x = ClampInterval(noiseInterval.x, TextureGrainDisplacementScale);
  noiseInterval.y = ClampInterval(noiseInterval.y, TextureGrainDisplacementScale);
  auto radiusSource = params.radius * sourcePixelsPerLayerUnit;
  if (!std::isfinite(radiusSource)) {
    return false;
  }
  TextureGrainDisplacementBounds intervalEnvelope = {};
  auto displacementX = ScaleInterval(noiseInterval.x, radiusSource);
  auto displacementY = ScaleInterval(noiseInterval.y, radiusSource);
  auto roundingMargin = std::abs(radiusSource) * 4.0f * std::numeric_limits<float>::epsilon();
  intervalEnvelope.minDx = displacementX.low - roundingMargin;
  intervalEnvelope.maxDx = displacementX.high + roundingMargin;
  intervalEnvelope.minDy = displacementY.low - roundingMargin;
  intervalEnvelope.maxDy = displacementY.high + roundingMargin;
  *envelope = intervalEnvelope;

  // The interval bound is cheap but very loose when a tile covers only a small part of a noise
  // cell. Sample the same FBM and add a Lipschitz margin only when that margin can materially
  // tighten the window; low-zoom windows stay on the interval path.
  auto intervalSpan = std::max(intervalEnvelope.maxDx - intervalEnvelope.minDx,
                               intervalEnvelope.maxDy - intervalEnvelope.minDy);
  auto maximumDisplacement =
      std::abs(params.radius) * sourcePixelsPerLayerUnit * TextureGrainDisplacementScale;
  auto grid = MakeGrainSampleGrid(*sourceRect, localFrequencyX, localFrequencyY, radiusSource,
                                  params.centerInSourcePixels);
  TextureGrainDisplacementBounds sampledEnvelope = {};
  if (std::isfinite(grid.margin) && std::isfinite(maximumDisplacement) &&
      grid.margin < maximumDisplacement && 4.0f * grid.margin < intervalSpan &&
      SampleGrainEnvelope(params, *sourceRect, localFrequencyX, localFrequencyY, radiusSource, grid,
                          &sampledEnvelope, sampledSourceRect)) {
    auto sampledSpan = std::max(sampledEnvelope.maxDx - sampledEnvelope.minDx,
                                sampledEnvelope.maxDy - sampledEnvelope.minDy);
    if (sampledSpan < intervalSpan) {
      *envelope = sampledEnvelope;
    }
  }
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

float NormalizeSourceRasterScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f) {
    return 1.0f;
  }
  return std::min(scale, 1.0f);
}

bool AlignTextureGridCrop(Rect* crop, float requestedScale, const Point& center,
                          TextureSourceWindow* window) {
  auto alignAxis = [](float low, float high, float requestedScale, float center, float* alignedLow,
                      float* alignedHigh, int* count) {
    auto scale = NormalizeSourceRasterScale(requestedScale);
    double first = 0.0;
    double last = 0.0;
    if (FloatNearlyEqual(scale, 1.0f)) {
      first = std::floor(static_cast<double>(low));
      last = std::ceil(static_cast<double>(high));
    } else {
      // Anchor the grid at the layer center in source coordinates so all tiles at the same scale
      // share one source lattice, independent of their individual crop bounds.
      auto step = 1.0 / static_cast<double>(scale);
      auto boundary = static_cast<double>(center);
      first = std::floor((static_cast<double>(low) - boundary) / step);
      last = std::ceil((static_cast<double>(high) - boundary) / step);
    }
    if (last <= first) {
      last = first + 1.0;
    }
    if (!std::isfinite(first) || !std::isfinite(last) ||
        std::abs(first) > MaxSafeIntervalCellIndex || std::abs(last) > MaxSafeIntervalCellIndex ||
        last - first > static_cast<double>(std::numeric_limits<int>::max())) {
      return false;
    }
    auto firstIndex = static_cast<int64_t>(first);
    auto lastIndex = static_cast<int64_t>(last);
    if (FloatNearlyEqual(scale, 1.0f)) {
      *alignedLow = static_cast<float>(firstIndex);
      *alignedHigh = static_cast<float>(lastIndex);
    } else {
      auto step = 1.0 / static_cast<double>(scale);
      auto boundary = static_cast<double>(center);
      *alignedLow = static_cast<float>(boundary + static_cast<double>(firstIndex) * step);
      *alignedHigh = static_cast<float>(boundary + static_cast<double>(lastIndex) * step);
    }
    *count = static_cast<int>(lastIndex - firstIndex);
    return *count > 0 && std::isfinite(*alignedLow) && std::isfinite(*alignedHigh);
  };
  auto scale = NormalizeSourceRasterScale(requestedScale);
  if (crop == nullptr || window == nullptr ||
      !alignAxis(crop->left, crop->right, scale, center.x, &crop->left, &crop->right,
                 &window->rasterWidth) ||
      !alignAxis(crop->top, crop->bottom, scale, center.y, &crop->top, &crop->bottom,
                 &window->rasterHeight)) {
    return false;
  }
  window->scale = scale;
  window->sourceRect = *crop;
  window->sourceToTarget = Matrix::MakeScale(scale, scale);
  window->sourceToTarget.preTranslate(-crop->left, -crop->top);
  return true;
}

TextureSourceWindowStatus AlignTextureSourceWindow(const Rect& candidateRect, float scale,
                                                   const Point& center, const Rect& sourceBounds,
                                                   TextureSourceWindow* window) {
  if (window == nullptr) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto sourceRect = candidateRect;
  if (!sourceRect.intersect(sourceBounds)) {
    return TextureSourceWindowStatus::Empty;
  }
  if (!AlignTextureGridCrop(&sourceRect, scale, center, window)) {
    return TextureSourceWindowStatus::Invalid;
  }
  window->recordedRect = window->sourceRect;
  if (!window->recordedRect.intersect(sourceBounds)) {
    return TextureSourceWindowStatus::Empty;
  }
  return TextureSourceWindowStatus::Success;
}

TextureSourceWindowStatus ComputeTextureSourceWindow(
    const TextureGrainParams& params, const Rect& drawRect, float scale, const Matrix* uvMatrix,
    const Rect& sourceBounds, int maximumTextureDimension, TextureSourceWindow* window) {
  if (window == nullptr || drawRect.isEmpty() || sourceBounds.isEmpty() ||
      maximumTextureDimension <= 0) {
    return TextureSourceWindowStatus::Invalid;
  }
  TextureGrainDisplacementBounds envelope = {};
  Rect drawSourceBounds = {};
  Rect sampledSourceRect = {};
  if (!EstimateGrainEnvelope(params, drawRect, uvMatrix, &envelope, &drawSourceBounds,
                             &sampledSourceRect)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto rasterScale = NormalizeSourceRasterScale(scale);
  auto margin = std::max(1.0f, 1.0f / rasterScale);
  auto minDx = envelope.minDx;
  auto maxDx = envelope.maxDx;
  auto minDy = envelope.minDy;
  auto maxDy = envelope.maxDy;
  if (params.preserveInputAlpha) {
    // The attenuated sample moves continuously between the original position and the full
    // displacement, so include both endpoints in the source window.
    minDx = std::min(minDx, 0.0f);
    maxDx = std::max(maxDx, 0.0f);
    minDy = std::min(minDy, 0.0f);
    maxDy = std::max(maxDy, 0.0f);
  }
  auto sourceRect = Rect::MakeLTRB(
      drawSourceBounds.left + minDx - margin, drawSourceBounds.top + minDy - margin,
      drawSourceBounds.right + maxDx + margin, drawSourceBounds.bottom + maxDy + margin);
  if (!std::isfinite(sourceRect.left) || !std::isfinite(sourceRect.top) ||
      !std::isfinite(sourceRect.right) || !std::isfinite(sourceRect.bottom)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto displacementWindow = TextureSourceWindow{};
  auto displacementStatus = AlignTextureSourceWindow(sourceRect, scale, params.centerInSourcePixels,
                                                     sourceBounds, &displacementWindow);

  auto sampledWindow = TextureSourceWindow{};
  auto sampledStatus = TextureSourceWindowStatus::Empty;
  if (!sampledSourceRect.isEmpty()) {
    auto sampledRect = sampledSourceRect;
    if (params.preserveInputAlpha) {
      // Unshifted and attenuated samples stay inside the convex hull of the draw rect and the
      // displaced samples.
      sampledRect.join(drawSourceBounds);
    }
    sampledRect = Rect::MakeLTRB(sampledRect.left - margin, sampledRect.top - margin,
                                 sampledRect.right + margin, sampledRect.bottom + margin);
    if (std::isfinite(sampledRect.left) && std::isfinite(sampledRect.top) &&
        std::isfinite(sampledRect.right) && std::isfinite(sampledRect.bottom)) {
      sampledStatus = AlignTextureSourceWindow(sampledRect, scale, params.centerInSourcePixels,
                                               sourceBounds, &sampledWindow);
    }
  }
  if (displacementStatus != TextureSourceWindowStatus::Success &&
      sampledStatus != TextureSourceWindowStatus::Success) {
    if (displacementStatus == TextureSourceWindowStatus::Invalid ||
        sampledStatus == TextureSourceWindowStatus::Invalid) {
      return TextureSourceWindowStatus::Invalid;
    }
    return TextureSourceWindowStatus::Empty;
  }

  auto isWithinLimit = [maximumTextureDimension](const TextureSourceWindow& candidate) {
    return candidate.rasterWidth <= maximumTextureDimension &&
           candidate.rasterHeight <= maximumTextureDimension;
  };
  const TextureSourceWindow* selected = nullptr;
  if (displacementStatus == TextureSourceWindowStatus::Success &&
      sampledStatus == TextureSourceWindowStatus::Success) {
    auto displacementFits = isWithinLimit(displacementWindow);
    auto sampledFits = isWithinLimit(sampledWindow);
    if (displacementFits != sampledFits) {
      selected = displacementFits ? &displacementWindow : &sampledWindow;
    } else {
      auto area = [](const TextureSourceWindow& candidate) {
        return static_cast<double>(candidate.rasterWidth) *
               static_cast<double>(candidate.rasterHeight);
      };
      selected =
          area(sampledWindow) < area(displacementWindow) ? &sampledWindow : &displacementWindow;
    }
  } else {
    selected = displacementStatus == TextureSourceWindowStatus::Success ? &displacementWindow
                                                                        : &sampledWindow;
  }
  *window = *selected;
  if (!isWithinLimit(*window)) {
    return TextureSourceWindowStatus::ExceedsLimit;
  }
  return TextureSourceWindowStatus::Success;
}

TextureSourceWindowStatus ComputeCachedTextureSourceWindow(
    const TextureGrainParams& params, const Rect& drawRect, float scale, const Matrix* uvMatrix,
    const Rect& sourceBounds, int maximumTextureDimension, const void* producer,
    const Image* source, FilterEvaluationContext* filterContext, TextureSourceWindow* window) {
  if (filterContext == nullptr || producer == nullptr || source == nullptr) {
    return ComputeTextureSourceWindow(params, drawRect, scale, uvMatrix, sourceBounds,
                                      maximumTextureDimension, window);
  }
  FilterWindowCacheKey key = {};
  key.producer = producer;
  key.source = source;
  key.rect = drawRect;
  if (uvMatrix != nullptr) {
    key.matrix = *uvMatrix;
  }
  key.scale = NormalizeSourceRasterScale(scale);
  key.maximumTextureDimension = maximumTextureDimension;
  if (const auto* cached = filterContext->findWindowPlan(key)) {
    if (const auto* plan = std::any_cast<TextureSourceWindowPlan>(cached)) {
      *window = plan->window;
      return plan->status;
    }
  }
  auto plan = TextureSourceWindowPlan{};
  plan.status = ComputeTextureSourceWindow(params, drawRect, scale, uvMatrix, sourceBounds,
                                           maximumTextureDimension, &plan.window);
  *window = plan.window;
  auto status = plan.status;
  filterContext->addWindowPlan(key, std::move(plan));
  return status;
}

void ReportTextureSourceWindowFailure(TextureSourceWindowStatus status, const Rect& drawRect,
                                      float scale, const TextureSourceWindow& window,
                                      int maximumTextureDimension,
                                      FilterEvaluationContext* filterContext) {
  char message[256] = {};
  if (status == TextureSourceWindowStatus::ExceedsLimit) {
    std::snprintf(message, sizeof(message),
                  "TextureImageFilter source window %dx%d exceeds GPU texture limit %d "
                  "(draw %.2fx%.2f, scale %.3f)",
                  window.rasterWidth, window.rasterHeight, maximumTextureDimension,
                  drawRect.width(), drawRect.height(), scale);
  } else if (status == TextureSourceWindowStatus::Invalid) {
    std::snprintf(message, sizeof(message),
                  "TextureImageFilter cannot represent source window for draw %.2fx%.2f",
                  drawRect.width(), drawRect.height());
  }
  if (message[0] != '\0') {
    ReportFilterError(filterContext, message);
  }
}

struct FixedGridRaster {
  std::shared_ptr<RenderTargetProxy> target = nullptr;
  Matrix sourceToTarget = Matrix::I();
};

FixedGridRaster MakeFixedGridRaster(const std::shared_ptr<Image>& source, const FPArgs& args,
                                    const TextureSourceWindow& window, bool mipmapped) {
  FixedGridRaster result = {};
  if (source == nullptr || args.context == nullptr || window.rasterWidth <= 0 ||
      window.rasterHeight <= 0) {
    return result;
  }
  result.target = RenderTargetProxy::Make(args.context, window.rasterWidth, window.rasterHeight,
                                          source->isAlphaOnly(), 1, mipmapped, ImageOrigin::TopLeft,
                                          BackingFit::Exact);
  if (result.target == nullptr) {
    return result;
  }
  result.sourceToTarget = window.sourceToTarget;
  return result;
}

std::shared_ptr<TextureProxy> MakePictureTextureProxy(const std::shared_ptr<Image>& source,
                                                      const FPArgs& args,
                                                      const TextureSourceWindow& window,
                                                      const void* producer) {
  auto pictureImage = Types::Get(source.get()) == Types::ImageType::Picture
                          ? static_cast<PictureImage*>(source.get())
                          : nullptr;
  if (pictureImage == nullptr) {
    return nullptr;
  }
  auto context = args.filterContext;
  FilterWindowKey key = {};
  if (context != nullptr) {
    key = MakeTextureWindowKey(producer, source, window, false, FilterMode::Nearest,
                               args.renderFlags);
    auto cached = context->findTexture(key);
    if (cached != nullptr) {
      return cached;
    }
  }
  auto raster = MakeFixedGridRaster(source, args, window, false);
  if (raster.target == nullptr) {
    return nullptr;
  }
  // The target texel centers and the source lattice use this single affine transform. The clip
  // only removes content outside the real input image; the target's transparent margin remains
  // part of the lattice. Rounding the clip outward preserves partially covered edge texels.
  auto clipRect = raster.sourceToTarget.mapRect(window.recordedRect);
  clipRect.roundOut();
  ClipStack clip = {};
  clip.clipRect(clipRect, Matrix::I(), false);
  RenderContext renderContext(raster.target, args.renderFlags, true, nullptr, source->colorSpace(),
                              context);
  Matrix totalMatrix = raster.sourceToTarget;
  if (pictureImage->matrix != nullptr) {
    totalMatrix.preConcat(*pictureImage->matrix);
  }
  renderContext.drawPicture(pictureImage->picture, totalMatrix, clip);
  renderContext.flush();
  if (context != nullptr && context->hasError()) {
    return nullptr;
  }
  auto textureProxy = raster.target->asTextureProxy();
  if (context != nullptr) {
    context->addTexture(key, textureProxy);
  }
  return textureProxy;
}

bool IsPlanarYUVTexture(const std::shared_ptr<Image>& source) {
  if (source == nullptr || Types::Get(source.get()) != Types::ImageType::Texture) {
    return false;
  }
  auto textureImage = static_cast<TextureImage*>(source.get());
  auto textureProxy = textureImage->getTextureProxy();
  auto textureView = textureProxy == nullptr ? nullptr : textureProxy->getTextureView();
  return textureView != nullptr && textureView->isYUV();
}

std::shared_ptr<TextureProxy> MakeFixedGridTextureProxy(const std::shared_ptr<Image>& source,
                                                        const FPArgs& args,
                                                        const SamplingOptions& sampling,
                                                        const TextureSourceWindow& window,
                                                        const void* producer) {
  auto mipmapped = source->hasMipmaps() && sampling.mipmapMode != MipmapMode::None;
  auto copyFilterMode =
      FloatNearlyEqual(window.scale, 1.0f) ? FilterMode::Nearest : sampling.minFilterMode;
  auto context = args.filterContext;
  FilterWindowKey key = {};
  if (context != nullptr) {
    key =
        MakeTextureWindowKey(producer, source, window, mipmapped, copyFilterMode, args.renderFlags);
    auto cached = context->findTexture(key);
    if (cached != nullptr) {
      return cached;
    }
  }
  auto raster = MakeFixedGridRaster(source, args, window, mipmapped);
  if (raster.target == nullptr) {
    return nullptr;
  }
  auto copySampling = SamplingOptions(copyFilterMode, MipmapMode::None);
  auto targetBounds = Rect::MakeWH(raster.target->width(), raster.target->height());
  // The target is cleared to transparent and the draw is clipped to the real source domain.
  auto clipRect = raster.sourceToTarget.mapRect(window.recordedRect);
  clipRect.roundOut();
  if (!clipRect.intersect(targetBounds)) {
    return nullptr;
  }
  ClipStack clip = {};
  clip.clipRect(clipRect, Matrix::I(), false);
  RenderContext renderContext(raster.target, args.renderFlags, true, nullptr, source->colorSpace(),
                              context);
  // Keep antialiasing at fractional source edges, matching normal Image drawing.
  Brush brush = {{}, BlendMode::Src};
  renderContext.drawImage(source, copySampling, raster.sourceToTarget, clip, brush);
  renderContext.flush();
  if (context != nullptr && context->hasError()) {
    return nullptr;
  }
  auto textureProxy = raster.target->asTextureProxy();
  if (context != nullptr) {
    context->addTexture(key, textureProxy);
  }
  return textureProxy;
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
  auto scale = std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  auto result = ImageFilter::lockTextureProxy(std::move(source), renderBounds, args);
  if (result == nullptr) {
    char message[192] = {};
    std::snprintf(message, sizeof(message),
                  "TextureImageFilter failed to render filtered texture %.2fx%.2f at scale %.3f",
                  renderBounds.width(), renderBounds.height(), scale);
    ReportFilterError(args.filterContext, message);
  }
  return result;
}

PlacementPtr<FragmentProcessor> TextureImageFilter::asFragmentProcessor(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  if (source == nullptr || args.context == nullptr) {
    return nullptr;
  }
  if (args.filterContext != nullptr && args.filterContext->hasError()) {
    return nullptr;
  }
  auto sourceType = Types::Get(source.get());
  const auto* noiseImage = sourceType == Types::ImageType::NoiseFilter
                               ? static_cast<const NoiseFilterImage*>(source.get())
                               : nullptr;
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  if (params.preserveInputAlpha && source->isAlphaOnly()) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }
  if (args.drawRect.isEmpty()) {
    return nullptr;
  }
  auto mappedDrawRect = args.drawRect;
  if (uvMatrix != nullptr) {
    mappedDrawRect = uvMatrix->mapRect(mappedDrawRect);
  }
  if (IsTextureGrainIdentity(params, mappedDrawRect)) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }

  auto effectiveArgs = args;
  auto scale = std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  auto samplingArgs = SamplingArgs(TileMode::Decal, TileMode::Decal, sampling, constraint);
  auto allocator = args.context->drawingAllocator();
  auto makeOriginalSourceFragment = [&]() {
    auto fragment = FragmentProcessor::Make(source, effectiveArgs, sampling, constraint, uvMatrix);
    return fragment != nullptr ? std::move(fragment) : PlacementPtr<FragmentProcessor>(nullptr);
  };
  auto finishProcessor = [&](PlacementPtr<FragmentProcessor> displacedSourceFragment,
                             PlacementPtr<FragmentProcessor> unshiftedSourceFragment,
                             PlacementPtr<FragmentProcessor> attenuatedSourceFragment)
      -> PlacementPtr<FragmentProcessor> {
    auto noiseShader = TextureGrainNoiseShader::Make(params);
    auto noiseFragment = noiseShader == nullptr
                             ? PlacementPtr<FragmentProcessor>(nullptr)
                             : FragmentProcessor::Make(noiseShader, effectiveArgs, uvMatrix);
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
  if (sourceFitsTextureLimit && source->isTextureBacked() && !IsPlanarYUVTexture(source)) {
    auto displacedSourceFragment =
        FragmentProcessor::Make(source, effectiveArgs, samplingArgs, uvMatrix);
    // Texture proxies may still be lazy here. Planar YUV was rejected above because Tiled
    // sampling cannot represent Decal reads through a planar texture view.
    if (displacedSourceFragment != nullptr && displacedSourceFragment->numCoordTransforms() == 1) {
      PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
      PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
      if (params.preserveInputAlpha) {
        unshiftedSourceFragment = makeOriginalSourceFragment();
        attenuatedSourceFragment =
            FragmentProcessor::Make(source, effectiveArgs, samplingArgs, uvMatrix);
      }
      auto result =
          finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                          std::move(attenuatedSourceFragment));
      if (result != nullptr && (args.filterContext == nullptr || !args.filterContext->hasError())) {
        return result;
      }
    }
  }

  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height()));
  TextureSourceWindow window = {};
  auto windowRect = args.materializationRect.isEmpty() ? args.drawRect : args.materializationRect;
  auto status = ComputeCachedTextureSourceWindow(params, windowRect, scale, uvMatrix, sourceBounds,
                                                 maximumTextureDimension, this, source.get(),
                                                 args.filterContext, &window);
  if (status != TextureSourceWindowStatus::Success && windowRect != args.drawRect) {
    // The shared group window is optional. Keep the per-tile sampling window when it cannot be
    // represented or would exceed the device limit.
    if (args.filterContext != nullptr) {
      args.filterContext->markFallback();
    }
    windowRect = args.drawRect;
    effectiveArgs.materializationRect = {};
    status = ComputeCachedTextureSourceWindow(params, windowRect, scale, uvMatrix, sourceBounds,
                                              maximumTextureDimension, this, source.get(),
                                              args.filterContext, &window);
  }
  if (status != TextureSourceWindowStatus::Success) {
    if (status != TextureSourceWindowStatus::Empty) {
      ReportTextureSourceWindowFailure(status, windowRect, scale, window, maximumTextureDimension,
                                       args.filterContext);
    }
    return nullptr;
  }

  // Fold an upstream pixel-local overlay composite into the Texture sampling shader. The raw
  // source still needs the same fixed-grid window, but the overlay is evaluated only at the output
  // samples instead of being rasterized over the entire reverse-expanded window first.
  NoiseCompositeSource compositeSource = {};
  bool canFuseComposite =
      noiseImage != nullptr && noiseImage->getNoiseCompositeSource(&compositeSource);
  if (canFuseComposite) {
    auto outputSourceRect = windowRect;
    if (uvMatrix != nullptr) {
      outputSourceRect = uvMatrix->mapRect(outputSourceRect);
    }
    auto outputArea = static_cast<double>(std::max(0.0f, outputSourceRect.width())) *
                      static_cast<double>(std::max(0.0f, outputSourceRect.height()));
    auto windowArea =
        static_cast<double>(window.rasterWidth) * static_cast<double>(window.rasterHeight);
    // Clip-on evaluates the composite at the unshifted, displaced, and attenuated samples, three
    // times per output pixel. The precomputed path evaluates it once per source-window pixel, so a
    // single draw fuses only when the reverse-expanded window is larger than the work it replaces.
    // Shared tile groups evaluate the same materializationRect, so this decision is uniform for
    // every tile in the group. Nearest sampling keeps the precomputed path because evaluating the
    // overlay after resampling would disagree with texel-snapped sampling.
    bool supportsFusionSampling = sampling.minFilterMode == FilterMode::Linear &&
                                  sampling.magFilterMode == FilterMode::Linear;
    bool savesCompositeWork =
        supportsFusionSampling && outputArea > 0.0 &&
        (params.preserveInputAlpha ? windowArea > ClipOnCompositeSampleCount * outputArea
                                   : windowArea >= outputArea);
    canFuseComposite = compositeSource.isValid() && compositeSource.blendMode != BlendMode::Clear &&
                       compositeSource.blendMode != BlendMode::Dst && !source->isAlphaOnly() &&
                       !source->hasMipmaps() &&
                       compositeSource.source->width() == source->width() &&
                       compositeSource.source->height() == source->height() &&
                       FloatNearlyEqual(window.scale, 1.0f) &&
                       (uvMatrix == nullptr || !uvMatrix->hasPerspective()) && savesCompositeWork;
  }
  if (canFuseComposite) {
    std::shared_ptr<TextureProxy> rawSourceProxy = nullptr;
    if (Types::Get(compositeSource.source.get()) == Types::ImageType::Picture) {
      rawSourceProxy = MakePictureTextureProxy(compositeSource.source, args, window, this);
    } else {
      rawSourceProxy =
          MakeFixedGridTextureProxy(compositeSource.source, args, sampling, window, this);
    }
    if (rawSourceProxy != nullptr) {
      auto rawSourceToTarget = window.sourceToTarget;
      if (uvMatrix != nullptr) {
        rawSourceToTarget.preConcat(*uvMatrix);
      }
      auto makeOverlayFragment = [&]() {
        return FragmentProcessor::Make(compositeSource.noiseOverlayShader, effectiveArgs, uvMatrix);
      };
      auto makeOffsettableSource = [&]() -> PlacementPtr<FragmentProcessor> {
        auto rawFragment =
            TiledTextureEffect::Make(allocator, rawSourceProxy, samplingArgs, &rawSourceToTarget,
                                     compositeSource.source->isAlphaOnly());
        auto overlayFragment = makeOverlayFragment();
        if (rawFragment == nullptr || overlayFragment == nullptr) {
          return nullptr;
        }
        CoordTransform outerTransform(rawSourceToTarget, rawSourceProxy.get());
        return OverlayCompositeFragmentProcessor::Make(allocator, std::move(rawFragment),
                                                       std::move(overlayFragment),
                                                       compositeSource.blendMode, &outerTransform);
      };
      auto displacedSourceFragment = makeOffsettableSource();
      PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
      PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
      if (displacedSourceFragment != nullptr && params.preserveInputAlpha) {
        bool reusesRawWindowForOriginalSampling = CoversWholeSourceWindow(window);
        auto rawFragment =
            reusesRawWindowForOriginalSampling
                ? TiledTextureEffect::Make(
                      allocator, rawSourceProxy,
                      SamplingArgs(TileMode::Clamp, TileMode::Clamp, sampling, constraint),
                      &rawSourceToTarget, compositeSource.source->isAlphaOnly())
                : FragmentProcessor::Make(compositeSource.source, effectiveArgs, sampling,
                                          constraint, uvMatrix);
        auto overlayFragment = makeOverlayFragment();
        if (rawFragment != nullptr && overlayFragment != nullptr) {
          unshiftedSourceFragment = OverlayCompositeFragmentProcessor::Make(
              allocator, std::move(rawFragment), std::move(overlayFragment),
              compositeSource.blendMode);
        }
        attenuatedSourceFragment = makeOffsettableSource();
      }
      if (displacedSourceFragment != nullptr &&
          (!params.preserveInputAlpha ||
           (unshiftedSourceFragment != nullptr && attenuatedSourceFragment != nullptr))) {
        auto result =
            finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                            std::move(attenuatedSourceFragment));
        if (result != nullptr &&
            (args.filterContext == nullptr || !args.filterContext->hasError())) {
          return result;
        }
      }
    }
    if (args.filterContext != nullptr && args.filterContext->hasError()) {
      return nullptr;
    }
  }

  std::shared_ptr<TextureProxy> sourceProxy = nullptr;
  bool reusesWindowForOriginalSampling = false;
  if (args.filterContext != nullptr && CoversWholeSourceWindow(window) && !source->hasMipmaps()) {
    if (sourceType == Types::ImageType::Rasterized) {
      auto* rasterized = static_cast<const RasterizedImage*>(source.get());
      if (rasterized->isWindowSamplingInvariant()) {
        sourceProxy = rasterized->lockTextureProxyForWindow(window.sourceRect, args);
      }
    } else if (noiseImage != nullptr) {
      if (noiseImage->isWindowSamplingInvariant()) {
        sourceProxy = noiseImage->lockTextureProxyForWindow(window.sourceRect, args);
      }
    }
    if (args.filterContext->hasError()) {
      return nullptr;
    }
    if (sourceProxy != nullptr) {
      reusesWindowForOriginalSampling = true;
    }
  }
  if (sourceProxy == nullptr && sourceType == Types::ImageType::Picture) {
    sourceProxy = MakePictureTextureProxy(source, args, window, this);
  } else if (sourceProxy == nullptr) {
    sourceProxy = MakeFixedGridTextureProxy(source, args, sampling, window, this);
  }
  if (sourceProxy == nullptr) {
    if (args.filterContext == nullptr || !args.filterContext->hasError()) {
      ReportFilterError(args.filterContext,
                        "TextureImageFilter failed to create its source window.");
    }
    return nullptr;
  }
  auto makeProxyFragment = [&]() {
    auto sourceToTarget = window.sourceToTarget;
    if (uvMatrix != nullptr) {
      sourceToTarget.preConcat(*uvMatrix);
    }
    return TiledTextureEffect::Make(allocator, sourceProxy, samplingArgs, &sourceToTarget,
                                    source->isAlphaOnly());
  };
  auto displacedSourceFragment = makeProxyFragment();
  if (displacedSourceFragment == nullptr) {
    return nullptr;
  }
  PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
  PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
  if (params.preserveInputAlpha) {
    if (reusesWindowForOriginalSampling) {
      auto originalSamplingArgs =
          SamplingArgs(TileMode::Clamp, TileMode::Clamp, sampling, constraint);
      auto originalToTarget = window.sourceToTarget;
      if (uvMatrix != nullptr) {
        originalToTarget.preConcat(*uvMatrix);
      }
      unshiftedSourceFragment = TiledTextureEffect::Make(
          allocator, sourceProxy, originalSamplingArgs, &originalToTarget, source->isAlphaOnly());
    } else {
      unshiftedSourceFragment = makeOriginalSourceFragment();
    }
    attenuatedSourceFragment = makeProxyFragment();
    if (unshiftedSourceFragment == nullptr || attenuatedSourceFragment == nullptr) {
      ReportFilterError(args.filterContext,
                        "TextureImageFilter could not sample the original source alpha.");
      return nullptr;
    }
  }
  auto result =
      finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                      std::move(attenuatedSourceFragment));
  if (args.filterContext != nullptr && args.filterContext->hasError()) {
    return nullptr;
  }
  return result;
}

}  // namespace tgfx
