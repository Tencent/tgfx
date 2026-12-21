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

#include "gpu/UniformLayout.h"

namespace tgfx {

static_assert(layout_detail::STD140_ROW_COUNT ==
                  static_cast<size_t>(UniformFormat::Texture2DRectSampler) + 1,
              "STD140_ROWS must carry exactly one row per UniformFormat, in enumeration order");
// Each row must describe the format its index names: reordering the format enum or the table
// independently would silently misalign every block layout, so the pairing is pinned here.
static_assert(layout_detail::STD140_ROWS[0].type == SLType::Float);
static_assert(layout_detail::STD140_ROWS[1].type == SLType::Float2);
static_assert(layout_detail::STD140_ROWS[2].type == SLType::Float3);
static_assert(layout_detail::STD140_ROWS[3].type == SLType::Float4);
static_assert(layout_detail::STD140_ROWS[4].type == SLType::Float2x2);
static_assert(layout_detail::STD140_ROWS[5].type == SLType::Float3x3);
static_assert(layout_detail::STD140_ROWS[6].type == SLType::Float4x4);
static_assert(layout_detail::STD140_ROWS[7].type == SLType::Int);
static_assert(layout_detail::STD140_ROWS[8].type == SLType::Int2);
static_assert(layout_detail::STD140_ROWS[9].type == SLType::Int3);
static_assert(layout_detail::STD140_ROWS[10].type == SLType::Int4);
static_assert(layout_detail::STD140_ROWS[11].type == SLType::Texture2DSampler);
static_assert(layout_detail::STD140_ROWS[12].type == SLType::TextureExternalSampler);
static_assert(layout_detail::STD140_ROWS[13].type == SLType::Texture2DRectSampler);

Std140Layout Std140LayoutOf(UniformFormat format) {
  return Std140LayoutOf(SLTypeOf(format));
}

SLType SLTypeOf(UniformFormat format) {
  const auto index = static_cast<size_t>(format);
  return index < layout_detail::STD140_ROW_COUNT ? layout_detail::STD140_ROWS[index].type
                                                 : SLType::Void;
}

uint32_t Std140AlignUp(uint32_t offset, uint32_t alignment) {
  if (alignment == 0) {
    return offset;
  }
  return (offset + alignment - 1) / alignment * alignment;
}

Std140Member PlaceStd140Member(uint32_t cursor, Std140Layout layout, uint32_t count) {
  if (!layout.size || !count) {
    return {};
  }
  const auto alignment = count > 1 ? 16u : layout.alignment;
  const auto size = count > 1 ? static_cast<uint64_t>(layout.arrayStride) * count : layout.size;
  // A valid block must still fit after rounding its end up to 16 bytes.
  constexpr uint32_t maxBlock = UINT32_MAX - 15;
  if (cursor > maxBlock) {
    return {};
  }
  const auto offset = Std140AlignUp(cursor, alignment);
  if (size > maxBlock - offset) {
    return {};
  }
  return {offset, static_cast<uint32_t>(size)};
}

}  // namespace tgfx
