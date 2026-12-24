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
#include <vector>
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
constexpr float GradientDecodeScale = 2.0f / 255.0f;
constexpr double Sqrt2 = 1.41421356237309504880;
constexpr double InverseSqrt2 = 0.70710678118654752440;
// Beyond this range double cannot represent every integer cell index exactly.
constexpr double MaxSafeIntervalCellIndex = 9.0e15;
// The shader evaluates the noise coordinate in float. Above 2^21, a quarter noise cell is smaller
// than one float ULP, so the analytic global bound is both safer and simpler than cell refinement.
constexpr double MaxRefinableGrainCoordinate = 2097152.0;
// Direct Bernstein windows partition the noise domain into quarter cells where the three octaves
// share one exact degree-(4,4) net. These budgets bound CPU work without limiting the geometric
// window: oversized domains use the analytic global bound, and exhausted refinement keeps the
// current certified interval.
constexpr int64_t MaxTextureGrainFineCells = 256;
constexpr int MaxTextureGrainEvaluationsPerObjective = 128;
// Covers FBM evaluation rounding in the shader and its lower-precision highp implementations.
constexpr double GrainRoundingMargin = 2.0e-4;
// Covers source-coordinate arithmetic and the final sample position writeout.
constexpr double GrainSourceRoundingMargin = 0.02;
// Diagnostic displacement bounds use one source texel; production windows instead stop when the
// actual raster grid cannot change.
constexpr double GrainDisplacementStopWidth = 1.0;
constexpr double FloatEpsilon = static_cast<double>(std::numeric_limits<float>::epsilon());
// A single octave's scalar derivative is bounded by M * (1 + 1.5 * (1 + sqrt(2))). The octave
// weights and scales cancel, so the three-octave FBM derivative is three times that value. The
// final sqrt(2) bounds the norm of the two-axis gradient.
constexpr double GrainOctaveDerivativeBound =
    QuantizedGradientMagnitudeBound * (1.0 + 1.5 * (1.0 + Sqrt2));

constexpr double GrainFbmDerivativeBound() {
  double result = 0.0;
  double weight = 1.0;
  double scale = 1.0;
  for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
    result += weight * scale * GrainOctaveDerivativeBound;
    weight *= TextureGrainPersistence;
    scale *= TextureGrainOctaveScale;
  }
  return result * Sqrt2;
}

// A single octave is a convex blend of four corner dot products. Jensen's inequality gives a
// scalar magnitude bound of M * sqrt(1/4 + 1/4) = M / sqrt(2). The weighted three-octave FBM
// therefore stays below M * 7 / (4 * sqrt(2)) < 1.25 times the source-space radius.
static_assert(QuantizedGradientMagnitudeBound * InverseSqrt2 * TextureGrainWeightSum() <
              TextureGrainDisplacementScale);
static_assert(TextureGrainOctaveCount == 3 && TextureGrainOctaveScale == 2.0f);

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

// Degree-4 Bernstein coefficients for the smoothstep weights and their weighted offsets. The noise
// is a convex blend of the four corner dot products, so its Bernstein control net bounds the
// continuous FBM range without treating u and smoothstep(u) as independent interval variables.
// Weight0/1 represent 1-smoothstep(t) and smoothstep(t); WeightedOffset0/1 represent
// t*(1-smoothstep(t)) and (t-1)*smoothstep(t).
constexpr double GrainWeight0[5] = {1.0, 1.0, 0.5, 0.0, 0.0};
constexpr double GrainWeight1[5] = {0.0, 0.0, 0.5, 1.0, 1.0};
constexpr double GrainWeightedOffset0[5] = {0.0, 0.25, 0.5, 0.0, 0.0};
constexpr double GrainWeightedOffset1[5] = {0.0, 0.0, -0.5, -0.25, 0.0};

constexpr double ClampUnitInterval(double value) {
  if (value < 0.0) {
    return 0.0;
  }
  if (value > 1.0) {
    return 1.0;
  }
  return value;
}

constexpr double EvaluateBernstein5(const double coefficients[5], double t) {
  double work[5] = {};
  for (int i = 0; i < 5; ++i) {
    work[i] = coefficients[i];
  }
  for (int level = 1; level <= 4; ++level) {
    for (int i = 0; i <= 4 - level; ++i) {
      work[i] = work[i] + (work[i + 1] - work[i]) * t;
    }
  }
  return work[0];
}

constexpr void SplitBernstein5(const double coefficients[5], double t, double left[5],
                               double right[5]) {
  double work[5] = {};
  for (int i = 0; i < 5; ++i) {
    work[i] = coefficients[i];
    left[i] = 0.0;
    right[i] = 0.0;
  }
  left[0] = work[0];
  right[4] = work[4];
  for (int level = 1; level <= 4; ++level) {
    for (int i = 0; i <= 4 - level; ++i) {
      work[i] = work[i] + (work[i + 1] - work[i]) * t;
    }
    left[level] = work[0];
    right[4 - level] = work[4 - level];
  }
}

constexpr void RestrictBernstein5(const double coefficients[5], double low, double high,
                                  double output[5]) {
  low = ClampUnitInterval(low);
  high = ClampUnitInterval(high);
  if (low > high) {
    const auto temp = low;
    low = high;
    high = temp;
  }
  if (high <= low) {
    const auto constant = EvaluateBernstein5(coefficients, low);
    for (int i = 0; i < 5; ++i) {
      output[i] = constant;
    }
    return;
  }
  if (low <= 0.0 && high >= 1.0) {
    for (int i = 0; i < 5; ++i) {
      output[i] = coefficients[i];
    }
    return;
  }
  double current[5] = {};
  for (int i = 0; i < 5; ++i) {
    current[i] = coefficients[i];
  }
  if (high < 1.0) {
    double left[5] = {};
    double right[5] = {};
    SplitBernstein5(current, high, left, right);
    for (int i = 0; i < 5; ++i) {
      current[i] = left[i];
    }
  }
  if (low > 0.0) {
    double left[5] = {};
    double right[5] = {};
    SplitBernstein5(current, low / high, left, right);
    for (int i = 0; i < 5; ++i) {
      current[i] = right[i];
    }
  }
  for (int i = 0; i < 5; ++i) {
    output[i] = current[i];
  }
}

void RestrictGrainNet(const double net[5][5], double u0, double u1, double v0, double v1,
                      double output[5][5]) {
  double rows[5][5] = {};
  for (int j = 0; j < 5; ++j) {
    double column[5] = {};
    for (int i = 0; i < 5; ++i) {
      column[i] = net[i][j];
    }
    double restricted[5] = {};
    RestrictBernstein5(column, u0, u1, restricted);
    for (int i = 0; i < 5; ++i) {
      rows[i][j] = restricted[i];
    }
  }
  for (int i = 0; i < 5; ++i) {
    RestrictBernstein5(rows[i], v0, v1, output[i]);
  }
}

int64_t FloorDiv4(int64_t value) {
  auto quotient = value / 4;
  // MSVC 19.51/19.52 miscompile signed `% 4` for negative multiples of four in this inlined path,
  // reporting -4 and decrementing the quotient one extra time. Derive the remainder from division
  // so the axis-weight index always stays in [0, 3].
  auto remainder = value - quotient * 4;
  if (remainder < 0) {
    --quotient;
  }
  return quotient;
}

struct GrainAxisWeights {
  double weight0[5] = {};
  double weight1[5] = {};
  double offset0[5] = {};
  double offset1[5] = {};
};

struct GrainAxisWeightsTable {
  GrainAxisWeights entries[TextureGrainOctaveCount][4] = {};

  constexpr GrainAxisWeightsTable() {
    for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
      const int scale = 1 << octave;
      for (int remainder = 0; remainder < 4; ++remainder) {
        const auto low = static_cast<double>(remainder) / 4.0;
        const auto high = static_cast<double>(remainder + scale) / 4.0;
        auto& entry = entries[octave][remainder];
        RestrictBernstein5(GrainWeight0, low, high, entry.weight0);
        RestrictBernstein5(GrainWeight1, low, high, entry.weight1);
        RestrictBernstein5(GrainWeightedOffset0, low, high, entry.offset0);
        RestrictBernstein5(GrainWeightedOffset1, low, high, entry.offset1);
      }
    }
  }
};

constexpr GrainAxisWeightsTable GrainAxisWeights = {};

void BuildFineGrainNets(int64_t fineX, int64_t fineY,
                        const std::array<Point, TextureGrainOctaveCount>& seedOffsets,
                        double fbmX[5][5], double fbmY[5][5]) {
  for (int i = 0; i < 5; ++i) {
    for (int j = 0; j < 5; ++j) {
      fbmX[i][j] = 0.0;
      fbmY[i][j] = 0.0;
    }
  }
  double weight = 1.0;
  for (size_t octave = 0; octave < static_cast<size_t>(TextureGrainOctaveCount); ++octave) {
    const auto scale = static_cast<int>(1) << static_cast<int>(octave);
    const auto numX = static_cast<int64_t>(scale) * fineX;
    const auto numY = static_cast<int64_t>(scale) * fineY;
    const auto baseX = FloorDiv4(numX);
    const auto baseY = FloorDiv4(numY);
    const auto remainderX = static_cast<size_t>(numX - baseX * 4);
    const auto remainderY = static_cast<size_t>(numY - baseY * 4);
    const auto& uWeights = GrainAxisWeights.entries[octave][remainderX];
    const auto& vWeights = GrainAxisWeights.entries[octave][remainderY];
    const auto g00 = GetGradient(baseX, baseY, seedOffsets[octave]);
    const auto g10 = GetGradient(baseX + 1, baseY, seedOffsets[octave]);
    const auto g01 = GetGradient(baseX, baseY + 1, seedOffsets[octave]);
    const auto g11 = GetGradient(baseX + 1, baseY + 1, seedOffsets[octave]);
    double xa0[5] = {};
    double xa1[5] = {};
    double xb0[5] = {};
    double xb1[5] = {};
    double ya0[5] = {};
    double ya1[5] = {};
    double yb0[5] = {};
    double yb1[5] = {};
    for (int s = 0; s < 5; ++s) {
      const auto w0 = vWeights.weight0[s];
      const auto w1 = vWeights.weight1[s];
      const auto o0 = vWeights.offset0[s];
      const auto o1 = vWeights.offset1[s];
      xa0[s] = g00.x.x * w0 + g01.x.x * w1;
      xa1[s] = g10.x.x * w0 + g11.x.x * w1;
      xb0[s] = g00.x.y * o0 + g01.x.y * o1;
      xb1[s] = g10.x.y * o0 + g11.x.y * o1;
      ya0[s] = g00.y.x * w0 + g01.y.x * w1;
      ya1[s] = g10.y.x * w0 + g11.y.x * w1;
      yb0[s] = g00.y.y * o0 + g01.y.y * o1;
      yb1[s] = g10.y.y * o0 + g11.y.y * o1;
    }
    for (int r = 0; r < 5; ++r) {
      const auto uo0 = uWeights.offset0[r];
      const auto uo1 = uWeights.offset1[r];
      const auto uw0 = uWeights.weight0[r];
      const auto uw1 = uWeights.weight1[r];
      for (int s = 0; s < 5; ++s) {
        fbmX[r][s] += weight * (uo0 * xa0[s] + uo1 * xa1[s] + uw0 * xb0[s] + uw1 * xb1[s]);
        fbmY[r][s] += weight * (uo0 * ya0[s] + uo1 * ya1[s] + uw0 * yb0[s] + uw1 * yb1[s]);
      }
    }
    weight *= TextureGrainPersistence;
  }
}

struct GrainNetRange {
  double minimum = 0.0;
  double maximum = 0.0;
  double sampledMinimum = 0.0;
  double sampledMaximum = 0.0;
};

void MeasureGrainNet(const double net[5][5], GrainNetRange* result) {
  constexpr double CenterWeights[5] = {1.0 / 16.0, 4.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0, 1.0 / 16.0};
  auto minimum = std::numeric_limits<double>::infinity();
  auto maximum = -std::numeric_limits<double>::infinity();
  double center = 0.0;
  for (int i = 0; i < 5; ++i) {
    for (int j = 0; j < 5; ++j) {
      const auto value = net[i][j];
      minimum = std::min(minimum, value);
      maximum = std::max(maximum, value);
      center += CenterWeights[i] * CenterWeights[j] * value;
    }
  }
  auto sampledMinimum = std::min(center, net[0][0]);
  sampledMinimum = std::min(sampledMinimum, net[0][4]);
  sampledMinimum = std::min(sampledMinimum, net[4][0]);
  sampledMinimum = std::min(sampledMinimum, net[4][4]);
  auto sampledMaximum = std::max(center, net[0][0]);
  sampledMaximum = std::max(sampledMaximum, net[0][4]);
  sampledMaximum = std::max(sampledMaximum, net[4][0]);
  sampledMaximum = std::max(sampledMaximum, net[4][4]);
  *result = {minimum, maximum, sampledMinimum, sampledMaximum};
}

struct GrainMonotonicity {
  int signU = 0;
  int signV = 0;
  bool negligible = false;
};

void GetGrainMonotonicity(const double net[5][5], GrainMonotonicity* result) {
  double scale = 0.0;
  for (int i = 0; i < 5; ++i) {
    for (int j = 0; j < 5; ++j) {
      scale = std::max(scale, std::abs(net[i][j]));
    }
  }
  const auto epsilon = 1e-12 * std::max(scale, 1e-30);
  auto minDu = std::numeric_limits<double>::infinity();
  auto maxDu = -std::numeric_limits<double>::infinity();
  auto minDv = std::numeric_limits<double>::infinity();
  auto maxDv = -std::numeric_limits<double>::infinity();
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 5; ++j) {
      const auto delta = net[i + 1][j] - net[i][j];
      minDu = std::min(minDu, delta);
      maxDu = std::max(maxDu, delta);
    }
  }
  for (int i = 0; i < 5; ++i) {
    for (int j = 0; j < 4; ++j) {
      const auto delta = net[i][j + 1] - net[i][j];
      minDv = std::min(minDv, delta);
      maxDv = std::max(maxDv, delta);
    }
  }
  auto maxDerivative = std::abs(minDu);
  maxDerivative = std::max(maxDerivative, std::abs(maxDu));
  maxDerivative = std::max(maxDerivative, std::abs(minDv));
  maxDerivative = std::max(maxDerivative, std::abs(maxDv));
  GrainMonotonicity monotonicity = {};
  monotonicity.negligible = maxDerivative <= epsilon;
  if (minDu > epsilon) {
    monotonicity.signU = 1;
  } else if (maxDu < -epsilon) {
    monotonicity.signU = -1;
  }
  if (minDv > epsilon) {
    monotonicity.signV = 1;
  } else if (maxDv < -epsilon) {
    monotonicity.signV = -1;
  }
  *result = monotonicity;
}

struct GrainExtrema1D {
  double minimum = 0.0;
  double maximum = 0.0;
};

void GetGrainExtrema1D(const double coefficients[5], GrainExtrema1D* result) {
  auto minimum = std::min(coefficients[0], coefficients[4]);
  auto maximum = std::max(coefficients[0], coefficients[4]);
  const double derivative[4] = {
      4.0 * (coefficients[1] - coefficients[0]),
      4.0 * (coefficients[2] - coefficients[1]),
      4.0 * (coefficients[3] - coefficients[2]),
      4.0 * (coefficients[4] - coefficients[3]),
  };
  // Expand the cubic derivative in the power basis: a*t^3 + b*t^2 + c*t + d.
  const auto a = -derivative[0] + 3.0 * derivative[1] - 3.0 * derivative[2] + derivative[3];
  const auto b = 3.0 * derivative[0] - 6.0 * derivative[1] + 3.0 * derivative[2];
  const auto c = -3.0 * derivative[0] + 3.0 * derivative[1];
  const auto d = derivative[0];
  auto coefficientScale = std::abs(a);
  coefficientScale = std::max(coefficientScale, std::abs(b));
  coefficientScale = std::max(coefficientScale, std::abs(c));
  coefficientScale = std::max(coefficientScale, std::abs(d));
  if (coefficientScale == 0.0) {
    *result = {minimum, maximum};
    return;
  }
  auto evaluateDerivative = [&](double t) { return ((a * t + b) * t + c) * t + d; };
  constexpr size_t MaxDerivativePoints = 4;
  double points[MaxDerivativePoints] = {0.0, 1.0, 0.0, 0.0};
  size_t pointCount = 2;
  auto addPoint = [&](double t) {
    if (t > 0.0 && t < 1.0 && pointCount < MaxDerivativePoints) {
      points[pointCount++] = t;
    }
  };
  const auto quadraticA = 3.0 * a;
  const auto quadraticB = 2.0 * b;
  const auto threshold = 1e-18 * coefficientScale;
  if (std::abs(quadraticA) > threshold) {
    const auto discriminant = quadraticB * quadraticB - 4.0 * quadraticA * c;
    if (discriminant >= 0.0) {
      const auto squareRoot = std::sqrt(discriminant);
      const auto signedRoot = std::signbit(quadraticB) ? -squareRoot : squareRoot;
      const auto q = -0.5 * (quadraticB + signedRoot);
      if (std::abs(q) > threshold) {
        addPoint(q / quadraticA);
        addPoint(c / q);
      } else {
        addPoint(-quadraticB / (2.0 * quadraticA));
      }
    }
  } else if (std::abs(quadraticB) > threshold) {
    addPoint(-c / quadraticB);
  }
  for (size_t i = 1; i < pointCount; ++i) {
    const auto value = points[i];
    auto j = i;
    while (j > 0 && points[j - 1] > value) {
      points[j] = points[j - 1];
      --j;
    }
    points[j] = value;
  }
  auto evaluateAt = [&](double t) {
    const auto value = EvaluateBernstein5(coefficients, t);
    minimum = std::min(minimum, value);
    maximum = std::max(maximum, value);
  };
  const auto zeroThreshold = 1e-14 * coefficientScale;
  auto findRoot = [&](double low, double high) {
    auto lowValue = evaluateDerivative(low);
    auto highValue = evaluateDerivative(high);
    for (int iteration = 0; iteration < 40; ++iteration) {
      const auto mid = 0.5 * (low + high);
      const auto midValue = evaluateDerivative(mid);
      if (midValue == 0.0) {
        return mid;
      }
      if ((lowValue > 0.0) == (midValue > 0.0)) {
        low = mid;
        lowValue = midValue;
      } else {
        high = mid;
        highValue = midValue;
      }
      if (high - low <= 1e-11) {
        break;
      }
    }
    (void)highValue;
    return 0.5 * (low + high);
  };
  for (size_t i = 0; i + 1 < pointCount; ++i) {
    const auto low = points[i];
    const auto high = points[i + 1];
    const auto lowValue = evaluateDerivative(low);
    const auto highValue = evaluateDerivative(high);
    if (std::abs(lowValue) <= zeroThreshold) {
      evaluateAt(low);
    }
    if (std::abs(highValue) <= zeroThreshold) {
      evaluateAt(high);
    }
    if ((lowValue < -zeroThreshold && highValue > zeroThreshold) ||
        (lowValue > zeroThreshold && highValue < -zeroThreshold)) {
      evaluateAt(findRoot(low, high));
    }
  }
  *result = {minimum, maximum};
}

enum class GrainRangeKind {
  SampledPosition,
  Displacement,
};

struct GrainRange {
  double minX = 0.0;
  double maxX = 0.0;
  double minY = 0.0;
  double maxY = 0.0;
};

struct GrainRangeContext {
  GrainRangeKind kind = GrainRangeKind::SampledPosition;
  Point center = Point::Zero();
  double alphaX = 0.0;
  double alphaY = 0.0;
  double radiusSource = 0.0;
  double qLeft = 0.0;
  double qTop = 0.0;
  double qRight = 0.0;
  double qBottom = 0.0;
  std::array<Point, TextureGrainOctaveCount> seedOffsets = {};
};

void BuildGrainCellNets(const GrainRangeContext& context, int64_t cellX, int64_t cellY,
                        double qLeft, double qTop, double qRight, double qBottom, double xNet[5][5],
                        double yNet[5][5]) {
  const auto cellLeft = static_cast<double>(cellX) * 0.25;
  const auto cellTop = static_cast<double>(cellY) * 0.25;
  const auto u0 = ClampUnitInterval((qLeft - cellLeft) * 4.0);
  const auto u1 = ClampUnitInterval((qRight - cellLeft) * 4.0);
  const auto v0 = ClampUnitInterval((qTop - cellTop) * 4.0);
  const auto v1 = ClampUnitInterval((qBottom - cellTop) * 4.0);
  double fbmX[5][5] = {};
  double fbmY[5][5] = {};
  BuildFineGrainNets(cellX, cellY, context.seedOffsets, fbmX, fbmY);
  double restrictedX[5][5] = {};
  double restrictedY[5][5] = {};
  const bool partial = u0 > 0.0 || u1 < 1.0 || v0 > 0.0 || v1 < 1.0;
  if (partial) {
    RestrictGrainNet(fbmX, u0, u1, v0, v1, restrictedX);
    RestrictGrainNet(fbmY, u0, u1, v0, v1, restrictedY);
  }
  const double(*useX)[5] = partial ? restrictedX : fbmX;
  const double(*useY)[5] = partial ? restrictedY : fbmY;
  const auto width = qRight - qLeft;
  const auto height = qBottom - qTop;
  for (int i = 0; i < 5; ++i) {
    const auto sourceX =
        context.kind == GrainRangeKind::Displacement
            ? 0.0
            : context.center.x + context.alphaX * (qLeft + width * static_cast<double>(i) / 4.0);
    for (int j = 0; j < 5; ++j) {
      const auto sourceY =
          context.kind == GrainRangeKind::Displacement
              ? 0.0
              : context.center.y + context.alphaY * (qTop + height * static_cast<double>(j) / 4.0);
      xNet[i][j] = sourceX + context.radiusSource * useX[i][j];
      yNet[i][j] = sourceY + context.radiusSource * useY[i][j];
    }
  }
}

struct GrainCellSummary {
  int64_t cellX = 0;
  int64_t cellY = 0;
  double minX = 0.0;
  double maxX = 0.0;
  double minY = 0.0;
  double maxY = 0.0;
};

struct GrainPendingNode {
  int64_t cellX = 0;
  int64_t cellY = 0;
  double qLeft = 0.0;
  double qTop = 0.0;
  double qRight = 0.0;
  double qBottom = 0.0;
  double bound = 0.0;
};

struct GrainStopCriteria {
  double rounding = 0.0;
  double maxWidth = 0.0;
  double gridStep = 1.0;
  double gridOriginX = 0.0;
  double gridOriginY = 0.0;
  double samplingMargin = 1.0;
  bool useRasterGrid = false;
  bool integerGrid = false;
  const Rect* preserveRect = nullptr;
};

double RefineGrainObjective(const GrainRangeContext& context,
                            const std::vector<GrainCellSummary>& summaries, bool componentX,
                            bool maximize, double initialBest, const GrainStopCriteria& criteria,
                            TextureGrainEnvelopeStats* stats) {
  std::vector<GrainPendingNode> heap;
  heap.reserve(summaries.size() + static_cast<size_t>(MaxTextureGrainEvaluationsPerObjective));
  for (const auto& summary : summaries) {
    GrainPendingNode node = {};
    node.cellX = summary.cellX;
    node.cellY = summary.cellY;
    const auto cellLeft = static_cast<double>(summary.cellX) * 0.25;
    const auto cellTop = static_cast<double>(summary.cellY) * 0.25;
    node.qLeft = std::max(context.qLeft, cellLeft);
    node.qTop = std::max(context.qTop, cellTop);
    node.qRight = std::min(context.qRight, cellLeft + 0.25);
    node.qBottom = std::min(context.qBottom, cellTop + 0.25);
    if (componentX) {
      node.bound = maximize ? summary.maxX : summary.minX;
    } else {
      node.bound = maximize ? summary.maxY : summary.minY;
    }
    heap.push_back(node);
  }
  // Total-order tie breaking keeps refinement identical across standard-library heap
  // implementations, which otherwise may visit equal bounds in different orders.
  auto heapCompare = [maximize](const GrainPendingNode& first, const GrainPendingNode& second) {
    if (first.bound != second.bound) {
      return maximize ? first.bound < second.bound : first.bound > second.bound;
    }
    if (first.cellX != second.cellX) {
      return first.cellX > second.cellX;
    }
    if (first.cellY != second.cellY) {
      return first.cellY > second.cellY;
    }
    if (first.qLeft != second.qLeft) {
      return first.qLeft > second.qLeft;
    }
    if (first.qTop != second.qTop) {
      return first.qTop > second.qTop;
    }
    if (first.qRight != second.qRight) {
      return first.qRight > second.qRight;
    }
    return first.qBottom > second.qBottom;
  };
  std::make_heap(heap.begin(), heap.end(), heapCompare);

  auto resolvedBound =
      maximize ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
  auto best = initialBest;
  int evaluations = 0;
  auto alignedEdge = [&](double value, bool upper) {
    if (criteria.preserveRect != nullptr) {
      if (componentX) {
        value = upper ? std::max(value, static_cast<double>(criteria.preserveRect->right))
                      : std::min(value, static_cast<double>(criteria.preserveRect->left));
      } else {
        value = upper ? std::max(value, static_cast<double>(criteria.preserveRect->bottom))
                      : std::min(value, static_cast<double>(criteria.preserveRect->top));
      }
    }
    const auto offset = criteria.samplingMargin;
    const auto edge = upper ? value + offset : value - offset;
    if (criteria.integerGrid) {
      return upper ? std::ceil(edge) : std::floor(edge);
    }
    const auto origin = componentX ? criteria.gridOriginX : criteria.gridOriginY;
    const auto coordinate = (edge - origin) / criteria.gridStep;
    return upper ? std::ceil(coordinate) : std::floor(coordinate);
  };

  while (true) {
    auto currentBound = resolvedBound;
    if (!heap.empty()) {
      currentBound = maximize ? std::max(currentBound, heap.front().bound)
                              : std::min(currentBound, heap.front().bound);
    }
    const auto safeLow = (maximize ? best : currentBound) - criteria.rounding;
    const auto safeHigh = (maximize ? currentBound : best) + criteria.rounding;
    auto stable = safeHigh - safeLow <= criteria.maxWidth;
    if (!stable && criteria.useRasterGrid) {
      if (maximize) {
        stable = alignedEdge(safeLow, true) == alignedEdge(safeHigh, true);
      } else {
        stable = alignedEdge(safeLow, false) == alignedEdge(safeHigh, false);
      }
    }
    if (stable || heap.empty() || evaluations >= MaxTextureGrainEvaluationsPerObjective) {
      break;
    }

    std::pop_heap(heap.begin(), heap.end(), heapCompare);
    const auto node = heap.back();
    heap.pop_back();
    ++evaluations;
    ++stats->evaluatedCells;
    double netsX[5][5] = {};
    double netsY[5][5] = {};
    BuildGrainCellNets(context, node.cellX, node.cellY, node.qLeft, node.qTop, node.qRight,
                       node.qBottom, netsX, netsY);
    const double(*net)[5] = componentX ? netsX : netsY;
    GrainNetRange range = {};
    MeasureGrainNet(net, &range);
    best = maximize ? std::max(best, range.sampledMaximum) : std::min(best, range.sampledMinimum);
    GrainMonotonicity monotonicity = {};
    GetGrainMonotonicity(net, &monotonicity);
    if (monotonicity.negligible) {
      resolvedBound = maximize ? std::max(resolvedBound, range.maximum)
                               : std::min(resolvedBound, range.minimum);
      continue;
    }
    if (monotonicity.signU != 0 || monotonicity.signV != 0) {
      double exact = 0.0;
      if (monotonicity.signU != 0 && monotonicity.signV != 0) {
        const auto i = static_cast<size_t>(maximize ? (monotonicity.signU > 0 ? 4 : 0)
                                                    : (monotonicity.signU > 0 ? 0 : 4));
        const auto j = static_cast<size_t>(maximize ? (monotonicity.signV > 0 ? 4 : 0)
                                                    : (monotonicity.signV > 0 ? 0 : 4));
        exact = net[i][j];
      } else {
        double edge[5] = {};
        if (monotonicity.signU != 0) {
          const auto i = static_cast<size_t>(maximize ? (monotonicity.signU > 0 ? 4 : 0)
                                                      : (monotonicity.signU > 0 ? 0 : 4));
          for (int j = 0; j < 5; ++j) {
            edge[j] = net[i][j];
          }
        } else {
          const auto j = static_cast<size_t>(maximize ? (monotonicity.signV > 0 ? 4 : 0)
                                                      : (monotonicity.signV > 0 ? 0 : 4));
          for (int i = 0; i < 5; ++i) {
            edge[i] = net[i][j];
          }
        }
        GrainExtrema1D extrema = {};
        GetGrainExtrema1D(edge, &extrema);
        exact = maximize ? extrema.maximum : extrema.minimum;
      }
      resolvedBound = maximize ? std::max(resolvedBound, exact) : std::min(resolvedBound, exact);
      best = maximize ? std::max(best, exact) : std::min(best, exact);
      continue;
    }

    const auto qWidth = node.qRight - node.qLeft;
    const auto qHeight = node.qBottom - node.qTop;
    const auto splitX = qWidth >= qHeight;
    const auto mid = splitX ? 0.5 * (node.qLeft + node.qRight) : 0.5 * (node.qTop + node.qBottom);
    const auto canSplit =
        splitX ? (mid > node.qLeft && mid < node.qRight) : (mid > node.qTop && mid < node.qBottom);
    if (!canSplit) {
      resolvedBound = maximize ? std::max(resolvedBound, range.maximum)
                               : std::min(resolvedBound, range.minimum);
      continue;
    }
    if (evaluations + 2 > MaxTextureGrainEvaluationsPerObjective) {
      resolvedBound = maximize ? std::max(resolvedBound, range.maximum)
                               : std::min(resolvedBound, range.minimum);
      continue;
    }
    ++stats->splits;
    for (int childIndex = 0; childIndex < 2; ++childIndex) {
      auto child = node;
      double childNet[5][5] = {};
      if (splitX) {
        child.qLeft = childIndex == 0 ? node.qLeft : mid;
        child.qRight = childIndex == 0 ? mid : node.qRight;
        RestrictGrainNet(net, childIndex == 0 ? 0.0 : 0.5, childIndex == 0 ? 0.5 : 1.0, 0.0, 1.0,
                         childNet);
      } else {
        child.qTop = childIndex == 0 ? node.qTop : mid;
        child.qBottom = childIndex == 0 ? mid : node.qBottom;
        RestrictGrainNet(net, 0.0, 1.0, childIndex == 0 ? 0.0 : 0.5, childIndex == 0 ? 0.5 : 1.0,
                         childNet);
      }
      GrainNetRange childRange = {};
      MeasureGrainNet(childNet, &childRange);
      best = maximize ? std::max(best, childRange.sampledMaximum)
                      : std::min(best, childRange.sampledMinimum);
      child.bound = maximize ? childRange.maximum : childRange.minimum;
      heap.push_back(child);
      std::push_heap(heap.begin(), heap.end(), heapCompare);
      ++evaluations;
      ++stats->evaluatedCells;
    }
  }

  auto globalBound = resolvedBound;
  if (!heap.empty()) {
    globalBound = maximize ? std::max(globalBound, heap.front().bound)
                           : std::min(globalBound, heap.front().bound);
  }
  return maximize ? globalBound + criteria.rounding : globalBound - criteria.rounding;
}

bool SetGlobalGrainRange(double radiusSource, const Rect& sourceRect, GrainRangeKind kind,
                         GrainRange* range, TextureGrainEnvelopeStats* stats) {
  auto extent = std::abs(radiusSource) * TextureGrainDisplacementScale;
  if (!std::isfinite(extent)) {
    return false;
  }
  if (kind == GrainRangeKind::Displacement) {
    *range = {-extent, extent, -extent, extent};
  } else {
    *range = {static_cast<double>(sourceRect.left) - extent,
              static_cast<double>(sourceRect.right) + extent,
              static_cast<double>(sourceRect.top) - extent,
              static_cast<double>(sourceRect.bottom) + extent};
  }
  if (!std::isfinite(range->minX) || !std::isfinite(range->maxX) || !std::isfinite(range->minY) ||
      !std::isfinite(range->maxY)) {
    return false;
  }
  stats->globalFallback = true;
  return true;
}

float NormalizeSourceRasterScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f) {
    return 1.0f;
  }
  return std::min(scale, 1.0f);
}

bool EstimateGrainRange(const TextureGrainParams& params, const Rect& sourceRect, float rasterScale,
                        float samplingMargin, GrainRangeKind kind, const Rect* preserveRect,
                        GrainRange* range, TextureGrainEnvelopeStats* stats = nullptr) {
  if (range == nullptr || sourceRect.isEmpty()) {
    return false;
  }
  TextureGrainEnvelopeStats localStats = {};
  auto* outputStats = stats != nullptr ? stats : &localStats;
  *outputStats = {};
  if (!std::isfinite(sourceRect.left) || !std::isfinite(sourceRect.top) ||
      !std::isfinite(sourceRect.right) || !std::isfinite(sourceRect.bottom)) {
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
  if (radiusSource == 0.0f) {
    if (kind == GrainRangeKind::Displacement) {
      *range = {};
    } else {
      *range = {sourceRect.left, sourceRect.right, sourceRect.top, sourceRect.bottom};
    }
    return true;
  }
  if (!std::isfinite(params.frequencyX) || !std::isfinite(params.frequencyY) ||
      !std::isfinite(params.centerInSourcePixels.x) ||
      !std::isfinite(params.centerInSourcePixels.y)) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }
  // The shader evaluates frequency / sourcePixelsPerLayerUnit in float before multiplying by the
  // source offset.
  auto localFrequencyX = static_cast<float>(params.frequencyX / sourcePixelsPerLayerUnit);
  auto localFrequencyY = static_cast<float>(params.frequencyY / sourcePixelsPerLayerUnit);
  if (!(localFrequencyX > 0.0f) || !(localFrequencyY > 0.0f) || !std::isfinite(localFrequencyX) ||
      !std::isfinite(localFrequencyY)) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }
  auto alphaX = 1.0 / static_cast<double>(localFrequencyX);
  auto alphaY = 1.0 / static_cast<double>(localFrequencyY);
  if (!std::isfinite(alphaX) || !std::isfinite(alphaY)) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }

  auto maxCoordinate =
      std::max({std::abs(sourceRect.left), std::abs(sourceRect.top), std::abs(sourceRect.right),
                std::abs(sourceRect.bottom), std::abs(params.centerInSourcePixels.x),
                std::abs(params.centerInSourcePixels.y)});
  auto coordinateJitter = 2.0 * maxCoordinate * FloatEpsilon;
  auto paddedLeft = static_cast<double>(sourceRect.left) - coordinateJitter;
  auto paddedTop = static_cast<double>(sourceRect.top) - coordinateJitter;
  auto paddedRight = static_cast<double>(sourceRect.right) + coordinateJitter;
  auto paddedBottom = static_cast<double>(sourceRect.bottom) + coordinateJitter;
  auto qLeft = (paddedLeft - params.centerInSourcePixels.x) * localFrequencyX;
  auto qRight = (paddedRight - params.centerInSourcePixels.x) * localFrequencyX;
  auto qTop = (paddedTop - params.centerInSourcePixels.y) * localFrequencyY;
  auto qBottom = (paddedBottom - params.centerInSourcePixels.y) * localFrequencyY;
  if (!std::isfinite(qLeft) || !std::isfinite(qRight) || !std::isfinite(qTop) ||
      !std::isfinite(qBottom) || qRight <= qLeft || qBottom <= qTop) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }
  auto maxNoiseCoordinate =
      std::max({std::abs(qLeft), std::abs(qRight), std::abs(qTop), std::abs(qBottom)});
  if (maxNoiseCoordinate > MaxRefinableGrainCoordinate) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }

  auto firstCellX = std::floor(4.0 * qLeft);
  auto lastCellX = std::ceil(4.0 * qRight) - 1.0;
  auto firstCellY = std::floor(4.0 * qTop);
  auto lastCellY = std::ceil(4.0 * qBottom) - 1.0;
  if (lastCellX < firstCellX) {
    lastCellX = firstCellX;
  }
  if (lastCellY < firstCellY) {
    lastCellY = firstCellY;
  }
  if (!std::isfinite(firstCellX) || !std::isfinite(lastCellX) || !std::isfinite(firstCellY) ||
      !std::isfinite(lastCellY) || std::abs(firstCellX) > MaxSafeIntervalCellIndex ||
      std::abs(lastCellX) > MaxSafeIntervalCellIndex ||
      std::abs(firstCellY) > MaxSafeIntervalCellIndex ||
      std::abs(lastCellY) > MaxSafeIntervalCellIndex) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }
  auto cellX0 = static_cast<int64_t>(firstCellX);
  auto cellX1 = static_cast<int64_t>(lastCellX);
  auto cellY0 = static_cast<int64_t>(firstCellY);
  auto cellY1 = static_cast<int64_t>(lastCellY);
  auto cellCountX = cellX1 - cellX0 + 1;
  auto cellCountY = cellY1 - cellY0 + 1;
  if (cellCountX <= 0 || cellCountY <= 0 || cellCountX > MaxTextureGrainFineCells ||
      cellCountY > MaxTextureGrainFineCells || cellCountX > MaxTextureGrainFineCells / cellCountY) {
    if (cellCountX > 0 && cellCountY > 0) {
      auto cellCount = cellCountX > std::numeric_limits<int>::max() / cellCountY
                           ? std::numeric_limits<int>::max()
                           : static_cast<int>(cellCountX * cellCountY);
      outputStats->rootCells = std::max(cellCount, static_cast<int>(MaxTextureGrainFineCells) + 1);
    }
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }
  auto rootCells = static_cast<int>(cellCountX * cellCountY);
  outputStats->rootCells = rootCells;
  outputStats->evaluatedCells = rootCells;

  GrainRangeContext context = {};
  context.kind = kind;
  context.center = params.centerInSourcePixels;
  context.alphaX = alphaX;
  context.alphaY = alphaY;
  context.radiusSource = radiusSource;
  context.qLeft = qLeft;
  context.qTop = qTop;
  context.qRight = qRight;
  context.qBottom = qBottom;
  for (size_t octave = 0; octave < static_cast<size_t>(TextureGrainOctaveCount); ++octave) {
    context.seedOffsets[octave] = TextureGrainSeedOffset(params.seed, static_cast<int>(octave));
  }

  std::vector<GrainCellSummary> summaries;
  summaries.reserve(static_cast<size_t>(rootCells));
  auto bestMinX = std::numeric_limits<double>::infinity();
  auto bestMaxX = -std::numeric_limits<double>::infinity();
  auto bestMinY = std::numeric_limits<double>::infinity();
  auto bestMaxY = -std::numeric_limits<double>::infinity();
  for (auto cellY = cellY0; cellY <= cellY1; ++cellY) {
    for (auto cellX = cellX0; cellX <= cellX1; ++cellX) {
      auto cellLeft = static_cast<double>(cellX) * 0.25;
      auto cellTop = static_cast<double>(cellY) * 0.25;
      auto subLeft = std::max(qLeft, cellLeft);
      auto subTop = std::max(qTop, cellTop);
      auto subRight = std::min(qRight, cellLeft + 0.25);
      auto subBottom = std::min(qBottom, cellTop + 0.25);
      if (!(subRight > subLeft && subBottom > subTop)) {
        continue;
      }
      double netsX[5][5] = {};
      double netsY[5][5] = {};
      BuildGrainCellNets(context, cellX, cellY, subLeft, subTop, subRight, subBottom, netsX, netsY);
      GrainNetRange rangeX = {};
      GrainNetRange rangeY = {};
      MeasureGrainNet(netsX, &rangeX);
      MeasureGrainNet(netsY, &rangeY);
      if (!std::isfinite(rangeX.minimum) || !std::isfinite(rangeX.maximum) ||
          !std::isfinite(rangeY.minimum) || !std::isfinite(rangeY.maximum)) {
        return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
      }
      summaries.push_back(
          {cellX, cellY, rangeX.minimum, rangeX.maximum, rangeY.minimum, rangeY.maximum});
      bestMinX = std::min(bestMinX, rangeX.sampledMinimum);
      bestMaxX = std::max(bestMaxX, rangeX.sampledMaximum);
      bestMinY = std::min(bestMinY, rangeY.sampledMinimum);
      bestMaxY = std::max(bestMaxY, rangeY.sampledMaximum);
    }
  }
  if (summaries.empty()) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }

  auto qRoundingError = 4.0 * FloatEpsilon * maxNoiseCoordinate;
  auto noiseRounding = std::max(GrainRoundingMargin * static_cast<double>(TextureGrainWeightSum()),
                                qRoundingError * GrainFbmDerivativeBound());
  auto maxMagnitude = std::abs(radiusSource) * static_cast<double>(TextureGrainWeightSum());
  if (kind == GrainRangeKind::SampledPosition) {
    maxMagnitude = std::max({maxMagnitude, std::abs(static_cast<double>(sourceRect.left)),
                             std::abs(static_cast<double>(sourceRect.right)),
                             std::abs(static_cast<double>(sourceRect.top)),
                             std::abs(static_cast<double>(sourceRect.bottom)),
                             std::abs(static_cast<double>(params.centerInSourcePixels.x)),
                             std::abs(static_cast<double>(params.centerInSourcePixels.y))});
  }
  auto positionRounding = std::max(GrainSourceRoundingMargin, 2.0 * FloatEpsilon * maxMagnitude);
  auto rounding = std::abs(radiusSource) * noiseRounding + positionRounding;
  if (!std::isfinite(rounding)) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }

  GrainStopCriteria criteria = {};
  criteria.rounding = rounding;
  if (kind == GrainRangeKind::SampledPosition) {
    auto normalizedScale = NormalizeSourceRasterScale(rasterScale);
    auto margin = samplingMargin > 0.0f ? samplingMargin : std::max(1.0f, 1.0f / normalizedScale);
    criteria.useRasterGrid = true;
    criteria.integerGrid = FloatNearlyEqual(normalizedScale, 1.0f);
    criteria.gridStep = 1.0 / static_cast<double>(normalizedScale);
    criteria.gridOriginX = params.centerInSourcePixels.x;
    criteria.gridOriginY = params.centerInSourcePixels.y;
    criteria.samplingMargin = static_cast<double>(margin);
    criteria.maxWidth = criteria.gridStep;
    criteria.preserveRect = preserveRect;
  } else {
    criteria.maxWidth = GrainDisplacementStopWidth;
  }

  auto minX =
      RefineGrainObjective(context, summaries, true, false, bestMinX, criteria, outputStats);
  auto maxX = RefineGrainObjective(context, summaries, true, true, bestMaxX, criteria, outputStats);
  auto minY =
      RefineGrainObjective(context, summaries, false, false, bestMinY, criteria, outputStats);
  auto maxY =
      RefineGrainObjective(context, summaries, false, true, bestMaxY, criteria, outputStats);
  if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) ||
      !std::isfinite(maxY) || minX > maxX || minY > maxY) {
    return SetGlobalGrainRange(radiusSource, sourceRect, kind, range, outputStats);
  }
  *range = {minX, maxX, minY, maxY};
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

float ToFloatLowerBound(double value) {
  auto result = static_cast<float>(value);
  if (static_cast<double>(result) > value) {
    result = std::nextafter(result, -std::numeric_limits<float>::infinity());
  }
  return result;
}

float ToFloatUpperBound(double value) {
  auto result = static_cast<float>(value);
  if (static_cast<double>(result) < value) {
    result = std::nextafter(result, std::numeric_limits<float>::infinity());
  }
  return result;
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
  auto drawSourceBounds = uvMatrix == nullptr ? drawRect : uvMatrix->mapRect(drawRect);
  if (drawSourceBounds.isEmpty() || !std::isfinite(drawSourceBounds.left) ||
      !std::isfinite(drawSourceBounds.top) || !std::isfinite(drawSourceBounds.right) ||
      !std::isfinite(drawSourceBounds.bottom)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto rasterScale = NormalizeSourceRasterScale(scale);
  auto margin = std::max(1.0f, 1.0f / rasterScale);
  GrainRange grainRange = {};
  if (!EstimateGrainRange(params, drawSourceBounds, rasterScale, margin,
                          GrainRangeKind::SampledPosition,
                          params.preserveInputAlpha ? &drawSourceBounds : nullptr, &grainRange)) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto left = ToFloatLowerBound(grainRange.minX);
  auto right = ToFloatUpperBound(grainRange.maxX);
  auto top = ToFloatLowerBound(grainRange.minY);
  auto bottom = ToFloatUpperBound(grainRange.maxY);
  if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(top) ||
      !std::isfinite(bottom) || left > right || top > bottom) {
    return TextureSourceWindowStatus::Invalid;
  }
  auto sourceWindow = Rect::MakeLTRB(left, top, right, bottom);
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
  if (bounds == nullptr || drawRect.isEmpty()) {
    return false;
  }
  auto sourceRect = uvMatrix == nullptr ? drawRect : uvMatrix->mapRect(drawRect);
  if (sourceRect.isEmpty() || !std::isfinite(sourceRect.left) || !std::isfinite(sourceRect.top) ||
      !std::isfinite(sourceRect.right) || !std::isfinite(sourceRect.bottom)) {
    return false;
  }
  GrainRange range = {};
  if (!EstimateGrainRange(params, sourceRect, 1.0f, 1.0f, GrainRangeKind::Displacement, nullptr,
                          &range, stats)) {
    return false;
  }
  bounds->minDx = ToFloatLowerBound(range.minX);
  bounds->maxDx = ToFloatUpperBound(range.maxX);
  bounds->minDy = ToFloatLowerBound(range.minY);
  bounds->maxDy = ToFloatUpperBound(range.maxY);
  return std::isfinite(bounds->minDx) && std::isfinite(bounds->maxDx) &&
         std::isfinite(bounds->minDy) && std::isfinite(bounds->maxDy);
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
    if (displacedSourceFragment == nullptr && args.hasSamplerBudgetFailure()) {
      return nullptr;
    }
    // Texture proxies may still be lazy here. Planar YUV was rejected above because Tiled
    // sampling cannot represent Decal reads through a planar texture view.
    if (displacedSourceFragment != nullptr && displacedSourceFragment->numCoordTransforms() == 1) {
      PlacementPtr<FragmentProcessor> unshiftedSourceFragment = nullptr;
      PlacementPtr<FragmentProcessor> attenuatedSourceFragment = nullptr;
      if (params.preserveInputAlpha) {
        unshiftedSourceFragment = makeOriginalSourceFragment();
        if (unshiftedSourceFragment == nullptr && args.hasSamplerBudgetFailure()) {
          return nullptr;
        }
        attenuatedSourceFragment = FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
        if (attenuatedSourceFragment == nullptr && args.hasSamplerBudgetFailure()) {
          return nullptr;
        }
      }
      auto result =
          finishProcessor(std::move(displacedSourceFragment), std::move(unshiftedSourceFragment),
                          std::move(attenuatedSourceFragment));
      if (result != nullptr) {
        return result;
      }
      if (args.hasSamplerBudgetFailure()) {
        return nullptr;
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
