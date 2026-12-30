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

#include <cstdint>
#include <optional>
#include <vector>

namespace tgfx::RootSignatureKey {

inline void AppendUInt(std::vector<uint8_t>& key, uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8) {
    key.push_back(static_cast<uint8_t>(value >> shift));
  }
}

// A missing stage has no root parameter. Its encoding must be distinct from every register.
inline void AppendRegister(std::vector<uint8_t>& key, std::optional<uint32_t> slot) {
  key.push_back(slot.has_value() ? 1 : 0);
  if (slot) {
    AppendUInt(key, *slot);
  }
}

}  // namespace tgfx::RootSignatureKey
