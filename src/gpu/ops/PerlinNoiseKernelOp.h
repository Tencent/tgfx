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

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the Perlin noise kernel, whose truth is
/// src/gpu/shaders/glsl/fn/effects/tgxx_perlin_noise.inc (OpSignatureTest locks the two):
///   vec4 tgxxPerlinNoise(sampler2D permSampler, sampler2D noiseSampler, highp vec2 texCoord,
///                        vec2 baseFrequency, vec2 stitchData, int numOctaves,
///                        int noiseType, int stitchTiles)
/// Consumed by GLSLPerlinNoiseFragmentProcessor; the values come from its emitCode (samplers,
/// coordinate, uniforms) and its onSetData (the two vec2 uploads).
struct PerlinNoiseKernelOp {
#define TGFX_PERLIN_INPUTS(X) \
  X(Texture2D, permSampler)   \
  X(Texture2D, noiseSampler)  \
  X(Float2, texCoord)         \
  X(Float2, baseFrequency)    \
  X(Float2, stitchData)       \
  X(Int1, numOctaves)         \
  X(Int1, noiseType)          \
  X(Int1, stitchTiles)

  TGFX_OP_DEFINE(TGFX_PERLIN_INPUTS, Float4, PerlinNoiseKernel, "tgxxPerlinNoise",
                 "fn/effects/tgxx_perlin_noise.inc")
};
#undef TGFX_PERLIN_INPUTS

}  // namespace tgfx
