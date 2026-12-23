/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "TrimPathEffect.h"
#include "PathKitBridge.h"
#include "core/PathRef.h"
#include "geometry_evaluation/PathAlgorithms.h"

namespace tgfx {

namespace {
std::shared_ptr<PathEffect> MakeTrimEffect(float start, float end, bool clearOnFailure) {
  if (tgfx::evaluation::ClassifyTrimRange(start, end) !=
      tgfx::evaluation::TrimRangeClass::NeedsEvaluation) {
    return nullptr;
  }
  return std::shared_ptr<PathEffect>(new TrimPathEffect(start, end, clearOnFailure));
}
}  // namespace

std::shared_ptr<PathEffect> PathEffect::MakeTrim(float start, float end) {
  return MakeTrimEffect(start, end, false);
}

std::shared_ptr<PathEffect> TrimPathEffect::MakeForVectorTrim(float start, float end) {
  return MakeTrimEffect(start, end, true);
}

bool TrimPathEffect::filterPath(Path* path) const {
  if (path == nullptr) {
    return false;
  }

  pk::SkPath result;
  const auto trimResult =
      tgfx::evaluation::detail::TrimSkPathByLength(PathRef::ReadAccess(*path), start, end, &result);
  switch (trimResult) {
    case tgfx::evaluation::TrimPathResult::Invalid:
      if (clearOnFailure) {
        path->reset();
        return true;
      }
      return false;
    case tgfx::evaluation::TrimPathResult::Unchanged:
      return true;
    case tgfx::evaluation::TrimPathResult::Empty:
      path->reset();
      return true;
    case tgfx::evaluation::TrimPathResult::Path:
      PathRef::WriteAccess(*path) = result;
      return true;
  }
  if (clearOnFailure) {
    path->reset();
    return true;
  }
  return false;
}

}  // namespace tgfx
