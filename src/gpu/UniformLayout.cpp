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
