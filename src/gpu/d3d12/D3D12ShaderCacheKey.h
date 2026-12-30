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

#include <functional>
#include <map>
#include <string>
#include "gpu/ShaderPayload.h"

namespace tgfx {
struct D3D12ShaderCacheKey {
  explicit D3D12ShaderCacheKey(const ShaderModuleDescriptor& descriptor)
      : stage(descriptor.stage), format(descriptor.format),
        payload(GetShaderPayload(descriptor).bytes), uniformSlots(descriptor.uniformSlots) {
  }

  ShaderStage stage;
  ShaderCodeFormat format;
  std::string payload;
  std::map<std::string, unsigned> uniformSlots;

  bool operator==(const D3D12ShaderCacheKey& other) const {
    return stage == other.stage && format == other.format && payload == other.payload &&
           uniformSlots == other.uniformSlots;
  }
};

struct D3D12ShaderCacheKeyHash {
  size_t operator()(const D3D12ShaderCacheKey& key) const noexcept {
    size_t hash = std::hash<std::string>{}(key.payload);
    hash ^= static_cast<size_t>(key.stage) * 0x9E3779B97F4A7C15ull;
    hash ^= static_cast<size_t>(key.format) * 0xC2B2AE3D27D4EB4Full;
    for (const auto& entry : key.uniformSlots) {
      hash ^= std::hash<std::string>{}(entry.first) * 0x9E3779B97F4A7C15ull;
      hash ^= static_cast<size_t>(entry.second) * 0xC2B2AE3D27D4EB4Full;
    }
    return hash;
  }
};
}  // namespace tgfx
