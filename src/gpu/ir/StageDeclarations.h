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

#include <string>
#include <utility>
#include <vector>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// One stage's declaration list, in emission order. The walk, the ordering and the name resolution
/// live here once; each printer only spells the entries in its own language.
struct StageDeclarations {
  /// The stage's uniform block members.
  std::vector<UniformIR> uniforms = {};
  /// The vertex stage's per-vertex and per-instance inputs.
  std::vector<AttributeIR> attributes = {};
  /// The stage's varyings: vertex-side outputs and fragment-side inputs.
  std::vector<VaryingIR> varyings = {};
  /// The fragment stage's texture samplers.
  std::vector<SamplerIR> samplers = {};
};

/// The pipeline slots the interface assigns. The shader text and the pipeline description both
/// read this mapping, so they cannot disagree about which slot a name occupies.
struct InterfaceLayout {
  struct BlockSlot {
    std::string name = {};
    uint32_t binding = 0;
    ShaderStage stage = ShaderStage::Fragment;
  };
  std::vector<BlockSlot> uniformBlocks = {};
  std::vector<std::pair<std::string, uint32_t>> textureSamplers = {};
  std::vector<uint32_t> attributeLocations = {};
};

/// Collects the slots a pipeline needs from the interface alone: the stage blocks in stage order,
/// the samplers and the attribute locations in declaration order.
inline InterfaceLayout LayoutOf(const InterfaceIR& interface) {
  InterfaceLayout layout = {};
  for (const auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    for (const auto& block : interface.uniformBlocks) {
      if (block.stage == stage) {
        layout.uniformBlocks.push_back({block.name, block.binding, block.stage});
        break;
      }
    }
  }
  for (const auto& sampler : interface.samplers) {
    layout.textureSamplers.emplace_back(sampler.name, sampler.binding);
  }
  for (const auto& attribute : interface.attributes) {
    layout.attributeLocations.push_back(attribute.location);
  }
  return layout;
}

/// Collects one stage's declarations from the program interface.
inline StageDeclarations CollectStageDeclarations(const InterfaceIR& interface, ShaderStage stage) {
  StageDeclarations declarations = {};
  for (const auto& uniform : interface.uniforms) {
    if (uniform.stage == stage) {
      declarations.uniforms.push_back(uniform);
    }
  }
  if (stage == ShaderStage::Vertex) {
    declarations.attributes = interface.attributes;
  }
  declarations.varyings = interface.varyings;
  if (stage == ShaderStage::Fragment) {
    declarations.samplers = interface.samplers;
  }
  return declarations;
}

}  // namespace tgfx
