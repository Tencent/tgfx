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

#include "tgfx/core/Shader.h"

namespace tgfx {

enum class NoisePaintMode { Raw, Mono, Duo, Multi };

struct NoisePaint {
  NoisePaintMode mode = NoisePaintMode::Raw;
  float density = 0;
  Color firstColor = {};
  Color secondColor = {};
  float opacity = 1;
};

/**
 * Creates the rotated Perlin lattice shared by NoiseStyle and NoiseFilter. An optional paint
 * maps a single noise sample to the colored overlay before the caller applies its anchor.
 */
std::shared_ptr<Shader> MakeNoiseShader(float size, float scale, float seed,
                                        const NoisePaint& paint = {});

}  // namespace tgfx
