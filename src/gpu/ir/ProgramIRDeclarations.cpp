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

#include "gpu/ir/ProgramIRDeclarations.h"
#include <algorithm>
#include <limits>
#include "gpu/ShaderBindingContract.h"
#include "gpu/UniformLayout.h"

namespace tgfx {
namespace {

ValueID AppendInterfaceValue(ProgramIR& ir, IRValueKind kind, SLType type, Precision precision,
                             ShaderStage stage) {
  IRValue value = {};
  value.type = type;
  value.precision = precision;
  value.kind = kind;
  value.stage = stage;
  const auto id = static_cast<ValueID>(ir.values.size());
  ir.values.push_back(value);
  return id;
}

}  // namespace

ProgramIRDeclarations::ProgramIRDeclarations(ProgramIRState* state) : state(state) {
}

ValueID ProgramIRDeclarations::AddAttribute(AttributeIR attribute) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto known = attributesByName.find(attribute.name);
  if (known != attributesByName.end()) {
    if (state->ir.interface.attributes[known->second].type != attribute.type) {
      state->Fail("attribute '" + attribute.name + "' is declared twice with different types");
      return INVALID_VALUE_ID;
    }
    return state->ir.interface.attributes[known->second].value;
  }
  // An attribute exists in the vertex stage's input interface whatever stage is emitting when the
  // declaration is recorded: the fragment stage has no attribute inputs to read it from.
  const auto id = AppendInterfaceValue(state->ir, IRValueKind::Attribute, attribute.type,
                                       attribute.precision, ShaderStage::Vertex);
  attribute.location = nextAttributeLocation++;
  attribute.value = id;
  state->ir.interface.attributes.push_back(std::move(attribute));
  attributesByName.emplace(state->ir.interface.attributes.back().name,
                           static_cast<ValueID>(state->ir.interface.attributes.size() - 1));
  return id;
}

ValueID ProgramIRDeclarations::AddVarying(VaryingIR varying) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto known = varyingsByName.find(varying.name);
  if (known != varyingsByName.end()) {
    if (state->ir.interface.varyings[known->second].type != varying.type) {
      state->Fail("varying '" + varying.name + "' is declared twice with different types");
      return INVALID_VALUE_ID;
    }
    return state->ir.interface.varyings[known->second].value;
  }
  const auto id = AppendInterfaceValue(state->ir, IRValueKind::Varying, varying.type,
                                       varying.precision, state->stage);
  varying.location = nextVaryingLocation++;
  varying.value = id;
  state->ir.interface.varyings.push_back(std::move(varying));
  varyingsByName.emplace(state->ir.interface.varyings.back().name,
                         static_cast<ValueID>(state->ir.interface.varyings.size() - 1));
  return id;
}

void ProgramIRDeclarations::NameUniformBlock(ShaderStage stage, const std::string& name) {
  if (name.empty()) {
    return;
  }
  auto& block = EnsureUniformBlock(
      stage, stage == ShaderStage::Vertex ? VERTEX_UBO_BINDING_POINT : FRAGMENT_UBO_BINDING_POINT);
  block.name = name;
}

UniformBlockIR& ProgramIRDeclarations::EnsureUniformBlock(ShaderStage stage, uint32_t binding) {
  for (auto& block : state->ir.interface.uniformBlocks) {
    if (block.stage == stage) {
      return block;
    }
  }
  UniformBlockIR block = {};
  block.stage = stage;
  block.binding = binding;
  block.name = stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
  state->ir.interface.uniformBlocks.push_back(block);
  return state->ir.interface.uniformBlocks.back();
}

ValueID ProgramIRDeclarations::AddUniform(UniformIR uniform) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  const UniformIR* existing = nullptr;
  const auto known = uniformsByName.find(uniform.name);
  if (known != uniformsByName.end()) {
    existing = &state->ir.interface.uniforms[known->second];
  }
  if (existing != nullptr) {
    // One name is one value: declaring it in both stages would make the two members share the
    // storage of whichever stage came first, and the upload would write the wrong one.
    if (existing->stage != uniform.stage) {
      state->Fail("the uniform '" + uniform.name + "' is declared in both stages");
      return INVALID_VALUE_ID;
    }
    // A repeat registration is free only when both sides describe the same member: a type or
    // count drift means two different values were registered under one name, and returning the
    // existing value would silently upload the wrong bytes.
    if (existing->type != uniform.type || existing->count != uniform.count) {
      state->Fail("the uniform '" + uniform.name +
                  "' is registered twice with different types or counts");
      return INVALID_VALUE_ID;
    }
    return existing->value;
  }
  if (uniform.count == 0) {
    state->Fail("the uniform '" + uniform.name + "' declares a zero element count");
    return INVALID_VALUE_ID;
  }
  const auto layout = Std140LayoutOf(uniform.type);
  if (layout.size == 0) {
    state->Fail("the uniform '" + uniform.name + "' has a type that cannot be a block member");
    return INVALID_VALUE_ID;
  }
  if (uniform.baseName.empty()) {
    uniform.baseName = uniform.name;
  }
  uniform.binding =
      uniform.stage == ShaderStage::Vertex ? VERTEX_UBO_BINDING_POINT : FRAGMENT_UBO_BINDING_POINT;
  auto& cursor = uniform.stage == ShaderStage::Vertex ? vertexUniformCursor : fragmentUniformCursor;
  const auto limit = std::numeric_limits<uint32_t>::max();
  // std140 aligns an array's base to max(element alignment, 16), the same rule its 16-byte stride
  // follows. A scalar array declared after a four-byte member would otherwise land on offset 4
  // while the GLSL compiler places it on 16. Metal and WebGPU stride an element by its natural size
  // instead, so validation refuses a scalar array there: this decides the layout for the backends
  // that can express it.
  const auto elementAlignment = layout.alignment == 0 ? 1u : layout.alignment;
  const auto alignment = uniform.count > 1 ? std::max(elementAlignment, 16u) : elementAlignment;
  if (uniform.count > 1 && layout.arrayStride > limit / uniform.count) {
    state->Fail("the uniform array '" + uniform.name + "' is larger than a block can hold");
    return INVALID_VALUE_ID;
  }
  if (cursor > limit - (alignment - 1)) {
    state->Fail("the uniform block of one stage grows beyond four gigabytes");
    return INVALID_VALUE_ID;
  }
  uniform.offset = Std140AlignUp(cursor, alignment);
  uniform.arrayStride = layout.arrayStride;
  uniform.size = uniform.count > 1 ? layout.arrayStride * uniform.count : layout.size;
  if (uniform.size > limit - uniform.offset) {
    state->Fail("the uniform '" + uniform.name + "' does not fit before the block wraps");
    return INVALID_VALUE_ID;
  }
  // The uniform's stage is the declaration's, not the emitter's: a program-level uniform such as
  // RTAdjust is declared before the vertex stage starts emitting, and its value must still read as
  // a vertex-stage resource.
  const auto id = AppendInterfaceValue(state->ir, IRValueKind::Uniform, uniform.type,
                                       uniform.precision, uniform.stage);
  cursor = uniform.offset + uniform.size;
  uniform.value = id;
  auto& block = EnsureUniformBlock(uniform.stage, uniform.binding);
  block.size = Std140AlignUp(cursor, 16);
  state->ir.interface.uniforms.push_back(std::move(uniform));
  uniformsByName.emplace(state->ir.interface.uniforms.back().name,
                         static_cast<ValueID>(state->ir.interface.uniforms.size() - 1));
  return id;
}

void ProgramIRDeclarations::EnterProcessor(uint32_t ownerIndex, std::string suffix) {
  processorOwner = ownerIndex;
  state->processorSuffix = std::move(suffix);
}

ValueID ProgramIRDeclarations::AddOpUniform(const std::string& baseName, SLType type,
                                            ShaderStage stage, uint32_t count) {
  UniformIR uniform = {};
  uniform.name = baseName + state->processorSuffix;
  uniform.type = type;
  uniform.stage = stage;
  uniform.count = count;
  uniform.precision = Precision::High;
  uniform.baseName = baseName;
  uniform.owner = processorOwner;
  return AddUniform(std::move(uniform));
}

ValueID ProgramIRDeclarations::AddSampler(SamplerIR sampler) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto known = samplersByName.find(sampler.name);
  if (known != samplersByName.end()) {
    const auto& existing = state->ir.interface.samplers[known->second];
    if (existing.type != sampler.type) {
      state->Fail("sampler '" + sampler.name + "' is declared twice with different types");
      return INVALID_VALUE_ID;
    }
    return existing.value;
  }
  const auto id = AppendInterfaceValue(state->ir, IRValueKind::Sampler, sampler.type,
                                       Precision::Default, state->stage);
  sampler.binding = nextSamplerBinding++;
  sampler.value = id;
  state->ir.interface.samplers.push_back(std::move(sampler));
  samplersByName.emplace(state->ir.interface.samplers.back().name,
                         static_cast<ValueID>(state->ir.interface.samplers.size() - 1));
  return id;
}

ValueID ProgramIRDeclarations::FindAttribute(const std::string& name) const {
  const auto found = attributesByName.find(name);
  return found == attributesByName.end() ? INVALID_VALUE_ID
                                         : state->ir.interface.attributes[found->second].value;
}

ValueID ProgramIRDeclarations::FindUniform(const std::string& name) const {
  const auto found = uniformsByName.find(name);
  return found == uniformsByName.end() ? INVALID_VALUE_ID
                                       : state->ir.interface.uniforms[found->second].value;
}

const UniformIR* ProgramIRDeclarations::FindUniformByValue(ValueID id) const {
  return state->UniformByValue(id);
}

}  // namespace tgfx
