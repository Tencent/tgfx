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
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include "core/ClipStack.h"
#include "core/filters/ComposeImageFilter.h"
#include "core/images/PictureImage.h"
#include "core/images/TextureImage.h"
#include "core/shaders/TextureGrainNoiseShader.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TextureGrainNoise.h"
#include "core/utils/Types.h"
#include "gpu/RenderContext.h"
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
// Beyond this range double cannot represent every integer cell index exactly.
constexpr double MaxSafeIntervalCellIndex = 9.0e15;
// Adaptive Bernstein bounds are the single refined window estimator. The root-cell gate avoids
// enumerating large spans; refinement then caps leaves and cumulative cell evaluations. Windows
// over the root-cell budget fall back to the global displacement bound.
constexpr int MaxAdaptiveGrainRootCells = 256;
constexpr int MaxAdaptiveGrainLeaves = 16;
constexpr int MaxAdaptiveGrainCellEvaluations = 2048;
constexpr size_t AdaptiveGrainOctaveCount = static_cast<size_t>(TextureGrainOctaveCount);
constexpr float AdaptiveGrainRoundingMargin = 2.0e-4f;
constexpr float AdaptiveSourceRoundingMargin = 0.02f;
// The global displacement bound below is safe only while the normalized FBM magnitude stays within
// TextureGrainDisplacementScale.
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

struct TextureGrainGradient {
  Point x = Point::Zero();
  Point y = Point::Zero();
};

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

using GrainBernstein5 = std::array<float, 5>;

// Degree-4 Bernstein coefficients for the smoothstep weights and their weighted offsets. The noise
// is a convex blend of the four corner dot products, so its Bernstein control net bounds the
// continuous FBM range without treating u and smoothstep(u) as independent interval variables.
// Weight0/1 represent 1-smoothstep(t) and smoothstep(t); WeightedOffset0/1 represent
// t*(1-smoothstep(t)) and (t-1)*smoothstep(t).
constexpr GrainBernstein5 GrainWeight0 = {1.0f, 1.0f, 0.5f, 0.0f, 0.0f};
constexpr GrainBernstein5 GrainWeight1 = {0.0f, 0.0f, 0.5f, 1.0f, 1.0f};
constexpr GrainBernstein5 GrainWeightedOffset0 = {0.0f, 0.25f, 0.5f, 0.0f, 0.0f};
constexpr GrainBernstein5 GrainWeightedOffset1 = {0.0f, 0.0f, -0.5f, -0.25f, 0.0f};

float EvaluateBernstein5(const GrainBernstein5& coefficients, float t) {
  auto work = coefficients;
  for (size_t level = 1; level <= 4; ++level) {
    for (size_t i = 0; i <= 4 - level; ++i) {
      work[i] = work[i] + (work[i + 1] - work[i]) * t;
    }
  }
  return work[0];
}

void SplitBernstein5(const GrainBernstein5& coefficients, float t, GrainBernstein5* left,
                     GrainBernstein5* right) {
  auto work = coefficients;
  left->fill(0.0f);
  right->fill(0.0f);
  (*left)[0] = work[0];
  (*right)[4] = work[4];
  for (size_t level = 1; level <= 4; ++level) {
    for (size_t i = 0; i <= 4 - level; ++i) {
      work[i] = work[i] + (work[i + 1] - work[i]) * t;
    }
    (*left)[level] = work[0];
    (*right)[4 - level] = work[4 - level];
  }
}

GrainBernstein5 RestrictBernstein5(const GrainBernstein5& coefficients, float low, float high) {
  low = std::clamp(low, 0.0f, 1.0f);
  high = std::clamp(high, 0.0f, 1.0f);
  if (low > high) {
    std::swap(low, high);
  }
  if (high - low <= 1e-7f) {
    auto value = EvaluateBernstein5(coefficients, 0.5f * (low + high));
    GrainBernstein5 constant = {};
    constant.fill(value);
    return constant;
  }
  if (low <= 0.0f && high >= 1.0f) {
    return coefficients;
  }
  auto current = coefficients;
  if (low > 0.0f) {
    GrainBernstein5 left = {};
    GrainBernstein5 right = {};
    SplitBernstein5(current, low, &left, &right);
    current = right;
  }
  if (high < 1.0f) {
    auto t = std::clamp((high - low) / (1.0f - low), 0.0f, 1.0f);
    GrainBernstein5 left = {};
    GrainBernstein5 right = {};
    SplitBernstein5(current, t, &left, &right);
    current = left;
  }
  return current;
}

bool ComputeGrainCellBounds(const TextureGrainGradient& g00, const TextureGrainGradient& g10,
                            const TextureGrainGradient& g01, const TextureGrainGradient& g11,
                            float u0, float u1, float v0, float v1, Point* minimum,
                            Point* maximum) {
  if (minimum == nullptr || maximum == nullptr) {
    return false;
  }
  auto ux0 = RestrictBernstein5(GrainWeightedOffset0, u0, u1);
  auto ux1 = RestrictBernstein5(GrainWeightedOffset1, u0, u1);
  auto wu0 = RestrictBernstein5(GrainWeight0, u0, u1);
  auto wu1 = RestrictBernstein5(GrainWeight1, u0, u1);
  auto vw0 = RestrictBernstein5(GrainWeight0, v0, v1);
  auto vw1 = RestrictBernstein5(GrainWeight1, v0, v1);
  auto vy0 = RestrictBernstein5(GrainWeightedOffset0, v0, v1);
  auto vy1 = RestrictBernstein5(GrainWeightedOffset1, v0, v1);

  // Corner order is (0,0), (1,0), (0,1), (1,1), matching g00, g10, g01, g11.
  const std::array<const TextureGrainGradient*, 4> gradients = {&g00, &g10, &g01, &g11};
  float aX[2][5] = {};
  float bX[2][5] = {};
  float aY[2][5] = {};
  float bY[2][5] = {};
  for (size_t j = 0; j < 2; ++j) {
    const auto& vw = j == 0 ? vw0 : vw1;
    const auto& vy = j == 0 ? vy0 : vy1;
    for (size_t i = 0; i < 2; ++i) {
      const auto& gradient = *gradients[j * 2 + i];
      for (size_t s = 0; s < 5; ++s) {
        aX[i][s] += gradient.x.x * vw[s];
        bX[i][s] += gradient.x.y * vy[s];
        aY[i][s] += gradient.y.x * vw[s];
        bY[i][s] += gradient.y.y * vy[s];
      }
    }
  }

  auto minX = std::numeric_limits<float>::infinity();
  auto maxX = -std::numeric_limits<float>::infinity();
  auto minY = std::numeric_limits<float>::infinity();
  auto maxY = -std::numeric_limits<float>::infinity();
  for (size_t r = 0; r < 5; ++r) {
    for (size_t s = 0; s < 5; ++s) {
      float valueX = 0.0f;
      float valueY = 0.0f;
      for (size_t i = 0; i < 2; ++i) {
        const auto& ux = i == 0 ? ux0 : ux1;
        const auto& wu = i == 0 ? wu0 : wu1;
        valueX += ux[r] * aX[i][s] + wu[r] * bX[i][s];
        valueY += ux[r] * aY[i][s] + wu[r] * bY[i][s];
      }
      minX = std::min(minX, valueX);
      maxX = std::max(maxX, valueX);
      minY = std::min(minY, valueY);
      maxY = std::max(maxY, valueY);
    }
  }
  minX -= AdaptiveGrainRoundingMargin;
  maxX += AdaptiveGrainRoundingMargin;
  minY -= AdaptiveGrainRoundingMargin;
  maxY += AdaptiveGrainRoundingMargin;
  if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) ||
      !std::isfinite(maxY)) {
    return false;
  }
  *minimum = Point::Make(minX, minY);
  *maximum = Point::Make(maxX, maxY);
  return true;
}

struct GrainCellRange {
  double left = 0.0;
  double top = 0.0;
  double right = 0.0;
  double bottom = 0.0;
  int64_t startX = 0;
  int64_t endX = 0;
  int64_t startY = 0;
  int64_t endY = 0;
  int64_t cellCount = 0;
};

bool GetGrainCellRange(const Rect& sourceRect, const Point& center, float localFrequencyX,
                       float localFrequencyY, float scale, float coordinateJitter,
                       GrainCellRange* range) {
  if (range == nullptr || !std::isfinite(scale) || scale <= 0.0f ||
      !std::isfinite(coordinateJitter) || coordinateJitter < 0.0f ||
      !std::isfinite(localFrequencyX) || !std::isfinite(localFrequencyY)) {
    return false;
  }
  auto padded = sourceRect.makeOutset(coordinateJitter, coordinateJitter);
  auto left = (static_cast<double>(padded.left) - center.x) * localFrequencyX * scale;
  auto right = (static_cast<double>(padded.right) - center.x) * localFrequencyX * scale;
  auto top = (static_cast<double>(padded.top) - center.y) * localFrequencyY * scale;
  auto bottom = (static_cast<double>(padded.bottom) - center.y) * localFrequencyY * scale;
  if (left > right) {
    std::swap(left, right);
  }
  if (top > bottom) {
    std::swap(top, bottom);
  }
  if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(top) ||
      !std::isfinite(bottom)) {
    return false;
  }
  // Cover float rounding of the shader coordinate expression and of the cell intersection.
  auto maxNoise = std::max({std::abs(left), std::abs(right), std::abs(top), std::abs(bottom)});
  auto noiseJitter = 4.0 * maxNoise * std::numeric_limits<float>::epsilon() + 1.0e-6;
  if (!std::isfinite(noiseJitter)) {
    return false;
  }
  left -= noiseJitter;
  right += noiseJitter;
  top -= noiseJitter;
  bottom += noiseJitter;
  auto startX = std::floor(left);
  auto endX = std::ceil(right);
  auto startY = std::floor(top);
  auto endY = std::ceil(bottom);
  if (endX <= startX) {
    endX = startX + 1.0;
  }
  if (endY <= startY) {
    endY = startY + 1.0;
  }
  if (!std::isfinite(startX) || !std::isfinite(endX) || !std::isfinite(startY) ||
      !std::isfinite(endY) || std::abs(startX) > MaxSafeIntervalCellIndex ||
      std::abs(endX) > MaxSafeIntervalCellIndex || std::abs(startY) > MaxSafeIntervalCellIndex ||
      std::abs(endY) > MaxSafeIntervalCellIndex) {
    return false;
  }
  auto countX = static_cast<int64_t>(endX - startX);
  auto countY = static_cast<int64_t>(endY - startY);
  if (countX <= 0 || countY <= 0) {
    return false;
  }
  int64_t cellCount = MaxAdaptiveGrainCellEvaluations + 1;
  if (countX <= MaxAdaptiveGrainCellEvaluations && countY <= MaxAdaptiveGrainCellEvaluations &&
      countX <= MaxAdaptiveGrainCellEvaluations / countY) {
    cellCount = countX * countY;
  }
  range->left = left;
  range->top = top;
  range->right = right;
  range->bottom = bottom;
  range->startX = static_cast<int64_t>(startX);
  range->endX = static_cast<int64_t>(endX);
  range->startY = static_cast<int64_t>(startY);
  range->endY = static_cast<int64_t>(endY);
  range->cellCount = cellCount;
  return true;
}

bool CountGrainNodeCells(const Rect& nodeRect, const Point& center, float localFrequencyX,
                         float localFrequencyY,
                         const std::array<float, AdaptiveGrainOctaveCount>& scales,
                         float coordinateJitter, int64_t limit, int64_t* count) {
  if (count == nullptr || limit < 0) {
    return false;
  }
  int64_t total = 0;
  for (size_t octave = 0; octave < AdaptiveGrainOctaveCount; ++octave) {
    GrainCellRange range = {};
    if (!GetGrainCellRange(nodeRect, center, localFrequencyX, localFrequencyY, scales[octave],
                           coordinateJitter, &range)) {
      return false;
    }
    if (range.cellCount > limit - total) {
      *count = limit + 1;
      return true;
    }
    total += range.cellCount;
  }
  *count = total;
  return true;
}

struct GrainNodeBounds {
  TextureGrainDisplacementBounds displacement = {};
  Rect sampledRect = {};
  double priority = 0.0;
};

bool ComputeGrainNodeBounds(const TextureGrainParams& params, const Rect& nodeRect,
                            const std::array<float, AdaptiveGrainOctaveCount>& scales,
                            const std::array<float, AdaptiveGrainOctaveCount>& weights,
                            const std::array<Point, AdaptiveGrainOctaveCount>& seedOffsets,
                            float localFrequencyX, float localFrequencyY, float radiusSource,
                            float coordinateJitter, GrainNodeBounds* result) {
  if (result == nullptr || nodeRect.isEmpty() || !std::isfinite(radiusSource)) {
    return false;
  }
  float minDx = 0.0f;
  float maxDx = 0.0f;
  float minDy = 0.0f;
  float maxDy = 0.0f;
  for (size_t octave = 0; octave < AdaptiveGrainOctaveCount; ++octave) {
    GrainCellRange range = {};
    if (!GetGrainCellRange(nodeRect, params.centerInSourcePixels, localFrequencyX, localFrequencyY,
                           scales[octave], coordinateJitter, &range) ||
        range.cellCount > MaxAdaptiveGrainCellEvaluations) {
      return false;
    }
    auto octaveMinX = std::numeric_limits<float>::infinity();
    auto octaveMaxX = -std::numeric_limits<float>::infinity();
    auto octaveMinY = std::numeric_limits<float>::infinity();
    auto octaveMaxY = -std::numeric_limits<float>::infinity();
    for (auto cellY = range.startY; cellY < range.endY; ++cellY) {
      auto cellTop = static_cast<double>(cellY);
      auto lowV = std::max(range.top, cellTop);
      auto highV = std::min(range.bottom, cellTop + 1.0);
      if (lowV > highV) {
        continue;
      }
      auto v0 = static_cast<float>(std::clamp(lowV - cellTop, 0.0, 1.0));
      auto v1 = static_cast<float>(std::clamp(highV - cellTop, 0.0, 1.0));
      if (v0 > v1) {
        std::swap(v0, v1);
      }
      for (auto cellX = range.startX; cellX < range.endX; ++cellX) {
        auto cellLeft = static_cast<double>(cellX);
        auto lowU = std::max(range.left, cellLeft);
        auto highU = std::min(range.right, cellLeft + 1.0);
        if (lowU > highU) {
          continue;
        }
        auto u0 = static_cast<float>(std::clamp(lowU - cellLeft, 0.0, 1.0));
        auto u1 = static_cast<float>(std::clamp(highU - cellLeft, 0.0, 1.0));
        if (u0 > u1) {
          std::swap(u0, u1);
        }
        auto g00 = GetGradient(cellX, cellY, seedOffsets[octave]);
        auto g10 = GetGradient(cellX + 1, cellY, seedOffsets[octave]);
        auto g01 = GetGradient(cellX, cellY + 1, seedOffsets[octave]);
        auto g11 = GetGradient(cellX + 1, cellY + 1, seedOffsets[octave]);
        Point cellMin = {};
        Point cellMax = {};
        if (!ComputeGrainCellBounds(g00, g10, g01, g11, u0, u1, v0, v1, &cellMin, &cellMax)) {
          return false;
        }
        octaveMinX = std::min(octaveMinX, cellMin.x);
        octaveMaxX = std::max(octaveMaxX, cellMax.x);
        octaveMinY = std::min(octaveMinY, cellMin.y);
        octaveMaxY = std::max(octaveMaxY, cellMax.y);
      }
    }
    if (!std::isfinite(octaveMinX) || !std::isfinite(octaveMaxX) || !std::isfinite(octaveMinY) ||
        !std::isfinite(octaveMaxY)) {
      return false;
    }
    auto octaveScale = weights[octave] * radiusSource;
    auto addScaled = [&](float low, float high, float* minValue, float* maxValue) {
      auto first = low * octaveScale;
      auto second = high * octaveScale;
      *minValue += std::min(first, second);
      *maxValue += std::max(first, second);
    };
    addScaled(octaveMinX, octaveMaxX, &minDx, &maxDx);
    addScaled(octaveMinY, octaveMaxY, &minDy, &maxDy);
  }
  auto roundingMargin =
      std::max(AdaptiveSourceRoundingMargin,
               std::abs(radiusSource) * 4.0f * std::numeric_limits<float>::epsilon());
  minDx -= roundingMargin;
  maxDx += roundingMargin;
  minDy -= roundingMargin;
  maxDy += roundingMargin;
  if (!std::isfinite(minDx) || !std::isfinite(maxDx) || !std::isfinite(minDy) ||
      !std::isfinite(maxDy) || minDx > maxDx || minDy > maxDy) {
    return false;
  }
  auto sampledRect = Rect::MakeLTRB(nodeRect.left + minDx, nodeRect.top + minDy,
                                    nodeRect.right + maxDx, nodeRect.bottom + maxDy);
  if (!std::isfinite(sampledRect.left) || !std::isfinite(sampledRect.top) ||
      !std::isfinite(sampledRect.right) || !std::isfinite(sampledRect.bottom)) {
    return false;
  }
  result->displacement = {minDx, maxDx, minDy, maxDy};
  result->sampledRect = sampledRect;
  // Exclude fixed safety margins from the split score so a constant displacement can stop
  // refinement instead of always forcing all leaves.
  auto cellRoundingWidth =
      2.0f * AdaptiveGrainRoundingMargin * std::abs(radiusSource) * TextureGrainWeightSum();
  auto rawWidth = std::max(0.0f, (maxDx - minDx) - cellRoundingWidth - 2.0f * roundingMargin);
  auto rawHeight = std::max(0.0f, (maxDy - minDy) - cellRoundingWidth - 2.0f * roundingMargin);
  auto nodeWidth = std::max(0.0f, nodeRect.width());
  auto nodeHeight = std::max(0.0f, nodeRect.height());
  result->priority = static_cast<double>(rawWidth) * nodeHeight +
                     static_cast<double>(rawHeight) * nodeWidth +
                     static_cast<double>(rawWidth) * rawHeight;
  return true;
}

bool EstimateAdaptiveGrainEnvelope(const TextureGrainParams& params, const Rect& sourceRect,
                                   float localFrequencyX, float localFrequencyY, float radiusSource,
                                   float coordinateJitter,
                                   TextureGrainDisplacementBounds* sampledEnvelope,
                                   Rect* sampledSourceRect,
                                   TextureGrainEnvelopeStats* stats = nullptr) {
  if (stats != nullptr) {
    *stats = {};
  }
  if (sampledEnvelope == nullptr || sampledSourceRect == nullptr || sourceRect.isEmpty() ||
      !std::isfinite(radiusSource) || !std::isfinite(localFrequencyX) ||
      !std::isfinite(localFrequencyY) || !std::isfinite(coordinateJitter)) {
    return false;
  }
  std::array<float, AdaptiveGrainOctaveCount> scales = {};
  std::array<float, AdaptiveGrainOctaveCount> weights = {};
  std::array<Point, AdaptiveGrainOctaveCount> seedOffsets = {};
  auto scale = 1.0f;
  auto weight = 1.0f;
  for (size_t octave = 0; octave < AdaptiveGrainOctaveCount; ++octave) {
    scales[octave] = scale;
    weights[octave] = weight;
    seedOffsets[octave] = TextureGrainSeedOffset(params.seed, static_cast<int>(octave));
    scale *= TextureGrainOctaveScale;
    weight *= TextureGrainPersistence;
  }

  int64_t rootCells = 0;
  if (!CountGrainNodeCells(sourceRect, params.centerInSourcePixels, localFrequencyX,
                           localFrequencyY, scales, coordinateJitter,
                           MaxAdaptiveGrainCellEvaluations, &rootCells)) {
    return false;
  }
  if (stats != nullptr) {
    stats->rootCells = static_cast<int>(rootCells);
  }
  if (rootCells > MaxAdaptiveGrainRootCells) {
    return false;
  }
  auto evaluatedCells = rootCells;

  struct Node {
    Rect sourceRect = {};
    GrainNodeBounds bounds = {};
  };
  std::array<Node, MaxAdaptiveGrainLeaves> nodes = {};
  size_t nodeCount = 1;
  Node root = {};
  root.sourceRect = sourceRect;
  if (!ComputeGrainNodeBounds(params, sourceRect, scales, weights, seedOffsets, localFrequencyX,
                              localFrequencyY, radiusSource, coordinateJitter, &root.bounds)) {
    return false;
  }
  nodes[0] = root;

  const auto maxLeaves = static_cast<size_t>(MaxAdaptiveGrainLeaves);
  while (nodeCount < maxLeaves) {
    size_t bestIndex = 0;
    auto bestPriority = -1.0;
    for (size_t i = 0; i < nodeCount; ++i) {
      if (nodes[i].bounds.priority > bestPriority) {
        bestPriority = nodes[i].bounds.priority;
        bestIndex = i;
      }
    }
    if (bestPriority <= 0.0) {
      break;
    }
    auto nodeRect = nodes[bestIndex].sourceRect;
    auto splitX = std::abs(static_cast<double>(nodeRect.width()) * localFrequencyX) >=
                  std::abs(static_cast<double>(nodeRect.height()) * localFrequencyY);
    auto splitNode = [&](bool useX, Rect* first, Rect* second) {
      if (useX) {
        auto mid = nodeRect.left + 0.5f * nodeRect.width();
        if (mid <= nodeRect.left || mid >= nodeRect.right) {
          return false;
        }
        *first = Rect::MakeLTRB(nodeRect.left, nodeRect.top, mid, nodeRect.bottom);
        *second = Rect::MakeLTRB(mid, nodeRect.top, nodeRect.right, nodeRect.bottom);
      } else {
        auto mid = nodeRect.top + 0.5f * nodeRect.height();
        if (mid <= nodeRect.top || mid >= nodeRect.bottom) {
          return false;
        }
        *first = Rect::MakeLTRB(nodeRect.left, nodeRect.top, nodeRect.right, mid);
        *second = Rect::MakeLTRB(nodeRect.left, mid, nodeRect.right, nodeRect.bottom);
      }
      return true;
    };
    Rect firstRect = {};
    Rect secondRect = {};
    if (!splitNode(splitX, &firstRect, &secondRect) &&
        !splitNode(!splitX, &firstRect, &secondRect)) {
      nodes[bestIndex].bounds.priority = -1.0;
      continue;
    }
    auto remaining = static_cast<int64_t>(MaxAdaptiveGrainCellEvaluations) - evaluatedCells;
    int64_t firstCells = 0;
    int64_t secondCells = 0;
    if (!CountGrainNodeCells(firstRect, params.centerInSourcePixels, localFrequencyX,
                             localFrequencyY, scales, coordinateJitter, remaining, &firstCells)) {
      return false;
    }
    if (firstCells > remaining) {
      break;
    }
    if (!CountGrainNodeCells(secondRect, params.centerInSourcePixels, localFrequencyX,
                             localFrequencyY, scales, coordinateJitter, remaining - firstCells,
                             &secondCells)) {
      return false;
    }
    if (secondCells > remaining - firstCells) {
      break;
    }
    Node first = {};
    Node second = {};
    first.sourceRect = firstRect;
    second.sourceRect = secondRect;
    if (!ComputeGrainNodeBounds(params, firstRect, scales, weights, seedOffsets, localFrequencyX,
                                localFrequencyY, radiusSource, coordinateJitter, &first.bounds) ||
        !ComputeGrainNodeBounds(params, secondRect, scales, weights, seedOffsets, localFrequencyX,
                                localFrequencyY, radiusSource, coordinateJitter, &second.bounds)) {
      return false;
    }
    evaluatedCells += firstCells + secondCells;
    nodes[bestIndex] = first;
    nodes[nodeCount++] = second;
  }

  TextureGrainDisplacementBounds envelope = {
      std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
      std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
  Rect sampledRect = Rect::MakeEmpty();
  for (size_t i = 0; i < nodeCount; ++i) {
    const auto& node = nodes[i];
    envelope.minDx = std::min(envelope.minDx, node.bounds.displacement.minDx);
    envelope.maxDx = std::max(envelope.maxDx, node.bounds.displacement.maxDx);
    envelope.minDy = std::min(envelope.minDy, node.bounds.displacement.minDy);
    envelope.maxDy = std::max(envelope.maxDy, node.bounds.displacement.maxDy);
    sampledRect.join(node.bounds.sampledRect);
  }
  if (!std::isfinite(envelope.minDx) || !std::isfinite(envelope.maxDx) ||
      !std::isfinite(envelope.minDy) || !std::isfinite(envelope.maxDy) || sampledRect.isEmpty() ||
      !std::isfinite(sampledRect.left) || !std::isfinite(sampledRect.top) ||
      !std::isfinite(sampledRect.right) || !std::isfinite(sampledRect.bottom)) {
    return false;
  }
  if (stats != nullptr) {
    stats->evaluatedCells = static_cast<int>(evaluatedCells);
    stats->leaves = static_cast<int>(nodeCount);
  }
  *sampledEnvelope = envelope;
  *sampledSourceRect = sampledRect;
  return true;
}

bool SetGlobalGrainBounds(const TextureGrainParams& params, float sourcePixelsPerLayerUnit,
                          const Rect& drawSourceBounds, TextureGrainDisplacementBounds* envelope,
                          Rect* sourceWindow) {
  auto extent = std::abs(params.radius) * sourcePixelsPerLayerUnit * TextureGrainDisplacementScale;
  if (!std::isfinite(extent)) {
    return false;
  }
  if (envelope != nullptr) {
    *envelope = {-extent, extent, -extent, extent};
  }
  if (sourceWindow != nullptr) {
    *sourceWindow = drawSourceBounds.makeOutset(extent, extent);
    if (!std::isfinite(sourceWindow->left) || !std::isfinite(sourceWindow->top) ||
        !std::isfinite(sourceWindow->right) || !std::isfinite(sourceWindow->bottom)) {
      return false;
    }
  }
  return true;
}

bool EstimateGrainEnvelope(const TextureGrainParams& params, const Rect& drawRect,
                           const Matrix* uvMatrix, TextureGrainDisplacementBounds* envelope,
                           Rect* sourceRect, Rect* sourceWindow = nullptr,
                           TextureGrainEnvelopeStats* stats = nullptr) {
  if (stats != nullptr) {
    *stats = {};
  }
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
  auto radiusSource = params.radius * sourcePixelsPerLayerUnit;
  if (!std::isfinite(params.radius) || !std::isfinite(radiusSource)) {
    return false;
  }
  auto localFrequencyX = params.frequencyX / sourcePixelsPerLayerUnit;
  auto localFrequencyY = params.frequencyY / sourcePixelsPerLayerUnit;
  if (!std::isfinite(localFrequencyX) || !std::isfinite(localFrequencyY) ||
      !std::isfinite(params.centerInSourcePixels.x) ||
      !std::isfinite(params.centerInSourcePixels.y)) {
    if (!SetGlobalGrainBounds(params, sourcePixelsPerLayerUnit, *sourceRect, envelope,
                              sourceWindow)) {
      return false;
    }
    if (stats != nullptr) {
      stats->globalFallback = true;
    }
    return true;
  }
  if (radiusSource == 0.0f || (localFrequencyX == 0.0f && localFrequencyY == 0.0f)) {
    *envelope = {};
    if (sourceWindow != nullptr) {
      *sourceWindow = *sourceRect;
    }
    return true;
  }
  auto maxCoordinate =
      std::max({std::abs(sourceRect->left), std::abs(sourceRect->top), std::abs(sourceRect->right),
                std::abs(sourceRect->bottom), std::abs(params.centerInSourcePixels.x),
                std::abs(params.centerInSourcePixels.y)});
  auto coordinateJitter = 2.0f * maxCoordinate * std::numeric_limits<float>::epsilon();
  TextureGrainDisplacementBounds adaptiveEnvelope = {};
  Rect adaptiveSourceRect = {};
  if (EstimateAdaptiveGrainEnvelope(params, *sourceRect, localFrequencyX, localFrequencyY,
                                    radiusSource, coordinateJitter, &adaptiveEnvelope,
                                    &adaptiveSourceRect, stats)) {
    *envelope = adaptiveEnvelope;
    if (sourceWindow != nullptr) {
      *sourceWindow = adaptiveSourceRect;
    }
    return true;
  }
  if (!SetGlobalGrainBounds(params, sourcePixelsPerLayerUnit, *sourceRect, envelope,
                            sourceWindow)) {
    return false;
  }
  if (stats != nullptr) {
    stats->globalFallback = true;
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
  Rect sourceWindow = {};
  if (!EstimateGrainEnvelope(params, drawRect, uvMatrix, &envelope, &drawSourceBounds,
                             &sourceWindow)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto rasterScale = NormalizeSourceRasterScale(scale);
  auto margin = std::max(1.0f, 1.0f / rasterScale);
  if (params.preserveInputAlpha) {
    // Unshifted and attenuated samples stay inside the convex hull of the draw rect and the
    // displaced samples.
    sourceWindow.join(drawSourceBounds);
  }
  auto sourceRect = Rect::MakeLTRB(sourceWindow.left - margin, sourceWindow.top - margin,
                                   sourceWindow.right + margin, sourceWindow.bottom + margin);
  if (!std::isfinite(sourceRect.left) || !std::isfinite(sourceRect.top) ||
      !std::isfinite(sourceRect.right) || !std::isfinite(sourceRect.bottom)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto status = AlignTextureSourceWindow(sourceRect, scale, params.centerInSourcePixels,
                                         sourceBounds, window);
  if (status != TextureSourceWindowStatus::Success) {
    return status;
  }
  if (window->rasterWidth > maximumTextureDimension ||
      window->rasterHeight > maximumTextureDimension) {
    return TextureSourceWindowStatus::ExceedsLimit;
  }
  return TextureSourceWindowStatus::Success;
}

void ReportTextureSourceWindowFailure(TextureSourceWindowStatus status, const Rect& drawRect,
                                      float scale, const TextureSourceWindow& window,
                                      int maximumTextureDimension) {
  if (status == TextureSourceWindowStatus::ExceedsLimit) {
    LOGE(
        "TextureImageFilter source window %dx%d exceeds GPU texture limit %d "
        "(draw %.2fx%.2f, scale %.3f)",
        window.rasterWidth, window.rasterHeight, maximumTextureDimension, drawRect.width(),
        drawRect.height(), scale);
  } else if (status == TextureSourceWindowStatus::Invalid) {
    LOGE("TextureImageFilter cannot represent source window for draw %.2fx%.2f", drawRect.width(),
         drawRect.height());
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
                                                      const TextureSourceWindow& window) {
  auto pictureImage = Types::Get(source.get()) == Types::ImageType::Picture
                          ? static_cast<PictureImage*>(source.get())
                          : nullptr;
  if (pictureImage == nullptr) {
    return nullptr;
  }
  auto raster = MakeFixedGridRaster(source, args, window, false);
  if (raster.target == nullptr) {
    LOGE("TextureImageFilter failed to create picture window %dx%d", window.rasterWidth,
         window.rasterHeight);
    return nullptr;
  }
  // The target texel centers and the source lattice use this single affine transform. The clip
  // only removes content outside the real input image; the target's transparent margin remains
  // part of the lattice. Rounding the clip outward preserves partially covered edge texels.
  auto clipRect = raster.sourceToTarget.mapRect(window.recordedRect);
  clipRect.roundOut();
  ClipStack clip = {};
  clip.clipRect(clipRect, Matrix::I(), false);
  RenderContext renderContext(raster.target, args.renderFlags, true, nullptr, source->colorSpace());
  Matrix totalMatrix = raster.sourceToTarget;
  if (pictureImage->matrix != nullptr) {
    totalMatrix.preConcat(*pictureImage->matrix);
  }
  renderContext.drawPicture(pictureImage->picture, totalMatrix, clip);
  renderContext.flush();
  return raster.target->asTextureProxy();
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
                                                        const TextureSourceWindow& window) {
  auto mipmapped = source->hasMipmaps() && sampling.mipmapMode != MipmapMode::None;
  auto raster = MakeFixedGridRaster(source, args, window, mipmapped);
  if (raster.target == nullptr) {
    LOGE("TextureImageFilter failed to create source window %dx%d", window.rasterWidth,
         window.rasterHeight);
    return nullptr;
  }
  auto copyFilterMode =
      FloatNearlyEqual(window.scale, 1.0f) ? FilterMode::Nearest : sampling.minFilterMode;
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
  RenderContext renderContext(raster.target, args.renderFlags, true, nullptr, source->colorSpace());
  // Keep antialiasing at fractional source edges, matching normal Image drawing.
  Brush brush = {{}, BlendMode::Src};
  renderContext.drawImage(source, copySampling, raster.sourceToTarget, clip, brush);
  renderContext.flush();
  return raster.target->asTextureProxy();
}

}  // namespace

bool EstimateTextureGrainDisplacementBounds(const TextureGrainParams& params, const Rect& drawRect,
                                            const Matrix* uvMatrix,
                                            TextureGrainDisplacementBounds* bounds,
                                            TextureGrainEnvelopeStats* stats) {
  Rect sourceRect = {};
  return EstimateGrainEnvelope(params, drawRect, uvMatrix, bounds, &sourceRect, nullptr, stats);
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
  auto mappedDrawRect = args.drawRect;
  if (uvMatrix != nullptr) {
    mappedDrawRect = uvMatrix->mapRect(mappedDrawRect);
  }
  if (IsTextureGrainIdentity(params, mappedDrawRect)) {
    return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
  }

  auto scale = std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  auto samplingArgs = SamplingArgs(TileMode::Decal, TileMode::Decal, sampling, constraint);
  auto allocator = args.context->drawingAllocator();
  auto makeOriginalSourceFragment = [&]() {
    auto fragment = FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
    return fragment != nullptr ? std::move(fragment) : PlacementPtr<FragmentProcessor>(nullptr);
  };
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
  if (sourceFitsTextureLimit && source->isTextureBacked() && !IsPlanarYUVTexture(source)) {
    auto displacedSourceFragment = FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
    // Texture proxies may still be lazy here. Planar YUV was rejected above because Tiled
    // sampling cannot represent Decal reads through a planar texture view.
    if (displacedSourceFragment != nullptr && displacedSourceFragment->numCoordTransforms() == 1) {
      PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
      PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
      if (params.preserveInputAlpha) {
        unshiftedSourceFragment = makeOriginalSourceFragment();
        attenuatedSourceFragment = FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
      }
      auto result =
          finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                          std::move(attenuatedSourceFragment));
      if (result != nullptr) {
        return result;
      }
    }
  }

  auto sourceBounds =
      Rect::MakeWH(static_cast<float>(source->width()), static_cast<float>(source->height()));
  TextureSourceWindow window = {};
  auto status = ComputeTextureSourceWindow(params, args.drawRect, scale, uvMatrix, sourceBounds,
                                           maximumTextureDimension, &window);
  if (status != TextureSourceWindowStatus::Success) {
    ReportTextureSourceWindowFailure(status, args.drawRect, scale, window, maximumTextureDimension);
    return nullptr;
  }
  std::shared_ptr<TextureProxy> sourceProxy = nullptr;
  if (sourceType == Types::ImageType::Picture) {
    sourceProxy = MakePictureTextureProxy(source, args, window);
  } else {
    sourceProxy = MakeFixedGridTextureProxy(source, args, sampling, window);
  }
  if (sourceProxy == nullptr) {
    LOGE("TextureImageFilter failed to allocate source window %dx%d (GPU limit %d)",
         window.rasterWidth, window.rasterHeight, maximumTextureDimension);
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
    unshiftedSourceFragment = makeOriginalSourceFragment();
    attenuatedSourceFragment = makeProxyFragment();
    if (unshiftedSourceFragment == nullptr || attenuatedSourceFragment == nullptr) {
      LOGE("TextureImageFilter could not sample the original source alpha");
      return nullptr;
    }
  }
  auto result =
      finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                      std::move(attenuatedSourceFragment));
  return result;
}

}  // namespace tgfx
