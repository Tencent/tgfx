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

#include "core/VectorPathTrim.h"
#include <utility>
#include "core/PathKitBridge.h"
#include "core/PathRef.h"

namespace tgfx {

evaluation::TrimPathResult TrimVectorPathByLength(const Path& path, float start, float end,
                                                  Path* outPath) {
  if (outPath == nullptr) {
    return evaluation::TrimPathResult::Invalid;
  }
  pk::SkPath trimmedPath;
  const auto result =
      evaluation::detail::TrimSkPathByLength(PathRef::ReadAccess(path), start, end, &trimmedPath);
  if (result != evaluation::TrimPathResult::Path && result != evaluation::TrimPathResult::Empty) {
    return result;
  }
  PathRef::WriteAccess(*outPath) = std::move(trimmedPath);
  PathRef::UpdateShapeInfo(*outPath);
  return result;
}

bool MeasureVectorPathLength(const Path& path, float* outLength) {
  return evaluation::detail::MeasureSkPathLength(PathRef::ReadAccess(path), outLength);
}

bool IsFiniteVectorPath(const Path& path) {
  return evaluation::detail::IsFinitePathData(PathRef::ReadAccess(path));
}

size_t CountVectorPathPoints(const Path& path) {
  const int count = PathRef::ReadAccess(path).countPoints();
  if (count <= 0) {
    return 0;
  }
  return static_cast<size_t>(count);
}

}  // namespace tgfx
