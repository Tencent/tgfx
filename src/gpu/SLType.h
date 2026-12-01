/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include <cstddef>

namespace tgfx {
/**
 * Types of shader-language-specific boxed variables we can create.
 */
enum class SLType {
  Void,
  Float,
  Float2,
  Float3,
  Float4,
  Float2x2,
  Float3x3,
  Float4x4,
  Half,
  Half2,
  Half3,
  Half4,
  Int,
  Int2,
  Int3,
  Int4,
  Texture2DSampler,
  TextureExternalSampler,
  Texture2DRectSampler,
};

/// The component count of a scalar/vector type; 0 for the types the shader stages never index
/// component-wise (matrices, samplers, void). The single table the validators and the backends
/// read instead of each spelling the same switch.
constexpr size_t SLTypeComponentCount(SLType type) {
  switch (type) {
    case SLType::Float:
    case SLType::Half:
    case SLType::Int:
      return 1;
    case SLType::Float2:
    case SLType::Half2:
    case SLType::Int2:
      return 2;
    case SLType::Float3:
    case SLType::Half3:
    case SLType::Int3:
      return 3;
    case SLType::Float4:
    case SLType::Half4:
    case SLType::Int4:
      return 4;
    default:
      // Matrices and samplers never take part in the component-wise checks.
      return 0;
  }
}
}  // namespace tgfx
