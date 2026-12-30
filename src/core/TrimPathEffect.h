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

#pragma once

#include "tgfx/core/PathEffect.h"

namespace tgfx {
class TrimPathEffect : public PathEffect {
 public:
  TrimPathEffect(float start, float end, bool clearOnFailure = false)
      : start(start), end(end), clearOnFailure(clearOnFailure) {
  }

  static std::shared_ptr<PathEffect> MakeForVectorTrim(float start, float end);

  bool filterPath(Path* path) const override;

 private:
  float start = 0.0f;
  float end = 1.0f;
  bool clearOnFailure = false;
};
}  // namespace tgfx
