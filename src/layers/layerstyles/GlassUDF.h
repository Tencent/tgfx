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

#include "gpu/proxies/TextureProxy.h"
#include "layers/processors/GlassUDFTentBlurFragmentProcessor.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

// Cap of the tent blur radius in UDF pixels, shared by the callers that clamp their requested
// radii and the generation that applies them, so the two sides can never drift apart.
constexpr int GlassUDFMaxTentRadius = 64;

/**
 * Computes the UDF core scale while preserving the device texture limit. The short-side texel floor
 * is best-effort: for extreme aspect ratios the whole-shape limit wins, accepting a lower short-side
 * resolution instead of requesting an unallocatable texture.
 */
float CalculateGlassUDFScale(float maxDimension, float minDimension, float maxAllowedDimension,
                             float minShortSideTexels);

/**
 * Everything GenerateGlassUDFTexture needs to build one UDF field. GlassStyle assembles this while
 * recording, where no GPU context exists yet, and the refraction filter turns it into a texture at
 * playback time.
 */
struct GlassUDFRequest {
  /**
   * The source image to blur into the UDF: the optical base field when available, otherwise the
   * painted coverage image.
   */
  std::shared_ptr<Image> source = nullptr;

  /**
   * Size of the UDF core in field-source pixels. The source is resampled to it before the window
   * below is taken, so every window shares one grid.
   */
  int coreWidth = 0;
  int coreHeight = 0;

  /**
   * The window of the full UDF space to generate, in UDF pixels.
   */
  Rect textureRect = {};

  /**
   * The tent blur radius in UDF pixels, per axis.
   */
  Point radius = {};

  /**
   * Returns true when the source, core size, window and finite radius are valid and the radius
   * stays within the supported tent cap. Checked while recording so an unusable request never
   * reaches playback.
   */
  bool isValid() const;
};

/**
 * Blurs the requested window of the source image with tent kernels and returns one RGBA8 texture
 * carrying the refraction field. Coordinates remain in the full UDF space. Returns nullptr when the
 * request is unusable or a render target cannot be allocated.
 */
std::shared_ptr<TextureProxy> GenerateGlassUDFTexture(Context* context,
                                                      const GlassUDFRequest& request);

}  // namespace tgfx
