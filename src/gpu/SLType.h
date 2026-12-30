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
#include <cstdint>
#include <iterator>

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
  Count,  // Must remain last.
};

inline constexpr size_t SL_TYPE_COUNT = static_cast<size_t>(SLType::Count);

constexpr bool IsValidSLType(SLType type) {
  return static_cast<size_t>(type) < SL_TYPE_COUNT;
}

/// The scalar family a numeric type composes from. The types a shader body never treats as
/// numbers (samplers, void) report None.
enum class TypeFamily : uint8_t {
  None,
  Float,
  Int,
};

/// Everything the compiler derives from a type's identity. One row per SLType: a new type extends
/// this table, the sibling tables checked by the tests, and nothing else.
struct SLTypeInfo {
  SLType type;
  /// 1..4 for a scalar or vector, 0 for the types the stages never index component-wise.
  uint8_t components;
  /// The matrix dimension, 0 for everything that is not a matrix.
  uint8_t dimension;
  TypeFamily family;
  bool sampler;
};

inline constexpr SLTypeInfo SL_TYPE_INFOS[] = {
    // clang-format off
    {SLType::Void,                    0, 0, TypeFamily::None,  false},
    {SLType::Float,                   1, 0, TypeFamily::Float, false},
    {SLType::Float2,                  2, 0, TypeFamily::Float, false},
    {SLType::Float3,                  3, 0, TypeFamily::Float, false},
    {SLType::Float4,                  4, 0, TypeFamily::Float, false},
    {SLType::Float2x2,                0, 2, TypeFamily::Float, false},
    {SLType::Float3x3,                0, 3, TypeFamily::Float, false},
    {SLType::Float4x4,                0, 4, TypeFamily::Float, false},
    {SLType::Half,                    1, 0, TypeFamily::Float, false},
    {SLType::Half2,                   2, 0, TypeFamily::Float, false},
    {SLType::Half3,                   3, 0, TypeFamily::Float, false},
    {SLType::Half4,                   4, 0, TypeFamily::Float, false},
    {SLType::Int,                     1, 0, TypeFamily::Int,   false},
    {SLType::Int2,                    2, 0, TypeFamily::Int,   false},
    {SLType::Int3,                    3, 0, TypeFamily::Int,   false},
    {SLType::Int4,                    4, 0, TypeFamily::Int,   false},
    {SLType::Texture2DSampler,        0, 0, TypeFamily::None,  true},
    {SLType::TextureExternalSampler,  0, 0, TypeFamily::None,  true},
    {SLType::Texture2DRectSampler,    0, 0, TypeFamily::None,  true},
    // clang-format on
};

static_assert(std::size(SL_TYPE_INFOS) == SL_TYPE_COUNT,
              "the SLType set changed; add the new row and extend the sibling tables");

/// The type's spelling, for diagnostics and dumps. The table sits beside SL_TYPE_INFOS so the same
/// count check keeps it covering the whole enum.
inline constexpr const char* SL_TYPE_NAMES[] = {
    // clang-format off
    "Void", "Float", "Float2", "Float3", "Float4",
    "Float2x2", "Float3x3", "Float4x4",
    "Half", "Half2", "Half3", "Half4",
    "Int", "Int2", "Int3", "Int4",
    "Texture2DSampler", "TextureExternalSampler", "Texture2DRectSampler",
    // clang-format on
};
static_assert(std::size(SL_TYPE_NAMES) == SL_TYPE_COUNT,
              "the SLType set changed; add the new row and extend the sibling tables");

constexpr const char* SLTypeName(SLType type) {
  return IsValidSLType(type) ? SL_TYPE_NAMES[static_cast<size_t>(type)] : "Invalid";
}

/// Invalid types have no numeric shape or sampler capabilities.
constexpr const SLTypeInfo& SLTypeInfoOf(SLType type) {
  return SL_TYPE_INFOS[static_cast<size_t>(IsValidSLType(type) ? type : SLType::Void)];
}

/// The component count of a scalar/vector type; 0 for the types the shader stages never index
/// component-wise (matrices, samplers, void).
constexpr size_t SLTypeComponentCount(SLType type) {
  return SLTypeInfoOf(type).components;
}
}  // namespace tgfx
