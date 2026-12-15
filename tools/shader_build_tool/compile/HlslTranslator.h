/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "compile/ShaderStage.h"

namespace tgfx {

/// Translates SPIR-V binary to Direct3D HLSL (shader model 5.0) via spirv-cross. The result keeps
/// the tgfx binding contract the D3D12 backend expects: each uniform block binds register(bN) with
/// N equal to its logical binding point, and each combined sampler i binds register(t{i}) with
/// register(s{i}) pinned to the same index. The clip-space y axis is flipped, as Direct3D and
/// Metal need.
std::string TranslateToHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage,
                            std::string* error);

}  // namespace tgfx
