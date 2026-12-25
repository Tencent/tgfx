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

#include <array>
#include <cstdint>
#include "tgfx/core/Path.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Size.h"
#include "tgfx/layers/StrokeAlign.h"

namespace tgfx {
class PathEffect;
class Stroke;

namespace evaluation {
struct PathGeometry;
}

enum class StrokeCoverageOp : uint8_t { None, IntersectOriginal, DifferenceOriginal };
enum class StrokeClipMode : uint8_t { None, ClipOriginal, ClipInverseOriginal };
enum class StrokeCoverageResult : uint8_t { Empty, Built, Failed };

struct StrokeAlignmentPlan {
  float widthScale = 1.0f;
  StrokeCoverageOp coverage = StrokeCoverageOp::None;
  StrokeClipMode clipMode = StrokeClipMode::None;
};

/**
 * Maps stroke width and alignment through the shared alignment plan. Non-positive widths return a
 * valid no-stroke plan with widthScale 0. Returns false without changing outPlan for null output,
 * non-finite width or an unknown alignment.
 */
bool PlanStrokeAlignment(float strokeWidth, StrokeAlign align, StrokeAlignmentPlan* outPlan);

/**
 * Materializes the aligned stroke coverage outline for callers that cannot apply clipping or
 * masking, such as adaptive dashes and external exporters. Rendering code that can clip or mask
 * should prefer stroking at plan.widthScale and clipping with originalPath (Inside) or with its
 * inverse (Outside) as plan.clipMode specifies.
 *
 * An optional pathEffect is applied before expanding the stroke by plan.widthScale. Inside
 * intersects the expanded stroke with originalPath, Outside subtracts originalPath, and Center
 * keeps the expanded stroke. The result keeps the fill rule of the expanded or boolean path;
 * callers must not assume an EvenOdd fill rule.
 *
 * Returns Empty for legal no ink (non-positive width, empty path or empty effect result) without
 * changing outPath. Returns Failed for null output, invalid input, effect rejection or boolean
 * failure, also without changing outPath.
 */
StrokeCoverageResult BuildStrokeCoveragePath(const Stroke& stroke, const Path& originalPath,
                                             const PathEffect* pathEffect, StrokeAlign align,
                                             Path* outPath);

/**
 * Builds a rounded rectangle outline centered at center. cornerRoundness holds the radius for each
 * corner in [top-left, top-right, bottom-right, bottom-left] order, applied to both axes. Width
 * and height are clamped to a small positive extent. Returns false without changing outPath when
 * outPath is null or an input value is non-finite.
 */
bool MakeRectangleOutline(const Point& center, const Size& size,
                          const std::array<float, 4>& cornerRoundness, bool reversed,
                          Path* outPath);

/**
 * Clamps each ellipse axis to a small positive extent. Returns false without changing outSize when
 * outSize is null or an axis is non-finite.
 */
bool ResolveEllipseExtent(const Size& size, Size* outSize);

/**
 * Builds a clamped ellipse outline starting at the top vertex, clockwise unless reversed.
 * Returns false without changing outPath for null output, non-finite input or collapsed bounds.
 */
bool MakeEllipseOutline(const Point& center, const Size& size, bool reversed, Path* outPath);

/**
 * Normalizes per-corner radii for sortedBounds. A corner with a negative component becomes (0, 0),
 * adjacent radii are scaled down proportionally when they overflow the shared edge, and radii
 * absorbed by float addition are cleared. radii are ordered [top-left, top-right, bottom-right,
 * bottom-left]. Returns false without changing outRadii when outRadii is null or an input value is
 * non-finite or overflows.
 */
bool NormalizeRRectRadii(const Rect& sortedBounds, const std::array<Point, 4>& radii,
                         std::array<Point, 4>* outRadii);

/**
 * Converts a shared vector path geometry into a TGFX Path, preserving its fill rule.
 * @param geometry the shared vector path geometry to convert.
 * @param outPath destination path; left unchanged when conversion fails.
 * @return true when conversion succeeds; false for a null outPath, invalid geometry data or an
 * unknown fill rule.
 */
bool MakePathFromVectorGeometry(const evaluation::PathGeometry& geometry, Path* outPath);

/**
 * Converts a TGFX Path into a shared vector path geometry, preserving its fill rule, verbs and
 * conic weights.
 * @param path source TGFX path to convert.
 * @param outGeometry destination geometry; left unchanged when conversion fails.
 * @return true when conversion succeeds; false for a null outGeometry, unknown fill rule or
 * non-finite path data.
 */
bool MakeVectorGeometryFromPath(const Path& path, evaluation::PathGeometry* outGeometry);
}  // namespace tgfx
