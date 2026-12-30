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

#include <string_view>
#include "tgfx/gpu/ShaderModule.h"

namespace tgfx {
// A borrowed view of the only payload consumed by the selected shader format.
struct ShaderPayload {
  std::string_view bytes;
  bool isText = false;
};

inline ShaderPayload GetShaderPayload(const ShaderModuleDescriptor& descriptor) {
  switch (descriptor.format) {
    case ShaderCodeFormat::GLSL:
    case ShaderCodeFormat::MSL:
    case ShaderCodeFormat::WGSL:
    case ShaderCodeFormat::HLSL:
      return {descriptor.code, true};
    case ShaderCodeFormat::SPIRV:
    case ShaderCodeFormat::METALLIB:
    case ShaderCodeFormat::DXBC: {
      const auto& data = descriptor.binaryData;
      if (data.empty()) {
        return {};
      }
      return {{reinterpret_cast<const char*>(data.data()), data.size()}, false};
    }
  }
  return {};
}
}  // namespace tgfx
