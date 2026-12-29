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

#include "core/PathAlgorithms.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-conversion"
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#include <include/core/SkPath.h>
#pragma clang diagnostic pop

namespace tgfx::evaluation::detail {

bool BuildRectangleOutlineSkPath(float centerX, float centerY, float width, float height,
                                 const CornerRoundness& cornerRoundness, bool reversed,
                                 pk::SkPath* outPath);
bool BuildEllipseOutlineSkPath(float centerX, float centerY, float width, float height,
                               bool reversed, pk::SkPath* outPath);
bool MeasureSkPathLength(const pk::SkPath& path, float* outLength);
// Returns true when every point coordinate and conic weight in path is finite.
bool IsFinitePathData(const pk::SkPath& path);
TrimPathResult TrimSkPathByLength(const pk::SkPath& path, float start, float end,
                                  pk::SkPath* outPath);
// Converts a valid PathGeometry into outPath. Returns false without changing outPath when outPath
// is null or the geometry is malformed or non-finite.
bool PathGeometryToSkPath(const PathGeometry& geometry, pk::SkPath* outPath);
// Copies a finite PathKit path into outGeometry after reserving its verb and point counts.
// Returns false without changing outGeometry when outGeometry is null, the fill type is unknown,
// any coordinate/weight is non-finite, or the converted counts exceed MaxPathGeometryPointCount.
bool SkPathToPathGeometry(const pk::SkPath& path, PathGeometry* outGeometry);

}  // namespace tgfx::evaluation::detail
