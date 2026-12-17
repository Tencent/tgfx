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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include <unordered_map>
#include "gpu/ir/ProgramIRState.h"

namespace tgfx {

/// The interface declaration table of one program: the vertex attributes, the varyings, the
/// uniform block members with their std140 layout, and the samplers. Each kind is keyed by name,
/// so a repeat declaration and a lookup never scan the interface lists, and the counters assign
/// the location, binding and offset a new declaration takes.
class ProgramIRDeclarations {
 public:
  explicit ProgramIRDeclarations(ProgramIRState* state);

  ValueID AddAttribute(AttributeIR attribute);
  ValueID AddVarying(VaryingIR varying);
  ValueID AddUniform(UniformIR uniform);

  /// Names the stage's uniform block. A runtime effect's shader spells its own block, and the
  /// shells print that name so the module and the pipeline agree; an empty name leaves the
  /// contract name in place. The block is created when the stage has none yet.
  /// @param stage The stage the block belongs to.
  /// @param name  The name the shader declared.
  void NameUniformBlock(ShaderStage stage, const std::string& name);
  ValueID AddOpUniform(const std::string& baseName, SLType type, ShaderStage stage, uint32_t count);
  ValueID AddSampler(SamplerIR sampler);

  /// Sets the processor context AddOpUniform registers under: the owner index and the name suffix
  /// the program assigns.
  void EnterProcessor(uint32_t ownerIndex, std::string suffix);

  ValueID FindAttribute(const std::string& name) const;
  ValueID FindUniform(const std::string& name) const;
  const UniformIR* FindUniformByValue(ValueID id) const;

  const InterfaceIR& Interface() const {
    return state->ir.interface;
  }

 private:
  UniformBlockIR& EnsureUniformBlock(ShaderStage stage, uint32_t binding);

  ProgramIRState* state = nullptr;
  std::unordered_map<std::string, ValueID> attributesByName = {};
  std::unordered_map<std::string, ValueID> varyingsByName = {};
  std::unordered_map<std::string, ValueID> uniformsByName = {};
  std::unordered_map<std::string, ValueID> samplersByName = {};
  uint32_t processorOwner = NO_UNIFORM_OWNER;
  uint32_t nextAttributeLocation = 0;
  uint32_t nextVaryingLocation = 0;
  uint32_t nextSamplerBinding = 0;
  uint32_t vertexUniformCursor = 0;
  uint32_t fragmentUniformCursor = 0;
};

}  // namespace tgfx
