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
#include "tgfx/core/Path.h"

namespace tgfx {

// Returns evaluation::TrimPathResult::Invalid/Unchanged/Empty/Path. On Invalid or Unchanged,
// outPath is left unchanged; on Empty or Path it is overwritten with the trimmed path and its
// shape metadata refreshed. Null outPath returns Invalid.
evaluation::TrimPathResult TrimVectorPathByLength(const Path& path, float start, float end,
                                                  Path* outPath);

// Measures total contour length of path with the same preflight/overflow checks used by trim.
bool MeasureVectorPathLength(const Path& path, float* outLength);

// Returns true when every point coordinate and conic weight in path is finite.
bool IsFiniteVectorPath(const Path& path);

// Returns the number of stored points in path, or zero when the stored count is negative.
size_t CountVectorPathPoints(const Path& path);

}  // namespace tgfx
