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
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "SPIRVProgramBuilder.h"
#include "SPIRVShaderBuilder.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {
namespace {

// Direct builds can bypass IR validation. Increasing bindings need no lookups or scratch table.
template <typename Entry, typename SetOf>
bool CheckBindings(const std::vector<Entry>& entries, SetOf setOf, std::string* error) {
  uint32_t highest = 0;
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto binding = entries[i].binding;
    if (binding > highest) {
      highest = binding;
      continue;
    }
    for (size_t j = 0; j < i; ++j) {
      if (entries[j].binding == binding && setOf(entries[j]) == setOf(entries[i])) {
        return Fail(error, "descriptor set " + std::to_string(setOf(entries[i])) + " binding " +
                               std::to_string(binding) + " is declared twice");
      }
    }
  }
  return true;
}

}  // namespace

bool SPIRVProgramBuilder::Build(const ProgramIR& program, SPIRVProgramModules* modules,
                                std::string* error, const OperatorBundle* operatorBundle) {
  if (modules == nullptr) {
    return Fail(error, "the SPIR-V program modules are null");
  }
  *modules = {};
  auto uniformSet = [](const UniformBlockIR& block) {
    return UniformDescriptorSet(block.stage == ShaderStage::Vertex);
  };
  auto textureSet = [](const SamplerIR&) { return TEXTURE_DESCRIPTOR_SET; };
  if (!CheckBindings(program.interface.uniformBlocks, uniformSet, error) ||
      !CheckBindings(program.interface.samplers, textureSet, error)) {
    return false;
  }
  modules->vertex = SPIRVShaderBuilder::Build(program, ShaderStage::Vertex, error, operatorBundle);
  if (modules->vertex.empty()) {
    return false;
  }
  modules->fragment =
      SPIRVShaderBuilder::Build(program, ShaderStage::Fragment, error, operatorBundle);
  return !modules->fragment.empty();
}

}  // namespace tgfx
