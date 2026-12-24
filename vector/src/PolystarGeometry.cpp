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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "vector/PolystarGeometry.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace tgfx::evaluation {
namespace {

constexpr float Pi = 3.14159265358979323846f;
constexpr float PiOver180 = Pi / 180.0f;
constexpr float PolystarMinExtent = 5e-3f;

bool EmitMove(PolystarPathWriter* outPath, float x, float y) {
  if (!std::isfinite(x) || !std::isfinite(y)) {
    return false;
  }
  outPath->moveTo(x, y);
  return true;
}

bool EmitLine(PolystarPathWriter* outPath, float x, float y) {
  if (!std::isfinite(x) || !std::isfinite(y)) {
    return false;
  }
  outPath->lineTo(x, y);
  return true;
}

bool EmitCurve(PolystarPathWriter* outPath, float centerX, float centerY, float angleDelta,
               float dx1, float dy1, float roundness1, float dx2, float dy2, float roundness2) {
  const float control1X = dx1 - dy1 * roundness1 * angleDelta + centerX;
  const float control1Y = dy1 + dx1 * roundness1 * angleDelta + centerY;
  const float control2X = dx2 + dy2 * roundness2 * angleDelta + centerX;
  const float control2Y = dy2 - dx2 * roundness2 * angleDelta + centerY;
  const float endX = dx2 + centerX;
  const float endY = dy2 + centerY;
  if (!std::isfinite(control1X) || !std::isfinite(control1Y) || !std::isfinite(control2X) ||
      !std::isfinite(control2Y) || !std::isfinite(endX) || !std::isfinite(endY)) {
    return false;
  }
  outPath->cubicTo(control1X, control1Y, control2X, control2Y, endX, endY);
  return true;
}

bool BuildStar(const PolystarGeometry& geometry, float outerRadius, float innerRadius,
               PolystarPathWriter* outPath) {
  const float points = geometry.pointCount;
  const float pointCeil = std::ceil(points);
  if (static_cast<double>(pointCeil) > static_cast<double>(std::numeric_limits<int>::max() / 2)) {
    return false;
  }
  const int numPoints = static_cast<int>(pointCeil) * 2;
  const float angleStep = Pi / points;
  if (!std::isfinite(angleStep)) {
    return false;
  }
  const float direction = geometry.reversed ? -1.0f : 1.0f;
  float currentAngle = (geometry.rotation - 90.0f) * PiOver180;
  const float decimalPart = points - std::floor(points);
  int decimalIndex = -2;
  if (decimalPart != 0.0f) {
    decimalIndex = direction > 0.0f ? 1 : numPoints - 3;
    currentAngle -= angleStep * decimalPart * 2.0f;
  }
  if (!std::isfinite(currentAngle)) {
    return false;
  }
  const float firstDx = outerRadius * std::cos(currentAngle);
  const float firstDy = outerRadius * std::sin(currentAngle);
  float lastDx = firstDx;
  float lastDy = firstDy;
  const float centerX = geometry.center.x;
  const float centerY = geometry.center.y;
  if (!EmitMove(outPath, lastDx + centerX, lastDy + centerY)) {
    return false;
  }
  const bool useCurves =
      geometry.innerRoundness != 0.0f || geometry.outerRoundness != 0.0f || geometry.forceCurves;
  bool outerFlag = false;
  for (int i = 0; i < numPoints; ++i) {
    float angleDelta = angleStep * direction;
    float dx = 0.0f;
    float dy = 0.0f;
    if (i == numPoints - 1) {
      dx = firstDx;
      dy = firstDy;
    } else {
      float radius = outerFlag ? outerRadius : innerRadius;
      if (i == decimalIndex || i == decimalIndex + 1) {
        radius = innerRadius + decimalPart * (radius - innerRadius);
        angleDelta *= decimalPart;
      }
      currentAngle += angleDelta;
      dx = radius * std::cos(currentAngle);
      dy = radius * std::sin(currentAngle);
    }
    if (useCurves) {
      float lastRoundness = 0.0f;
      float roundness = 0.0f;
      if (outerFlag) {
        lastRoundness = geometry.innerRoundness;
        roundness = geometry.outerRoundness;
      } else {
        lastRoundness = geometry.outerRoundness;
        roundness = geometry.innerRoundness;
      }
      if (!EmitCurve(outPath, centerX, centerY, angleDelta * 0.5f, lastDx, lastDy, lastRoundness,
                     dx, dy, roundness)) {
        return false;
      }
      lastDx = dx;
      lastDy = dy;
    } else {
      if (!EmitLine(outPath, dx + centerX, dy + centerY)) {
        return false;
      }
    }
    outerFlag = !outerFlag;
  }
  outPath->close();
  return true;
}

bool BuildPolygon(const PolystarGeometry& geometry, float outerRadius,
                  PolystarPathWriter* outPath) {
  const float points = geometry.pointCount;
  const float pointFloor = std::floor(points);
  if (static_cast<double>(pointFloor) > static_cast<double>(std::numeric_limits<int>::max())) {
    return false;
  }
  const int numPoints = static_cast<int>(pointFloor);
  if (numPoints < 3) {
    return true;
  }
  const float direction = geometry.reversed ? -1.0f : 1.0f;
  const float angleStep = Pi * 2.0f / static_cast<float>(numPoints);
  float currentAngle = (geometry.rotation - 90.0f) * PiOver180;
  const float firstDx = outerRadius * std::cos(currentAngle);
  const float firstDy = outerRadius * std::sin(currentAngle);
  float lastDx = firstDx;
  float lastDy = firstDy;
  const float centerX = geometry.center.x;
  const float centerY = geometry.center.y;
  if (!EmitMove(outPath, lastDx + centerX, lastDy + centerY)) {
    return false;
  }
  const bool useCurves = geometry.outerRoundness != 0.0f || geometry.forceCurves;
  for (int i = 0; i < numPoints; ++i) {
    float angleDelta = angleStep * direction;
    float dx = 0.0f;
    float dy = 0.0f;
    if (i == numPoints - 1) {
      dx = firstDx;
      dy = firstDy;
    } else {
      currentAngle += angleDelta;
      dx = outerRadius * std::cos(currentAngle);
      dy = outerRadius * std::sin(currentAngle);
    }
    if (useCurves) {
      if (!EmitCurve(outPath, centerX, centerY, angleDelta * 0.25f, lastDx, lastDy,
                     geometry.outerRoundness, dx, dy, geometry.outerRoundness)) {
        return false;
      }
      lastDx = dx;
      lastDy = dy;
    } else {
      if (!EmitLine(outPath, dx + centerX, dy + centerY)) {
        return false;
      }
    }
  }
  outPath->close();
  return true;
}

}  // namespace

float ResolvePolystarRadius(float radius, float scale) {
  return std::max(radius * scale, PolystarMinExtent);
}

bool ValidatePolystarGeometry(const PolystarGeometry& geometry) {
  return std::isfinite(geometry.pointCount) && std::isfinite(geometry.rotation) &&
         std::isfinite(geometry.outerRadius) && std::isfinite(geometry.outerRoundness) &&
         std::isfinite(geometry.innerRadius) && std::isfinite(geometry.innerRoundness) &&
         std::isfinite(geometry.center.x) && std::isfinite(geometry.center.y) &&
         std::isfinite(geometry.scale);
}

bool BuildPolystarOutline(const PolystarGeometry& geometry, PolystarPathWriter* outPath) {
  if (outPath == nullptr || !ValidatePolystarGeometry(geometry)) {
    return false;
  }
  if (!(geometry.pointCount > 0.0f)) {
    return true;
  }
  const float outerRadius = ResolvePolystarRadius(geometry.outerRadius, geometry.scale);
  if (!std::isfinite(outerRadius)) {
    return false;
  }
  if (geometry.polygon) {
    return BuildPolygon(geometry, outerRadius, outPath);
  }
  const float innerRadius = ResolvePolystarRadius(geometry.innerRadius, geometry.scale);
  if (!std::isfinite(innerRadius)) {
    return false;
  }
  return BuildStar(geometry, outerRadius, innerRadius, outPath);
}

}  // namespace tgfx::evaluation
