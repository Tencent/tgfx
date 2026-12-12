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

#include <algorithm>
#include <cstdint>
#include "gpu/BackingFit.h"
#include "tgfx/core/SamplingOptions.h"

namespace tgfx {
class Context;

/**
 * Arguments passed to create a TextureProxy.
 */
class TPArgs {
 public:
  TPArgs() = default;

  TPArgs(Context* context, uint32_t renderFlags, bool mipmapped, float drawScale,
         BackingFit backingFit = BackingFit::Approx)
      : context(context), renderFlags(renderFlags), mipmapped(mipmapped), backingFit(backingFit) {
    setDrawScale(drawScale);
  }

  TPArgs(Context* context, uint32_t renderFlags, bool mipmapped, float drawScaleX, float drawScaleY,
         BackingFit backingFit)
      : context(context), renderFlags(renderFlags), mipmapped(mipmapped), backingFit(backingFit) {
    setDrawScale(drawScaleX, drawScaleY);
  }

  void setDrawScale(float scale) {
    drawScale = scale;
    drawScaleX = scale;
    drawScaleY = scale;
  }

  void setDrawScale(float scaleX, float scaleY) {
    drawScaleX = scaleX;
    drawScaleY = scaleY;
    drawScale = std::max(scaleX, scaleY);
  }

  /**
   * The context to create the texture proxy.
   */
  Context* context = nullptr;

  /**
   * The render flags to create the texture proxy.
   */
  uint32_t renderFlags = 0;

  /**
   * Specifies whether the texture proxy should be mipmapped. This may be ignored if the associated
   * image already has preset mipmaps.
   */
  bool mipmapped = false;

  /**
   * Specifies whether the texture size should be approximated based on the width and height.
   */
  BackingFit backingFit = BackingFit::Approx;

  /**
   * Maximum recommended scale for producers that can only choose one quality level. The per-axis
   * values preserve anisotropic minification.
   */
  float drawScale = 1.0f;
  float drawScaleX = 1.0f;
  float drawScaleY = 1.0f;
};
}  // namespace tgfx
