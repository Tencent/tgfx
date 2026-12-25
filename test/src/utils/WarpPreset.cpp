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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "utils/WarpPreset.h"
#include <algorithm>
#include <cmath>
#include "core/utils/Log.h"

namespace tgfx {

static Point WarpNormalizedPoint(const Rect& bounds, const Point& point,
                                 const WarpPresetParams& params) {
  constexpr float Pi = 3.14159265358979323846f;
  auto strength = params.strength;
  auto aspect = bounds.width() / bounds.height();
  float mappedU = point.x;
  float mappedV = point.y;
  switch (params.type) {
    case WarpPresetType::HeightStretch:
    case WarpPresetType::WidthStretch:
    case WarpPresetType::Perspective:
      DEBUG_ASSERT(false);
      break;
    case WarpPresetType::Bend: {
      auto arch = 1.0f - (2.0f * point.x - 1.0f) * (2.0f * point.x - 1.0f);
      mappedV = point.y - 0.22f * strength * aspect * arch;
      break;
    }
    case WarpPresetType::Arch: {
      // Each horizontal row follows the same cubic arc with a different vertical offset.
      auto magnitude = std::abs(strength);
      if (magnitude > 0.0f) {
        auto angle = magnitude * Pi * 0.5f;
        auto radius = bounds.width() / (2.0f * std::sin(angle));
        auto handleLength = 4.0f / 3.0f * std::tan(angle * 0.5f) * radius;
        auto controlX = handleLength * std::cos(angle);
        auto controlY = handleLength * std::sin(angle);
        if (strength > 0.0f) {
          controlY = -controlY;
        }
        auto t = point.x;
        auto oneMinusT = 1.0f - t;
        auto leftWeight = 3.0f * oneMinusT * oneMinusT * t;
        auto rightWeight = 3.0f * oneMinusT * t * t;
        auto arcX = leftWeight * controlX + rightWeight * (bounds.width() - controlX) +
                    t * t * t * bounds.width();
        auto arcY = (leftWeight + rightWeight) * controlY;
        return {bounds.left + arcX, bounds.top + point.y * bounds.height() + arcY};
      }
      break;
    }
    case WarpPresetType::HeightSqueeze: {
      auto arch = 1.0f - (2.0f * point.x - 1.0f) * (2.0f * point.x - 1.0f);
      mappedV = 0.5f + (point.y - 0.5f) * (1.0f - 0.62f * strength * arch);
      break;
    }
    case WarpPresetType::Flow:
      mappedV = point.y + 0.075f * strength * aspect * std::sin(2.0f * Pi * point.x);
      break;
    case WarpPresetType::Fan: {
      auto angle = strength * Pi;
      auto magnitude = std::abs(angle);
      if (magnitude < 0.001f) {
        break;
      }
      auto radius = std::max(bounds.width() / magnitude, 1.45f * bounds.height());
      // Mirror negative angles around the horizontal center while keeping the content upright.
      auto sourceV = angle > 0.0f ? point.y : 1.0f - point.y;
      auto theta = (point.x - 0.5f) * magnitude;
      auto r = radius - sourceV * bounds.height();
      mappedU = (bounds.width() * 0.5f + r * std::sin(theta)) / bounds.width();
      mappedV = (radius - r * std::cos(theta)) / bounds.height();
      if (angle < 0.0f) {
        mappedV = 1.0f - mappedV;
      }
      break;
    }
  }
  return {bounds.left + mappedU * bounds.width(), bounds.top + mappedV * bounds.height()};
}

static std::array<Point, 4> FitCubicBezier(const std::array<Point, 4>& samples) {
  std::array<Point, 4> controls = {};
  controls[0] = samples[0];
  controls[3] = samples[3];
  auto aX = 27.0f * samples[1].x - 8.0f * samples[0].x - samples[3].x;
  auto aY = 27.0f * samples[1].y - 8.0f * samples[0].y - samples[3].y;
  auto bX = 27.0f * samples[2].x - samples[0].x - 8.0f * samples[3].x;
  auto bY = 27.0f * samples[2].y - samples[0].y - 8.0f * samples[3].y;
  controls[1] = {(2.0f * aX - bX) / 18.0f, (2.0f * aY - bY) / 18.0f};
  controls[2] = {(2.0f * bX - aX) / 18.0f, (2.0f * bY - aY) / 18.0f};
  return controls;
}

static std::array<float, 4> MakeCubicBezierBasis(float t) {
  auto oneMinusT = 1.0f - t;
  return {oneMinusT * oneMinusT * oneMinusT, 3.0f * t * oneMinusT * oneMinusT,
          3.0f * t * t * oneMinusT, t * t * t};
}

static Point WarpNormalizedPoint(const Point& point, const std::array<Point, 16>& controlPoints) {
  const auto basisU = MakeCubicBezierBasis(point.x);
  const auto basisV = MakeCubicBezierBasis(point.y);
  Point position = {};
  for (size_t row = 0; row < 4; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      auto weight = basisU[column] * basisV[row];
      const auto& controlPoint = controlPoints[static_cast<size_t>(row * 4 + column)];
      position.x += controlPoint.x * weight;
      position.y += controlPoint.y * weight;
    }
  }
  return position;
}

static std::array<Point, 16> MakeWarpSurface(const Rect& bounds, const WarpPresetParams& params) {
  std::array<Point, 16> samples = {};
  // Sample the preset at the 4 x 4 grid.
  for (size_t row = 0; row < 4; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      samples[static_cast<size_t>(row * 4 + column)] = WarpNormalizedPoint(
          bounds, {static_cast<float>(column) / 3.0f, static_cast<float>(row) / 3.0f}, params);
    }
  }
  // Fit each row horizontally and replace the samples with intermediate controls.
  std::array<Point, 16> controlPoints = {};
  for (size_t row = 0; row < 4; ++row) {
    std::array<Point, 4> values = {};
    for (size_t column = 0; column < 4; ++column) {
      values[column] = samples[static_cast<size_t>(row * 4 + column)];
    }
    const auto controls = FitCubicBezier(values);
    for (size_t column = 0; column < 4; ++column) {
      controlPoints[static_cast<size_t>(row * 4 + column)] = controls[column];
    }
  }
  // Fit each column vertically to produce the final control grid.
  for (size_t column = 0; column < 4; ++column) {
    std::array<Point, 4> values = {};
    for (size_t row = 0; row < 4; ++row) {
      values[row] = controlPoints[static_cast<size_t>(row * 4 + column)];
    }
    const auto controls = FitCubicBezier(values);
    for (size_t row = 0; row < 4; ++row) {
      controlPoints[static_cast<size_t>(row * 4 + column)] = controls[row];
    }
  }
  return controlPoints;
}

static Point EvaluateWarpCurve(PathVerb verb, const Point points[4], float t) {
  auto oneMinusT = 1.0f - t;
  if (verb == PathVerb::Line) {
    return {oneMinusT * points[0].x + t * points[1].x, oneMinusT * points[0].y + t * points[1].y};
  }
  if (verb == PathVerb::Quad) {
    return {oneMinusT * oneMinusT * points[0].x + 2.0f * oneMinusT * t * points[1].x +
                t * t * points[2].x,
            oneMinusT * oneMinusT * points[0].y + 2.0f * oneMinusT * t * points[1].y +
                t * t * points[2].y};
  }
  DEBUG_ASSERT(verb == PathVerb::Cubic);
  return {oneMinusT * oneMinusT * oneMinusT * points[0].x +
              3.0f * oneMinusT * oneMinusT * t * points[1].x +
              3.0f * oneMinusT * t * t * points[2].x + t * t * t * points[3].x,
          oneMinusT * oneMinusT * oneMinusT * points[0].y +
              3.0f * oneMinusT * oneMinusT * t * points[1].y +
              3.0f * oneMinusT * t * t * points[2].y + t * t * t * points[3].y};
}

template <typename Sampler>
static void AppendRecursiveWarpCurve(Path& result, const Sampler& sample, float start, float end,
                                     const std::array<Point, 4>& samples, int depth) {
  constexpr int MaxDepth = 16;
  // Compare sampled points in local path coordinates.
  constexpr float ErrorTolerance = 0.5f;
  const auto controls = FitCubicBezier(samples);
  if (depth < MaxDepth) {
    // A curve can match at the midpoint and still deviate in the outer thirds.
    auto exceedsTolerance = [&](float t, const Point& target) {
      auto fitted = EvaluateWarpCurve(PathVerb::Cubic, controls.data(), t);
      return Point::Distance(fitted, target) > ErrorTolerance;
    };
    auto midpoint = (start + end) * 0.5f;
    auto step = (end - start) / 6.0f;
    auto left = sample(start + step);
    auto middle = sample(midpoint);
    auto right = sample(end - step);
    if (exceedsTolerance(0.5f, middle) || exceedsTolerance(1.0f / 6.0f, left) ||
        exceedsTolerance(5.0f / 6.0f, right)) {
      // The seven samples already contain both halves' interpolation points.
      AppendRecursiveWarpCurve(result, sample, start, midpoint,
                               {samples[0], left, samples[1], middle}, depth + 1);
      AppendRecursiveWarpCurve(result, sample, midpoint, end,
                               {middle, samples[2], right, samples[3]}, depth + 1);
      return;
    }
  }
  result.cubicTo(controls[1], controls[2], controls[3]);
}

WarpTransform::Type WarpTransform::type() const {
  return controlPoints.has_value() ? Type::Surface : Type::Matrix;
}

Point WarpTransform::mapPoint(const Point& point) const {
  if (type() == Type::Matrix) {
    return matrix.mapXY(point.x, point.y);
  }
  Point uv = {(point.x - bounds.left) / bounds.width(), (point.y - bounds.top) / bounds.height()};
  return WarpNormalizedPoint(uv, *controlPoints);
}

Path WarpTransform::mapPath(const Path& source) const {
  const bool isMatrix = type() == Type::Matrix;
  if (isMatrix && !matrix.hasPerspective()) {
    auto path = source;
    path.transform(matrix);
    return path;
  }
  Path result = {};
  result.setFillType(source.getFillType());
  auto appendCurve = [&](PathVerb verb, const Point* points) {
    auto sample = [&](float t) { return mapPoint(EvaluateWarpCurve(verb, points, t)); };
    std::array<Point, 4> samples = {sample(0.0f), sample(1.0f / 3.0f), sample(2.0f / 3.0f),
                                    sample(1.0f)};
    AppendRecursiveWarpCurve(result, sample, 0.0f, 1.0f, samples, 0);
  };
  for (const auto& segment : source) {
    const auto& points = segment.points;
    switch (segment.verb) {
      case PathVerb::Move:
        result.moveTo(mapPoint(points[0]));
        break;
      case PathVerb::Line:
        if (isMatrix) {
          result.lineTo(mapPoint(points[1]));
          break;
        }
        [[fallthrough]];
      case PathVerb::Quad:
      case PathVerb::Cubic:
        appendCurve(segment.verb, points);
        break;
      case PathVerb::Conic: {
        auto quads =
            Path::ConvertConicToQuads(points[0], points[1], points[2], segment.conicWeight, 2);
        for (size_t i = 1; i + 1 < quads.size(); i += 2) {
          const Point quadPoints[4] = {quads[i - 1], quads[i], quads[i + 1], {}};
          appendCurve(PathVerb::Quad, quadPoints);
        }
        break;
      }
      case PathVerb::Close:
        result.close();
        break;
      case PathVerb::Done:
        DEBUG_ASSERT(false);
        break;
    }
  }
  return result;
}

WarpTransform WarpPreset::MakeTransform(const Rect& bounds, const WarpPresetParams& params) {
  WarpTransform transform;
  if (bounds.isEmpty()) {
    return transform;
  }
  switch (params.type) {
    case WarpPresetType::HeightStretch:
      transform.matrix.setScale(1.0f, 1.0f + params.strength, bounds.centerX(), bounds.centerY());
      break;
    case WarpPresetType::WidthStretch:
      transform.matrix.setScale(1.0f + params.strength, 1.0f, bounds.centerX(), bounds.centerY());
      break;
    case WarpPresetType::Perspective: {
      auto delta = std::clamp(1.3f * params.strength, -0.92f, 0.92f);
      auto scale = 1.0f - std::abs(delta);
      // Center the projection on the shortened edge. Its w is 1, while the opposite edge
      // has w equal to scale, canceling the foreshortening there.
      auto pivotX = delta < 0.0f ? bounds.left : bounds.right;
      auto perspective = delta / bounds.width();
      transform.matrix.setAll(scale, 0, 0, 0, scale * (1.0f + params.extra), 0, perspective, 0, 1);
      transform.matrix.preTranslate(-pivotX, -bounds.centerY());
      transform.matrix.postTranslate(pivotX, bounds.centerY());
      break;
    }
    case WarpPresetType::Bend:
    case WarpPresetType::Arch:
    case WarpPresetType::HeightSqueeze:
    case WarpPresetType::Flow:
    case WarpPresetType::Fan:
      transform.bounds = bounds;
      transform.controlPoints = MakeWarpSurface(bounds, params);
      break;
  }
  return transform;
}

Path WarpPreset::WarpPath(const Path& path, const Rect& bounds, const WarpPresetParams& params) {
  return MakeTransform(bounds, params).mapPath(path);
}

}  // namespace tgfx
