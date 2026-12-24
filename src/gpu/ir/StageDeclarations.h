/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <vector>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// One stage's declaration list, in emission order. The walk, the ordering and the name resolution
/// live here once; each printer only spells the entries in its own language.
struct StageDeclarations {
  /// The stage's uniform block members.
  std::vector<UniformIR> uniforms = {};
  /// The vertex stage's per-vertex and per-instance inputs.
  const std::vector<AttributeIR>& attributes;
  /// The stage's varyings: vertex-side outputs and fragment-side inputs.
  const std::vector<VaryingIR>& varyings;
  /// The fragment stage's texture samplers.
  const std::vector<SamplerIR>& samplers;
};

/// Only uniforms need filtering. The other lists borrow the interface for the duration of printing.
inline StageDeclarations CollectStageDeclarations(const InterfaceIR& interface, ShaderStage stage) {
  static const std::vector<AttributeIR> noAttributes;
  static const std::vector<SamplerIR> noSamplers;
  StageDeclarations declarations = {
      {},
      stage == ShaderStage::Vertex ? interface.attributes : noAttributes,
      interface.varyings,
      stage == ShaderStage::Fragment ? interface.samplers : noSamplers};
  for (const auto& uniform : interface.uniforms) {
    if (uniform.stage == stage) {
      declarations.uniforms.push_back(uniform);
    }
  }
  return declarations;
}

StageDeclarations CollectStageDeclarations(const InterfaceIR&&, ShaderStage) = delete;

}  // namespace tgfx
