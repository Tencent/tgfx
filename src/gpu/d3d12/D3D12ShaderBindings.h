/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <map>
#include <string>
#include "gpu/ShaderBindingContract.h"

namespace tgfx {
// SM 5.1 DXBC can use virtual registers beyond the SM 5.0 range. Only accept these
// when reflection confirms the exact name and register in space zero.
inline bool ValidateD3D12UniformSlots(const std::map<std::string, unsigned>& slots,
                                      const std::map<std::string, unsigned>& extended = {}) {
  for (const auto& [name, slot] : slots) {
    if (slot < D3D12_SM50_CBUFFER_SLOTS) {
      continue;
    }
    auto found = extended.find(name);
    if (found == extended.end() || found->second != slot) {
      return false;
    }
  }
  return true;
}
}  // namespace tgfx
