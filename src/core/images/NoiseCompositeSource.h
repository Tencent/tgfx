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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include "tgfx/core/BlendMode.h"

namespace tgfx {
class Image;
class Shader;

/**
 * Describes a deferred Noise composite that may be evaluated directly by a sampling consumer
 * instead of being materialized into a separate window texture first.
 */
struct NoiseCompositeSource {
  std::shared_ptr<Image> source = nullptr;
  std::shared_ptr<Shader> noiseOverlayShader = nullptr;
  BlendMode blendMode = BlendMode::SrcOver;

  bool isValid() const {
    return source != nullptr && noiseOverlayShader != nullptr;
  }
};
}  // namespace tgfx
