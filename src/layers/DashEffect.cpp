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

#include "DashEffect.h"
#include <cmath>
#include "geometry_evaluation/PathAlgorithms.h"

namespace tgfx {

std::shared_ptr<PathEffect> CreateDashPathEffect(const std::vector<float>& dashes, float dashOffset,
                                                 bool adaptive, const Stroke& stroke) {
  if (!std::isfinite(dashOffset)) {
    return nullptr;
  }
  tgfx::evaluation::DashPattern dashPattern = {};
  const auto result = tgfx::evaluation::ResolveDashPattern(
      dashes, stroke.width, stroke.cap == LineCap::Square, adaptive, &dashPattern);
  if (result != tgfx::evaluation::DashPatternResult::Pattern) {
    return nullptr;
  }
  return PathEffect::MakeDash(dashPattern.intervals.data(),
                              static_cast<int>(dashPattern.intervals.size()), dashOffset,
                              dashPattern.mode == tgfx::evaluation::DashMode::Adaptive);
}

}  // namespace tgfx
