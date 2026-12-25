/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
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

#include "core/utils/Log.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

/**
 * Returns the coordinate transform a blur parent maps its tap step through. A blur child is
 * declared with exactly one transform, so a missing child or another count leaves the parent
 * without a step to map: the failure is logged and the caller must stop writing uniforms, which
 * makes the draw skip instead of reading a stale block.
 * @param child  The blur parent's child processor.
 * @param what   The caller's name, for the log line.
 */
inline const CoordTransform* GetChildCoordTransform(const FragmentProcessor* child,
                                                    const char* what) {
  if (child == nullptr) {
    LOGE("%s: the blur child is missing", what);
    return nullptr;
  }
  const auto count = child->numCoordTransforms();
  if (count != 1) {
    LOGE("%s: the blur child declares %zu coordinate transforms, expected 1", what, count);
    return nullptr;
  }
  return child->coordTransform(0);
}

}  // namespace tgfx
