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

static_assert(layout_detail::kStd140RowCount ==
                  static_cast<size_t>(UniformFormat::Texture2DRectSampler) + 1,
              "kStd140Rows must carry exactly one row per UniformFormat, in enumeration order");
// Each row must describe the format its index names: reordering the format enum or the table
// independently would silently misalign every block layout, so the pairing is pinned here.
static_assert(layout_detail::kStd140Rows[0].type == SLType::Float);
static_assert(layout_detail::kStd140Rows[1].type == SLType::Float2);
static_assert(layout_detail::kStd140Rows[2].type == SLType::Float3);
static_assert(layout_detail::kStd140Rows[3].type == SLType::Float4);
static_assert(layout_detail::kStd140Rows[4].type == SLType::Float2x2);
static_assert(layout_detail::kStd140Rows[5].type == SLType::Float3x3);
static_assert(layout_detail::kStd140Rows[6].type == SLType::Float4x4);
static_assert(layout_detail::kStd140Rows[7].type == SLType::Int);
static_assert(layout_detail::kStd140Rows[8].type == SLType::Int2);
static_assert(layout_detail::kStd140Rows[9].type == SLType::Int3);
static_assert(layout_detail::kStd140Rows[10].type == SLType::Int4);
static_assert(layout_detail::kStd140Rows[11].type == SLType::Texture2DSampler);
static_assert(layout_detail::kStd140Rows[12].type == SLType::TextureExternalSampler);
static_assert(layout_detail::kStd140Rows[13].type == SLType::Texture2DRectSampler);

Std140Layout Std140LayoutOf(UniformFormat format) {
  return Std140LayoutOf(SLTypeOf(format));
}

SLType SLTypeOf(UniformFormat format) {
  const auto index = static_cast<size_t>(format);
  return index < layout_detail::kStd140RowCount ? layout_detail::kStd140Rows[index].type
                                                : SLType::Void;
}

uint32_t Std140AlignUp(uint32_t offset, uint32_t alignment) {
  if (alignment == 0) {
    return offset;
  }
  return (offset + alignment - 1) / alignment * alignment;
}

}  // namespace tgfx
