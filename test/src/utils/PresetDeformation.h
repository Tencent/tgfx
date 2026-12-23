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

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

enum class PresetType {
  HeightStretch,
  WidthStretch,
  Bend,
  Arch,
  HeightSqueeze,
  Flow,
  Fan,
  Perspective,
};

struct PresetParams {
  float strength = 0.0f;
  float extra = 0.0f;
};

inline Point MapPointFromUnitSquareToQuad(const Point& point, const std::array<Point, 4>& dstQuad) {
  auto dx1 = dstQuad[1].x - dstQuad[2].x;
  auto dx2 = dstQuad[3].x - dstQuad[2].x;
  auto dx3 = dstQuad[0].x - dstQuad[1].x + dstQuad[2].x - dstQuad[3].x;
  auto dy1 = dstQuad[1].y - dstQuad[2].y;
  auto dy2 = dstQuad[3].y - dstQuad[2].y;
  auto dy3 = dstQuad[0].y - dstQuad[1].y + dstQuad[2].y - dstQuad[3].y;
  float g = 0.0f;
  float h = 0.0f;
  if (dx3 != 0.0f || dy3 != 0.0f) {
    auto determinant = dx1 * dy2 - dx2 * dy1;
    g = (dx3 * dy2 - dx2 * dy3) / determinant;
    h = (dx1 * dy3 - dx3 * dy1) / determinant;
  }
  auto a = dstQuad[1].x - dstQuad[0].x + g * dstQuad[1].x;
  auto b = dstQuad[3].x - dstQuad[0].x + h * dstQuad[3].x;
  auto d = dstQuad[1].y - dstQuad[0].y + g * dstQuad[1].y;
  auto e = dstQuad[3].y - dstQuad[0].y + h * dstQuad[3].y;
  auto w = g * point.x + h * point.y + 1.0f;
  return {(a * point.x + b * point.y + dstQuad[0].x) / w,
          (d * point.x + e * point.y + dstQuad[0].y) / w};
}

inline Point DeformNormalizedPoint(const Rect& bounds, const Point& point, PresetType type,
                                   const PresetParams& params) {
  constexpr float Pi = 3.14159265358979323846f;
  auto strength = params.strength;
  auto aspect = bounds.width() / bounds.height();
  float mappedU = point.x;
  float mappedV = point.y;
  switch (type) {
    case PresetType::HeightStretch:
      mappedV = 0.5f + (point.y - 0.5f) * (1.0f + strength);
      break;
    case PresetType::WidthStretch:
      mappedU = 0.5f + (point.x - 0.5f) * (1.0f + strength);
      break;
    case PresetType::Bend: {
      auto arch = 1.0f - (2.0f * point.x - 1.0f) * (2.0f * point.x - 1.0f);
      mappedV = point.y - 0.22f * strength * aspect * arch;
      break;
    }
    case PresetType::Arch: {
      // Photoshop warpArch repeats the same cubic arc at each vertical offset.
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
    case PresetType::HeightSqueeze: {
      auto arch = 1.0f - (2.0f * point.x - 1.0f) * (2.0f * point.x - 1.0f);
      mappedV = 0.5f + (point.y - 0.5f) * (1.0f - 0.62f * strength * arch);
      break;
    }
    case PresetType::Flow:
      mappedV = point.y + 0.075f * strength * aspect * std::sin(2.0f * Pi * point.x);
      break;
    case PresetType::Fan: {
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
    case PresetType::Perspective: {
      auto height = params.extra;
      auto delta = std::min(0.92f, 1.3f * std::abs(strength));
      std::array<Point, 4> quad = {{{0, 0}, {1, delta * 0.5f}, {1, 1.0f - delta * 0.5f}, {0, 1}}};
      if (strength < 0.0f) {
        quad[0] = {0, delta * 0.5f};
        quad[1] = {1, 0};
        quad[2] = {1, 1};
        quad[3] = {0, 1.0f - delta * 0.5f};
      }
      auto mapped = MapPointFromUnitSquareToQuad(point, quad);
      mappedU = mapped.x;
      mappedV = 0.5f + (mapped.y - 0.5f) * (1.0f + height);
      break;
    }
  }
  return {bounds.left + mappedU * bounds.width(), bounds.top + mappedV * bounds.height()};
}

inline std::array<Point, 4> FitCubicBezier(const std::array<Point, 4>& samples) {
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

inline std::array<float, 4> MakeCubicBezierBasis(float t) {
  auto oneMinusT = 1.0f - t;
  return {oneMinusT * oneMinusT * oneMinusT, 3.0f * t * oneMinusT * oneMinusT,
          3.0f * t * t * oneMinusT, t * t * t};
}

inline Point DeformNormalizedPoint(const Point& point, const std::array<Point, 16>& controlPoints) {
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

inline std::array<Point, 16> MakeDeformationSurface(const Rect& bounds, PresetType type,
                                                    const PresetParams& params) {
  std::array<Point, 16> samples = {};
  // Sample the preset at the 4 x 4 grid.
  for (size_t row = 0; row < 4; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      samples[static_cast<size_t>(row * 4 + column)] = DeformNormalizedPoint(
          bounds, {static_cast<float>(column) / 3.0f, static_cast<float>(row) / 3.0f}, type,
          params);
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

}  // namespace tgfx
