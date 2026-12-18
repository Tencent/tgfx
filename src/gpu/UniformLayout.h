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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include "gpu/SLType.h"
#include "gpu/Uniform.h"

namespace tgfx {

/// One std140 layout row: the footprint of a single element and the stride between array elements.
struct Std140Layout {
  uint32_t size = 0;         // The bytes one element occupies (a vec3 occupies 12).
  uint32_t alignment = 0;    // The base alignment (a vec3 aligns to 16).
  uint32_t arrayStride = 0;  // The bytes between array elements (a vec3 array strides 16).
};

/// The table is the compile-time source of every block layout: an array uniform's field derives
/// its element stride from these rows, so the upload and the block cannot disagree about it.
namespace layout_detail {

struct Std140Row {
  SLType type = SLType::Void;
  Std140Layout layout = {};
};

// Indexed by the format's pinned value (see the static_assert in Uniform.h): one row per
// enumerator, in enumeration order. Adding a format means adding a row here.
inline constexpr Std140Row STD140_ROWS[] = {
    {SLType::Float, {4, 4, 16}},   // Float
    {SLType::Float2, {8, 8, 16}},  // Float2
    // std140 packs a vec3 in 12 bytes; MSL and WGSL give it 16. Validation refuses a vec3 whose
    // next member would land on +12, so the difference never reaches a shader.
    {SLType::Float3, {12, 16, 16}},        // Float3
    {SLType::Float4, {16, 16, 16}},        // Float4
    {SLType::Float2x2, {32, 16, 32}},      // Float2x2
    {SLType::Float3x3, {48, 16, 48}},      // Float3x3
    {SLType::Float4x4, {64, 16, 64}},      // Float4x4
    {SLType::Int, {4, 4, 16}},             // Int
    {SLType::Int2, {8, 8, 16}},            // Int2
    {SLType::Int3, {12, 16, 16}},          // Int3
    {SLType::Int4, {16, 16, 16}},          // Int4
    {SLType::Texture2DSampler, {}},        // Texture2DSampler: a binding, not a block member
    {SLType::TextureExternalSampler, {}},  // TextureExternalSampler
    {SLType::Texture2DRectSampler, {}},    // Texture2DRectSampler
};

inline constexpr size_t STD140_ROW_COUNT = sizeof(STD140_ROWS) / sizeof(STD140_ROWS[0]);

}  // namespace layout_detail

/// The one layout table. A type without a block footprint (Void, Half, a sampler) returns a zero
/// row; callers treat size == 0 as "this type is not a uniform member".
constexpr Std140Layout Std140LayoutOf(SLType type) {
  // An unsigned integer takes the std140 footprint of the signed one of its width: the CPU side
  // stores both as 32-bit words, so it carries no format of its own.
  switch (type) {
    case SLType::Uint:
      type = SLType::Int;
      break;
    case SLType::Uint2:
      type = SLType::Int2;
      break;
    case SLType::Uint3:
      type = SLType::Int3;
      break;
    case SLType::Uint4:
      type = SLType::Int4;
      break;
    default:
      break;
  }
  for (const auto& row : layout_detail::STD140_ROWS) {
    if (row.type == type) {
      return row.layout;
    }
  }
  return {};
}

Std140Layout Std140LayoutOf(UniformFormat format);

/// The SLType one uniform format stores; Void outside the known set.
SLType SLTypeOf(UniformFormat format);

/// Aligns a byte offset to the given base alignment (a no-op for alignment 0).
uint32_t Std140AlignUp(uint32_t offset, uint32_t alignment);

}  // namespace tgfx
