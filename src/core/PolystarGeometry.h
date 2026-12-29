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

#pragma once

#include <cstddef>
#include "core/PathAlgorithms.h"

namespace tgfx::evaluation {

/**
 * Star or polygon parameters in output coordinates. center is the shape center; radii are scaled
 * once by scale and clamped to the minimum extent; rotation is in degrees. All fields must be
 * finite.
 */
struct PolystarGeometry {
  bool polygon = false;
  float pointCount = 0;
  float rotation = 0;
  float outerRadius = 0;
  float outerRoundness = 0;
  float innerRadius = 0;
  float innerRoundness = 0;
  bool reversed = false;
  PathPoint center = {};
  float scale = 1;
  // Emits cubic segments for every edge even when roundness is zero.
  bool forceCurves = false;
};

/**
 * Receives the outline commands emitted by BuildPolystarOutline.
 */
class PolystarPathWriter {
 public:
  virtual ~PolystarPathWriter() = default;

  virtual void moveTo(float x, float y) = 0;
  virtual void lineTo(float x, float y) = 0;
  virtual void cubicTo(float controlX1, float controlY1, float controlX2, float controlY2, float x,
                       float y) = 0;
  virtual void close() = 0;
};

/**
 * Returns radius * scale clamped to the minimum extent used by BuildPolystarOutline.
 */
float ResolvePolystarRadius(float radius, float scale);

/**
 * Returns true when every numeric field of geometry is finite.
 */
bool ValidatePolystarGeometry(const PolystarGeometry& geometry);

/**
 * Returns true when every input field is finite and every derived radius, vertex count, angle and
 * coordinate envelope evaluated by BuildPolystarOutline stays finite. It validates parameters
 * without generating or storing outline commands; empty point counts are valid.
 */
bool ValidatePolystarDerivedGeometry(const PolystarGeometry& geometry);

/**
 * Returns conservative control-point bounds derived from the parameters without building the
 * outline. Empty outlines succeed with zero bounds; invalid or non-materializable parameters
 * return false without changing outBounds.
 */
bool ResolvePolystarBounds(const PolystarGeometry& geometry, PathBounds* outBounds);

// Returns false when parameters are non-finite, pointCount cannot be converted to safe vertex
// counts, or derived radius/point arithmetic overflows. On success writes the conservative
// outline point upper bound (0 when nothing is emitted) to outPointCount.
bool ComputePolystarPointUpperBound(const PolystarGeometry& geometry, size_t* outPointCount);

/**
 * Emits a closed star or polygon outline to outPath. Fractional star point counts shorten the
 * partial arm and polygon point counts use floor(pointCount). pointCount <= 0, and polygon point
 * counts whose floor is below 3, emit nothing and succeed. Returns false when outPath is null, an
 * input or derived coordinate is non-finite, or pointCount cannot be converted to a safe vertex
 * count; callers must discard any commands already written on failure.
 */
bool BuildPolystarOutline(const PolystarGeometry& geometry, PolystarPathWriter* outPath);

}  // namespace tgfx::evaluation
