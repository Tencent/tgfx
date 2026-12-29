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

enum class NoiseBand { Dark, Bright };

// Creates a rotated three-octave Perlin shader. The caller supplies the content anchor.
std::shared_ptr<Shader> MakeNoiseShader(float size, float scale, float seed);

// Colors one band for Mono or for a single draw of DuoNoiseStyle.
std::shared_ptr<Shader> MakeNoiseBandShader(std::shared_ptr<Shader> noise, float density,
                                            const Color& color, NoiseBand band);

// Combines both colored bands before blending the overlay with the source image.
std::shared_ptr<Shader> MakeDuoNoiseShader(std::shared_ptr<Shader> noise, float density,
                                           const Color& first, const Color& second);

// Keeps the contrast-enhanced Perlin colors within the dark band.
std::shared_ptr<Shader> MakeMultiNoiseShader(std::shared_ptr<Shader> noise, float density,
                                             float opacity);

}  // namespace tgfx
