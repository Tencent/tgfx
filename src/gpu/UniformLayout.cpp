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

Std140Layout Std140LayoutOf(UniformFormat format) {
  const auto index = static_cast<size_t>(format);
  return index < layout_detail::kStd140RowCount ? layout_detail::kStd140Rows[index].layout
                                                : Std140Layout{};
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
