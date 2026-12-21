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
  uint32_t size = 0;          // The bytes one element occupies (a vec3 occupies 12).
  uint32_t alignment = 0;     // The base alignment (a vec3 aligns to 16).
  uint32_t arrayStride = 0;   // The bytes between array elements (a vec3 array strides 16).
  uint32_t matrixStride = 0;  // Distance between matrix columns.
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
    // std140 packs a vec3 in 12 bytes. MSL gives a float3 16, so the MSL shell spells such a member
    // packed and pads the one after it back onto this offset; WGSL already matches std140.
    {SLType::Float3, {12, 16, 16}},        // Float3
    {SLType::Float4, {16, 16, 16}},        // Float4
    {SLType::Float2x2, {32, 16, 32, 16}},  // Float2x2
    {SLType::Float3x3, {48, 16, 48, 16}},  // Float3x3
    {SLType::Float4x4, {64, 16, 64, 16}},  // Float4x4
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
  for (const auto& row : layout_detail::STD140_ROWS) {
    if (row.type == type) {
      return row.layout;
    }
  }
  return {};
}

Std140Layout Std140LayoutOf(UniformFormat format);

/// Whether an array member's std140 stride exceeds the element's natural size, so a shell that
/// strides an array by that natural size has to widen the element to reproduce the stride. Only the
/// scalar and two-component types qualify: a three-component vector already strides at 16 in MSL,
/// WGSL rounds an array stride up to the element's alignment, and a matrix keeps its own column
/// stride.
constexpr bool Std140ArrayNeedsWidening(SLType type, uint32_t count) {
  if (count < 2) {
    return false;
  }
  return type == SLType::Float || type == SLType::Float2 || type == SLType::Int ||
         type == SLType::Int2;
}

/// The four-component type an array element widens to: its 16-byte stride is the std140 stride of
/// every element type that widens.
constexpr SLType Std140WidenedElement(SLType type) {
  return type == SLType::Int || type == SLType::Int2 ? SLType::Int4 : SLType::Float4;
}

/// The components a widened element's logical value reads from: a scalar takes one, a
/// two-component vector takes two. The names are the same in every shell.
constexpr const char* Std140WidenedComponents(SLType type) {
  return type == SLType::Float2 || type == SLType::Int2 ? "xy" : "x";
}

/// The SLType one uniform format stores; Void outside the known set.
SLType SLTypeOf(UniformFormat format);

/// Aligns a byte offset to the given base alignment (a no-op for alignment 0).
uint32_t Std140AlignUp(uint32_t offset, uint32_t alignment);

/// A zero size indicates an invalid count, type or block size, including final padding.
struct Std140Member {
  uint32_t offset = 0;
  uint32_t size = 0;
};
Std140Member PlaceStd140Member(uint32_t cursor, Std140Layout layout, uint32_t count);

}  // namespace tgfx
