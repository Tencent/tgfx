///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include "SPIRVShaderBuilder.h"
#include <algorithm>
#include "SPIRVInterfaceLayout.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/IRTypeRules.h"
#if defined(TGFX_USE_VULKAN)
#include "gpu/spirv/SPIRVLinker.h"
#endif

namespace tgfx {
namespace {

bool IsFloatVector(SLType type) {
  return type == SLType::Float || type == SLType::Float2 || type == SLType::Float3 ||
         type == SLType::Float4;
}

// The GLSL spelling of the sampler types this backend cannot sample, so a rejected program says
// which type it asked for instead of only "not supported".
const char* SamplerTypeName(SLType type) {
  switch (type) {
    case SLType::Texture2DRectSampler:
      return "sampler2DRect";
    case SLType::TextureExternalSampler:
      return "samplerExternalOES";
    default:
      return "an unsupported sampler type";
  }
}

/// The float types that actually have components. IsFloatVector also takes the scalar, which is
/// what the arithmetic dispatch wants, but a vector-times-scalar opcode must not see a scalar on
/// both sides.
bool IsFloatVectorType(SLType type) {
  return type == SLType::Float2 || type == SLType::Float3 || type == SLType::Float4;
}

/// A square float matrix's dimension, or 0 for a type that is not a matrix. SPIR-V constructs a
/// matrix from that many column vectors, so both the column count and the column type follow it.
size_t MatrixDimension(SLType type) {
  switch (type) {
    case SLType::Float2x2:
      return 2;
    case SLType::Float3x3:
      return 3;
    case SLType::Float4x4:
      return 4;
    default:
      return 0;
  }
}

SLType MatrixColumnType(SLType type) {
  switch (type) {
    case SLType::Float2x2:
      return SLType::Float2;
    case SLType::Float3x3:
      return SLType::Float3;
    case SLType::Float4x4:
      return SLType::Float4;
    default:
      return SLType::Void;
  }
}

/// The debug name of the vertex stage's output variable.
constexpr const char* VERTEX_OUTPUT_NAME = "gl_Position";

}  // namespace

SPIRVShaderBuilder::SPIRVShaderBuilder(ShaderStage stage) : stage(stage) {
}

uint32_t SPIRVShaderBuilder::BoolTypeId(std::string* error) {
  if (boolTypeId != 0) {
    return boolTypeId;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  boolTypeId = writer.NewId();
  writer.Inst(spirv::OP_TYPE_BOOL, {boolTypeId});
  writer.Sink(saved);
  if (boolTypeId == 0 && error != nullptr) {
    *error = "the SPIR-V bool type could not be declared";
  }
  return boolTypeId;
}

uint32_t SPIRVShaderBuilder::BoolVectorTypeId(uint32_t components, std::string* error) {
  const auto found = boolVectorTypeIds.find(components);
  if (found != boolVectorTypeIds.end()) {
    return found->second;
  }
  const auto scalar = BoolTypeId(error);
  if (scalar == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_TYPE_VECTOR, {id, scalar, components});
  writer.Sink(saved);
  boolVectorTypeIds.emplace(components, id);
  return id;
}

uint32_t SPIRVShaderBuilder::TypeId(SLType type, std::string* error) {
  const auto key = static_cast<uint32_t>(type);
  const auto found = typeIds.find(key);
  if (found != typeIds.end()) {
    return found->second;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  uint32_t id = 0;
  switch (type) {
    case SLType::Void: {
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_VOID, {id});
      break;
    }
    case SLType::Float: {
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_FLOAT, {id, 32});
      break;
    }
    case SLType::Int: {
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_INT, {id, 32, 1});
      break;
    }
    case SLType::Uint: {
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_INT, {id, 32, 0});
      break;
    }
    case SLType::Uint2:
    case SLType::Uint3:
    case SLType::Uint4: {
      const auto component = TypeId(SLType::Uint, error);
      if (component == 0) {
        writer.Sink(saved);
        return 0;
      }
      const uint32_t count = type == SLType::Uint2 ? 2 : (type == SLType::Uint3 ? 3 : 4);
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_VECTOR, {id, component, count});
      break;
    }
    case SLType::Bool: {
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_BOOL, {id});
      break;
    }
    case SLType::Int2:
    case SLType::Int3:
    case SLType::Int4: {
      const auto component = TypeId(SLType::Int, error);
      if (component == 0) {
        writer.Sink(saved);
        return 0;
      }
      const uint32_t count = type == SLType::Int2 ? 2 : (type == SLType::Int3 ? 3 : 4);
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_VECTOR, {id, component, count});
      break;
    }
    case SLType::Bool2:
    case SLType::Bool3:
    case SLType::Bool4: {
      const auto component = TypeId(SLType::Bool, error);
      if (component == 0) {
        writer.Sink(saved);
        return 0;
      }
      const uint32_t count = type == SLType::Bool2 ? 2 : (type == SLType::Bool3 ? 3 : 4);
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_VECTOR, {id, component, count});
      break;
    }
    case SLType::Float2:
    case SLType::Float3:
    case SLType::Float4: {
      const auto component = TypeId(SLType::Float, error);
      if (component == 0) {
        writer.Sink(saved);
        return 0;
      }
      const uint32_t count = type == SLType::Float2 ? 2 : (type == SLType::Float3 ? 3 : 4);
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_VECTOR, {id, component, count});
      break;
    }
    case SLType::Float2x2:
    case SLType::Float3x3:
    case SLType::Float4x4: {
      const auto column = TypeId(type == SLType::Float2x2
                                     ? SLType::Float2
                                     : (type == SLType::Float3x3 ? SLType::Float3 : SLType::Float4),
                                 error);
      if (column == 0) {
        writer.Sink(saved);
        return 0;
      }
      const uint32_t count = type == SLType::Float2x2 ? 2 : (type == SLType::Float3x3 ? 3 : 4);
      id = writer.NewId();
      writer.Inst(spirv::OP_TYPE_MATRIX, {id, column, count});
      break;
    }
    case SLType::Texture2DSampler: {
      if (imageTypeId == 0) {
        const auto floatType = TypeId(SLType::Float, error);
        if (floatType == 0) {
          writer.Sink(saved);
          return 0;
        }
        imageTypeId = writer.NewId();
        writer.Inst(spirv::OP_TYPE_IMAGE,
                    {imageTypeId, floatType, spirv::IMAGE_DIM2_D, 0, 0, 0, 1, 0});
        sampledImageTypeId = writer.NewId();
        writer.Inst(spirv::OP_TYPE_SAMPLED_IMAGE, {sampledImageTypeId, imageTypeId});
      }
      id = sampledImageTypeId;
      break;
    }
    default:
      writer.Sink(saved);
      Fail(error, "the SPIR-V type is not supported yet");
      return 0;
  }
  writer.Sink(saved);
  typeIds.emplace(key, id);
  return id;
}

uint32_t SPIRVShaderBuilder::PointerTypeId(SLType type, uint32_t storageClass, std::string* error) {
  const auto key = (static_cast<uint64_t>(storageClass) << 32) | static_cast<uint32_t>(type);
  const auto found = pointerTypeIds.find(key);
  if (found != pointerTypeIds.end()) {
    return found->second;
  }
  const auto valueType = TypeId(type, error);
  if (valueType == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_TYPE_POINTER, {id, storageClass, valueType});
  writer.Sink(saved);
  pointerTypeIds.emplace(key, id);
  return id;
}

uint32_t SPIRVShaderBuilder::PointerTypeIdFor(uint32_t pointeeType, uint32_t storageClass,
                                              std::string* error) {
  if (pointeeType == 0) {
    Fail(error, "the pointer's pointee type is invalid");
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_TYPE_POINTER, {id, storageClass, pointeeType});
  writer.Sink(saved);
  return id;
}

uint32_t SPIRVShaderBuilder::ConstantId(SLType type, uint32_t bits, std::string* error) {
  const auto key = (static_cast<uint64_t>(type) << 32) | bits;
  const auto found = constantIds.find(key);
  if (found != constantIds.end()) {
    return found->second;
  }
  const auto typeId = TypeId(type, error);
  if (typeId == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_CONSTANT, {typeId, id, bits});
  writer.Sink(saved);
  constantIds.emplace(key, id);
  return id;
}

void SPIRVShaderBuilder::AddEntryPointInterface(uint32_t id) {
  for (size_t index = 0; index < writer.mode.size();) {
    const auto instruction = writer.mode[index];
    const auto wordCount = instruction >> 16;
    const auto opcode = instruction & 0xFFFFu;
    if (wordCount == 0) {
      return;
    }
    if (opcode == spirv::OP_ENTRY_POINT) {
      writer.mode.insert(writer.mode.begin() + static_cast<ptrdiff_t>(index + wordCount), id);
      writer.mode[index] = ((wordCount + 1) << 16) | opcode;
      return;
    }
    index += wordCount;
  }
}

uint32_t SPIRVShaderBuilder::EnsureAttribute(const ProgramIR& program, ValueID value,
                                             std::string* error) {
  const AttributeIR* attribute = nullptr;
  for (const auto& candidate : program.interface.attributes) {
    if (candidate.value == value) {
      attribute = &candidate;
      break;
    }
  }
  if (attribute == nullptr) {
    Fail(error, "the vertex attribute has no interface declaration");
    return 0;
  }
  const auto type = program.values[value].type;
  const auto typeId = TypeId(type, error);
  const auto pointer = PointerTypeId(type, spirv::STORAGE_INPUT, error);
  if (typeId == 0 || pointer == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto variableId = writer.NewId();
  writer.Inst(spirv::OP_VARIABLE, {pointer, variableId, spirv::STORAGE_INPUT});
  writer.Sink(&writer.ann);
  writer.Inst(spirv::OP_DECORATE, {variableId, spirv::DECORATION_LOCATION, attribute->location});
  writer.Sink(&writer.func);
  const auto loadId = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {typeId, loadId, variableId});
  writer.Sink(saved);
  AddEntryPointInterface(variableId);
  return loadId;
}

uint32_t SPIRVShaderBuilder::EnsureVarying(const ProgramIR& program, ValueID value,
                                           std::string* error) {
  const auto found = varyingVariables.find(value);
  if (found != varyingVariables.end()) {
    return found->second;
  }
  const VaryingIR* varying = nullptr;
  for (const auto& candidate : program.interface.varyings) {
    if (candidate.value == value) {
      varying = &candidate;
      break;
    }
  }
  if (varying == nullptr) {
    Fail(error, "the varying is missing from the interface");
    return 0;
  }
  const auto type = program.values[value].type;
  const uint32_t storage =
      stage == ShaderStage::Vertex ? spirv::STORAGE_OUTPUT : spirv::STORAGE_INPUT;
  const auto typeId = TypeId(type, error);
  const auto pointer = PointerTypeId(type, storage, error);
  if (typeId == 0 || pointer == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto variableId = writer.NewId();
  writer.Inst(spirv::OP_VARIABLE, {pointer, variableId, storage});
  writer.Sink(&writer.ann);
  writer.Inst(spirv::OP_DECORATE, {variableId, spirv::DECORATION_LOCATION, varying->location});
  // A flat varying must say so in both stages: without the decoration SPIR-V interpolates the
  // value, while the GLSL, Metal and WGSL bodies all read the provoking vertex alone.
  if (varying->flat) {
    writer.Inst(spirv::OP_DECORATE, {variableId, spirv::DECORATION_FLAT});
  }
  writer.Sink(saved);
  AddEntryPointInterface(variableId);
  varyingVariables[value] = variableId;
  return variableId;
}

uint32_t SPIRVShaderBuilder::EnsureSamplerVariable(const ProgramIR& program, ValueID value,
                                                   std::string* error) {
  const auto found = samplerVariables.find(value);
  if (found != samplerVariables.end()) {
    return found->second;
  }
  uint32_t binding = 0;
  bool hasBinding = false;
  for (const auto& info : program.interface.samplers) {
    if (info.value == value) {
      binding = info.binding;
      hasBinding = true;
      break;
    }
  }
  if (!hasBinding) {
    Fail(error, "the sampler has no interface binding");
    return 0;
  }
  const auto pointer =
      PointerTypeId(SLType::Texture2DSampler, spirv::STORAGE_UNIFORM_CONSTANT, error);
  if (pointer == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto variableId = writer.NewId();
  writer.Inst(spirv::OP_VARIABLE, {pointer, variableId, spirv::STORAGE_UNIFORM_CONSTANT});
  writer.Sink(&writer.ann);
  writer.Inst(spirv::OP_DECORATE,
              {variableId, spirv::DECORATION_DESCRIPTOR_SET, SPIRVInterfaceLayout::SamplerSet()});
  writer.Inst(spirv::OP_DECORATE, {variableId, spirv::DECORATION_BINDING, binding});
  writer.Sink(saved);
  samplerVariables.emplace(value, variableId);
  return variableId;
}

uint32_t SPIRVShaderBuilder::LoadSampler(const ProgramIR& program, ValueID sampler,
                                         std::string* error) {
  if (sampler == INVALID_VALUE_ID || sampler >= program.values.size()) {
    Fail(error, "the sampler has an invalid value");
    return 0;
  }
  const auto samplerType = program.values[sampler].type;
  if (program.values[sampler].kind != IRValueKind::Sampler) {
    Fail(error, "the sample operand is not a sampler");
    return 0;
  }
  if (samplerType != SLType::Texture2DSampler) {
    Fail(error, std::string("the Vulkan path declares every image as a 2D image, so it cannot "
                            "sample a ") +
                    SamplerTypeName(samplerType));
    return 0;
  }
  const auto variableId = EnsureSamplerVariable(program, sampler, error);
  if (variableId == 0) {
    return 0;
  }
  const auto sampledType = TypeId(SLType::Texture2DSampler, error);
  if (sampledType == 0) {
    return 0;
  }
  writer.Sink(&writer.func);
  const auto loadId = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {sampledType, loadId, variableId});
  return loadId;
}

uint32_t SPIRVShaderBuilder::IntConstantId(int32_t value, std::string* error) {
  return ConstantId(SLType::Int, static_cast<uint32_t>(value), error);
}

uint32_t SPIRVShaderBuilder::FloatConstantId(float value, std::string* error) {
  return ConstantId(SLType::Float, FloatBits(value), error);
}

uint32_t SPIRVShaderBuilder::ArrayTypeId(SLType elementType, uint32_t count, uint32_t stride,
                                         bool decorateStride, std::string* error) {
  const auto elementTypeId = TypeId(elementType, error);
  const auto lengthId = IntConstantId(static_cast<int32_t>(count), error);
  if (elementTypeId == 0 || lengthId == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_TYPE_ARRAY, {id, elementTypeId, lengthId});
  if (decorateStride) {
    writer.Sink(&writer.ann);
    writer.Inst(spirv::OP_DECORATE, {id, spirv::DECORATION_ARRAY_STRIDE, stride});
  }
  writer.Sink(saved);
  return id;
}

uint32_t SPIRVShaderBuilder::FunctionParamTypeId(const OperatorParam& param, std::string* error) {
  // The imported module is the tool's compilation of the GLSL function, whose parameters are
  // storage pointers: a UniformConstant pointer for a sampler (the descriptor slot), a Function
  // pointer for every plain value. The declared types must match the module's exports word for
  // word or the linker reports a type mismatch on the symbol.
  if (param.type == SLType::Texture2DSampler) {
    return PointerTypeId(param.type, spirv::STORAGE_UNIFORM_CONSTANT, error);
  }
  if (param.type == SLType::Texture2DRectSampler || param.type == SLType::TextureExternalSampler) {
    Fail(error, std::string("the Vulkan path declares every image as a 2D image, so an operator "
                            "cannot take a ") +
                    SamplerTypeName(param.type));
    return 0;
  }
  const auto valueType = param.isArray ? ArrayTypeId(param.type, param.arrayCount, 0, false, error)
                                       : TypeId(param.type, error);
  if (valueType == 0) {
    return 0;
  }
  return PointerTypeIdFor(valueType, spirv::STORAGE_FUNCTION, error);
}

void SPIRVShaderBuilder::EnsureLinkageCapability() {
  if (linkageCapabilityAdded) {
    return;
  }
  linkageCapabilityAdded = true;
  // OpCapability Shader occupies the first two words; keep the capability before the memory model.
  const uint32_t instruction = (2u << 16) | spirv::OP_CAPABILITY;
  writer.pre.insert(writer.pre.begin() + 2, {instruction, spirv::CAPABILITY_LINKAGE});
}

bool SPIRVShaderBuilder::EnsureUniformBlock(const ProgramIR& program, std::string* error) {
  if (uniformBlockDeclared) {
    return true;
  }
  uniformBlockDeclared = true;
  const UniformBlockIR* block = nullptr;
  for (const auto& candidate : program.interface.uniformBlocks) {
    if (candidate.stage == stage) {
      block = &candidate;
      break;
    }
  }
  if (block == nullptr) {
    return true;
  }

  struct BlockMember {
    uint32_t offset = 0;
    const UniformIR* uniform = nullptr;
  };
  std::vector<BlockMember> members = {};
  for (const auto& uniform : program.interface.uniforms) {
    if (uniform.stage == stage) {
      members.push_back({uniform.offset, &uniform});
    }
  }
  if (members.empty()) {
    return true;
  }
  std::sort(members.begin(), members.end(), [](const BlockMember& left, const BlockMember& right) {
    return left.offset < right.offset;
  });

  std::vector<uint32_t> memberTypes = {};
  for (size_t index = 0; index < members.size(); ++index) {
    const auto& member = members[index];
    uint32_t typeId = 0;
    if (member.uniform->count > 1) {
      typeId = ArrayTypeId(member.uniform->type, member.uniform->count, member.uniform->arrayStride,
                           true, error);
      if (typeId == 0) {
        return false;
      }
      uniformArrayTypeIds[member.uniform->value] = typeId;
    } else {
      typeId = TypeId(member.uniform->type, error);
      if (typeId == 0) {
        return false;
      }
    }
    uniformMemberIndices[member.uniform->value] = static_cast<uint32_t>(index);
    memberTypes.push_back(typeId);
  }

  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  uniformBlockTypeId = writer.NewId();
  std::vector<uint32_t> structOperands = {uniformBlockTypeId};
  structOperands.insert(structOperands.end(), memberTypes.begin(), memberTypes.end());
  writer.Inst(spirv::OP_TYPE_STRUCT, structOperands);
  uniformBlockPointerId = writer.NewId();
  writer.Inst(spirv::OP_TYPE_POINTER,
              {uniformBlockPointerId, spirv::STORAGE_UNIFORM, uniformBlockTypeId});
  uniformBlockVariableId = writer.NewId();
  writer.Inst(spirv::OP_VARIABLE,
              {uniformBlockPointerId, uniformBlockVariableId, spirv::STORAGE_UNIFORM});

  const uint32_t descriptorSet = SPIRVInterfaceLayout::UniformSet(stage);
  writer.Sink(&writer.ann);
  writer.Inst(spirv::OP_DECORATE, {uniformBlockTypeId, spirv::DECORATION_BLOCK});
  writer.Inst(spirv::OP_DECORATE,
              {uniformBlockVariableId, spirv::DECORATION_DESCRIPTOR_SET, descriptorSet});
  writer.Inst(spirv::OP_DECORATE,
              {uniformBlockVariableId, spirv::DECORATION_BINDING, block->binding});
  for (size_t index = 0; index < members.size(); ++index) {
    const auto& member = members[index];
    const uint32_t offset = member.uniform->offset;
    writer.Inst(spirv::OP_MEMBER_DECORATE, {uniformBlockTypeId, static_cast<uint32_t>(index),
                                            spirv::DECORATION_OFFSET, offset});
    if (member.uniform != nullptr &&
        (member.uniform->type == SLType::Float2x2 || member.uniform->type == SLType::Float3x3 ||
         member.uniform->type == SLType::Float4x4)) {
      // std140 spaces every matrix column by the type's base alignment; taking the stride from the
      // layout table keeps a single source of truth for it.
      writer.Inst(spirv::OP_MEMBER_DECORATE, {uniformBlockTypeId, static_cast<uint32_t>(index),
                                              spirv::DECORATION_MATRIX_STRIDE,
                                              Std140LayoutOf(member.uniform->type).alignment});
      writer.Inst(spirv::OP_MEMBER_DECORATE,
                  {uniformBlockTypeId, static_cast<uint32_t>(index), spirv::DECORATION_COL_MAJOR});
    }
  }
  writer.Sink(saved);
  return true;
}

uint32_t SPIRVShaderBuilder::EmitUniformValue(const ProgramIR& program, ValueID value,
                                              std::string* error) {
  if (!EnsureUniformBlock(program, error)) {
    return 0;
  }
  const auto member = uniformMemberIndices.find(value);
  if (member == uniformMemberIndices.end()) {
    Fail(error, "the uniform has no member in the SPIR-V block");
    return 0;
  }
  const auto type = program.values[value].type;
  const auto typeId = TypeId(type, error);
  const auto pointer = PointerTypeId(type, spirv::STORAGE_UNIFORM, error);
  if (typeId == 0 || pointer == 0) {
    return 0;
  }
  const auto memberId = IntConstantId(static_cast<int32_t>(member->second), error);
  if (memberId == 0) {
    return 0;
  }
  if (uniformArrayTypeIds.count(value) != 0) {
    // Indexing the block with the member alone leaves a pointer to the whole array, not to one
    // element, and the load would then claim the element type. Only the index route may read it.
    Fail(error, "an array uniform is read through an index, not as a whole");
    return 0;
  }
  std::vector<uint32_t> indices = {uniformBlockVariableId, memberId};
  writer.Sink(&writer.func);
  const auto accessId = writer.NewId();
  std::vector<uint32_t> access = {pointer, accessId};
  access.insert(access.end(), indices.begin(), indices.end());
  writer.Inst(spirv::OP_ACCESS_CHAIN, access);
  const auto loadId = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {typeId, loadId, accessId});
  return loadId;
}

bool SPIRVShaderBuilder::Begin(std::string* error) {
  if (begun) {
    return Fail(error, "the SPIR-V shader builder has already begun");
  }
  if (stage != ShaderStage::Fragment && stage != ShaderStage::Vertex) {
    return Fail(error, "the SPIR-V builder supports vertex and fragment shaders only");
  }
  const bool fragment = stage == ShaderStage::Fragment;

  writer.Sink(&writer.pre);
  writer.Inst(spirv::OP_CAPABILITY, {spirv::CAPABILITY_SHADER});
  // The math nodes call into the GLSL.std.450 extended instruction set, so the import has to
  // stand before the memory model, where the module's instruction order puts it.
  glslStd450Id = writer.NewId();
  {
    auto operands = std::vector<uint32_t>{glslStd450Id};
    const auto name = spirv::NameWords("GLSL.std.450");
    operands.insert(operands.end(), name.begin(), name.end());
    writer.Inst(spirv::OP_EXT_INST_IMPORT, operands);
  }
  writer.Inst(spirv::OP_MEMORY_MODEL, {0, 1});

  mainId = writer.NewId();
  outputId = writer.NewId();
  if (fragment) {
    fragCoordId = writer.NewId();
  }
  writer.Sink(&writer.mode);
  {
    auto operands = std::vector<uint32_t>{
        fragment ? spirv::EXECUTION_MODEL_FRAGMENT : spirv::EXECUTION_MODEL_VERTEX, mainId};
    const auto name = spirv::NameWords("main");
    operands.insert(operands.end(), name.begin(), name.end());
    operands.push_back(outputId);
    if (fragment) {
      operands.push_back(fragCoordId);
    }
    writer.Inst(spirv::OP_ENTRY_POINT, operands);
  }
  if (fragment) {
    writer.Inst(spirv::OP_EXECUTION_MODE, {mainId, spirv::EXECUTION_MODE_ORIGIN_UPPER_LEFT});
  }

  writer.Sink(&writer.debug);
  {
    auto operands = std::vector<uint32_t>{mainId};
    const auto name = spirv::NameWords("main");
    operands.insert(operands.end(), name.begin(), name.end());
    writer.Inst(spirv::OP_NAME, operands);
  }
  {
    auto operands = std::vector<uint32_t>{outputId};
    const auto name = spirv::NameWords(fragment ? "outputColor" : VERTEX_OUTPUT_NAME);
    operands.insert(operands.end(), name.begin(), name.end());
    writer.Inst(spirv::OP_NAME, operands);
  }

  writer.Sink(&writer.ann);
  if (fragment) {
    writer.Inst(spirv::OP_DECORATE, {outputId, spirv::DECORATION_LOCATION, 0});
    writer.Inst(spirv::OP_DECORATE,
                {fragCoordId, spirv::DECORATION_BUILT_IN, spirv::BUILT_IN_FRAG_COORD});
  } else {
    writer.Inst(spirv::OP_DECORATE,
                {outputId, spirv::DECORATION_BUILT_IN, spirv::BUILT_IN_POSITION});
  }

  writer.Sink(&writer.decl);
  const auto voidType = TypeId(SLType::Void, error);
  const auto float4 = TypeId(SLType::Float4, error);
  if (voidType == 0 || float4 == 0) {
    return false;
  }
  const auto outputPointer = PointerTypeId(SLType::Float4, spirv::STORAGE_OUTPUT, error);
  if (outputPointer == 0) {
    return false;
  }
  writer.Inst(spirv::OP_VARIABLE, {outputPointer, outputId, spirv::STORAGE_OUTPUT});
  if (fragment) {
    const auto inputPointer = PointerTypeId(SLType::Float4, spirv::STORAGE_INPUT, error);
    if (inputPointer == 0) {
      return false;
    }
    writer.Inst(spirv::OP_VARIABLE, {inputPointer, fragCoordId, spirv::STORAGE_INPUT});
  }
  outputPointerId = outputId;
  const auto functionType = writer.NewId();
  writer.Inst(spirv::OP_TYPE_FUNCTION, {functionType, voidType});

  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_FUNCTION, {voidType, mainId, 0, functionType});
  labelId = writer.NewId();
  writer.Inst(spirv::OP_LABEL, {labelId});
  currentLabel = labelId;
  begun = true;
  return true;
}

uint32_t SPIRVShaderBuilder::ValueIdOf(const ProgramIR& program, ValueID value,
                                       std::string* error) {
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    Fail(error, "the value has an invalid id");
    return 0;
  }
  if (valueIds[value] != 0) {
    return valueIds[value];
  }
  const auto& info = program.values[value];
  uint32_t id = 0;
  switch (info.kind) {
    case IRValueKind::Uniform:
      id = EmitUniformValue(program, value, error);
      break;
    case IRValueKind::Attribute:
      id = EnsureAttribute(program, value, error);
      break;
    case IRValueKind::Varying: {
      if (stage != ShaderStage::Fragment) {
        Fail(error, "vertex varying outputs are store-only values");
        return 0;
      }
      const auto variable = EnsureVarying(program, value, error);
      const auto typeId = TypeId(info.type, error);
      if (variable == 0 || typeId == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      id = writer.NewId();
      writer.Inst(spirv::OP_LOAD, {typeId, id, variable});
      break;
    }
    case IRValueKind::Sampler:
      // A linked operator call takes the sampler's descriptor slot itself (the UniformConstant
      // variable), not the loaded value: the imported module's parameter is a UniformConstant
      // pointer, and the texture-sample path keeps using its own loaded id.
      id = EnsureSamplerVariable(program, value, error);
      if (id != 0) {
        samplerPointerArgs.insert(id);
      }
      break;
    case IRValueKind::Node:
      Fail(error, "the value is read before its definition");
      return 0;
  }
  if (id == 0) {
    return 0;
  }
  valueIds[value] = id;
  return id;
}

uint32_t SPIRVShaderBuilder::EmitPhi(SLType type,
                                     const std::vector<std::pair<uint32_t, uint32_t>>& incoming,
                                     size_t* firstValueOffset, std::string* error) {
  const auto typeId = TypeId(type, error);
  if (typeId == 0) {
    return 0;
  }
  writer.Sink(&writer.func);
  const auto id = writer.NewId();
  std::vector<uint32_t> words = {typeId, id};
  for (const auto& [value, parent] : incoming) {
    words.push_back(value);
    words.push_back(parent);
  }
  const auto offset = writer.func.size();
  writer.Inst(spirv::OP_PHI, words);
  if (firstValueOffset != nullptr) {
    // The instruction is [header, result type, result id, value0, parent0, ...].
    *firstValueOffset = offset + 3;
  }
  return id;
}

bool SPIRVShaderBuilder::EmitCondition(const ProgramIR& program, const StageIR& list,
                                       const IRNode& node, uint32_t* result, std::string* error) {
  const auto operands = OperandsOf(list, node);
  const auto op = static_cast<IRConditionOp>(node.aux);
  if (operands.size() < ConditionOperandCount(node)) {
    return Fail(error, "a conditional test reads an unknown value");
  }
  uint32_t leftId = 0;
  uint32_t rightId = 0;
  uint16_t opcode = 0;
  if (op == IRConditionOp::GreaterThanZero) {
    if (program.values[operands[0]].type != SLType::Float) {
      return Fail(error, "a greater-than-zero test must read one float value");
    }
    leftId = ValueIdOf(program, operands[0], error);
    rightId = FloatConstantId(0.0f, error);
    opcode = spirv::OP_F_ORD_GREATER_THAN;
  } else {
    const bool integer = FamilyOf(program.values[operands[0]].type) == TypeFamily::Int;
    leftId = ValueIdOf(program, operands[0], error);
    rightId = ValueIdOf(program, operands[1], error);
    switch (op) {
      case IRConditionOp::Equal:
        opcode = integer ? spirv::OP_I_EQUAL : spirv::OP_F_ORD_EQUAL;
        break;
      case IRConditionOp::NotEqual:
        opcode = integer ? spirv::OP_I_NOT_EQUAL : spirv::OP_F_UNORD_NOT_EQUAL;
        break;
      case IRConditionOp::LessEqual:
        opcode = integer ? spirv::OP_S_LESS_THAN_EQUAL : spirv::OP_F_ORD_LESS_THAN_EQUAL;
        break;
      case IRConditionOp::GreaterThanZero:
        return Fail(error, "a greater-than-zero test never reaches the comparison table");
    }
  }
  const auto boolType = BoolTypeId(error);
  if (leftId == 0 || rightId == 0 || boolType == 0) {
    return Fail(error, "a conditional test could not read its operands");
  }
  writer.Sink(&writer.func);
  *result = writer.NewId();
  writer.Inst(opcode, {boolType, *result, leftId, rightId});
  return true;
}

bool SPIRVShaderBuilder::EmitForBegin(const ProgramIR& program, const StageIR& list, size_t index,
                                      std::string* error) {
  const auto operands = OperandsOf(list, list.nodes[index]);
  if (operands.size() < LOOP_HEADER_FIXED_OPERANDS) {
    return Fail(error, "a loop header has no bounds");
  }
  const auto initId = ValueIdOf(program, operands[0], error);
  const auto boundId = ValueIdOf(program, operands[1], error);
  const auto stepId = ValueIdOf(program, operands[2], error);
  const auto intType = TypeId(SLType::Int, error);
  const auto boolType = BoolTypeId(error);
  if (initId == 0 || boundId == 0 || stepId == 0 || intType == 0 || boolType == 0) {
    return false;
  }
  // The counter is the first node the header creates.
  size_t counterIndex = index + 1;
  while (counterIndex < list.nodes.size() &&
         list.nodes[counterIndex].kind != IRNodeKind::LoopCounter) {
    ++counterIndex;
  }
  if (counterIndex >= list.nodes.size() || (*results)[counterIndex] == INVALID_VALUE_ID) {
    return Fail(error, "a loop header declares no counter");
  }

  LoopInfo loop = {};
  loop.entryLabel = currentLabel;
  loop.stepId = stepId;
  writer.Sink(&writer.func);
  loop.headerLabel = writer.NewId();
  const auto bodyLabel = writer.NewId();
  loop.continueLabel = writer.NewId();
  loop.exitLabel = writer.NewId();
  writer.Inst(spirv::OP_BRANCH, {loop.headerLabel});
  writer.Inst(spirv::OP_LABEL, {loop.headerLabel});
  currentLabel = loop.headerLabel;

  // The counter and every argument are phis in the header: the value the loop was entered with
  // on the entry edge, and the value the body leaves on the back edge, which the loop end patches
  // in once the body has been emitted.
  size_t offset = 0;
  loop.counterId =
      EmitPhi(SLType::Int, {{initId, loop.entryLabel}, {0, loop.continueLabel}}, &offset, error);
  if (loop.counterId == 0) {
    return false;
  }
  loop.counterBackEdge = offset + 2;
  valueIds[(*results)[counterIndex]] = loop.counterId;

  for (size_t k = LOOP_HEADER_FIXED_OPERANDS; k < operands.size(); ++k) {
    const auto argumentValue = operands[k];
    const auto& argumentNode = list.nodes[program.values[argumentValue].node];
    if (argumentNode.kind != IRNodeKind::LoopArg) {
      return Fail(error, "a loop header carries a value that is not a loop argument");
    }
    const auto initial = ValueIdOf(program, OperandsOf(list, argumentNode)[0], error);
    if (initial == 0) {
      return false;
    }
    const auto id = EmitPhi(program.values[argumentValue].type,
                            {{initial, loop.entryLabel}, {0, loop.continueLabel}}, &offset, error);
    if (id == 0) {
      return false;
    }
    valueIds[argumentValue] = id;
    loop.arguments.push_back({id, offset + 2, initial});
  }

  const auto guard = writer.NewId();
  writer.Inst(spirv::OP_S_LESS_THAN_EQUAL, {boolType, guard, loop.counterId, boundId});
  writer.Inst(spirv::OP_LOOP_MERGE, {loop.exitLabel, loop.continueLabel, 0});
  writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {guard, bodyLabel, loop.exitLabel});
  writer.Inst(spirv::OP_LABEL, {bodyLabel});
  currentLabel = bodyLabel;
  loopStack.push_back(std::move(loop));
  return true;
}

bool SPIRVShaderBuilder::EmitForEnd(const ProgramIR& program, const StageIR& list, size_t index,
                                    std::string* error) {
  if (loopStack.empty()) {
    return Fail(error, "a loop end has no matching begin");
  }
  const auto& node = list.nodes[index];
  const auto operands = OperandsOf(list, node);
  auto loop = std::move(loopStack.back());
  loopStack.pop_back();
  if (operands.size() != loop.arguments.size()) {
    return Fail(error, "a loop end yields a different number of values than the loop carries");
  }
  std::vector<uint32_t> yields = {};
  yields.reserve(operands.size());
  for (const auto operand : operands) {
    const auto id = ValueIdOf(program, operand, error);
    if (id == 0) {
      return false;
    }
    yields.push_back(id);
  }

  const auto intType = TypeId(SLType::Int, error);
  if (intType == 0) {
    return false;
  }
  writer.Sink(&writer.func);
  // The increment belongs to its own continue block: a back edge that sits in the body does not
  // post-dominate a continue target that can still branch straight to the merge block.
  writer.Inst(spirv::OP_BRANCH, {loop.continueLabel});
  writer.Inst(spirv::OP_LABEL, {loop.continueLabel});
  currentLabel = loop.continueLabel;
  const auto next = writer.NewId();
  writer.Inst(spirv::OP_I_ADD, {intType, next, loop.counterId, loop.stepId});
  writer.func[loop.counterBackEdge] = next;
  for (size_t k = 0; k < loop.arguments.size(); ++k) {
    if (LoopYieldChanged(node, k)) {
      writer.func[loop.arguments[k].backEdge] = yields[k];
    } else {
      // An argument the body never changed carries the value it was entered with around the loop.
      writer.func[loop.arguments[k].backEdge] = loop.arguments[k].initial;
    }
  }
  writer.Inst(spirv::OP_BRANCH, {loop.headerLabel});
  writer.Inst(spirv::OP_LABEL, {loop.exitLabel});
  currentLabel = loop.exitLabel;

  // The result of a changed argument is one phi in the exit block: the header's value on the edge
  // that left the loop, and what each break held on the edge that left the body.
  for (size_t result = index + 1; result < list.nodes.size(); ++result) {
    const auto& resultNode = list.nodes[result];
    if (resultNode.kind != IRNodeKind::LoopResult) {
      break;
    }
    const auto argumentIndex = resultNode.aux;
    if (argumentIndex >= loop.arguments.size() || (*results)[result] == INVALID_VALUE_ID) {
      return Fail(error, "a loop result names an argument the loop does not carry");
    }
    const auto& argument = loop.arguments[argumentIndex];
    std::vector<std::pair<uint32_t, uint32_t>> incoming = {{argument.id, loop.headerLabel}};
    for (const auto& exit : loop.exits) {
      incoming.emplace_back(exit.values[argumentIndex], exit.parentLabel);
    }
    const auto id = EmitPhi(resultNode.type, incoming, nullptr, error);
    if (id == 0) {
      return false;
    }
    valueIds[(*results)[result]] = id;
  }
  return true;
}

bool SPIRVShaderBuilder::EmitIfBegin(const ProgramIR& program, const StageIR& list, size_t index,
                                     std::string* error) {
  uint32_t test = 0;
  if (!EmitCondition(program, list, list.nodes[index], &test, error)) {
    return false;
  }
  BranchInfo branch = {};
  branch.entryLabel = currentLabel;
  branch.beginIndex = index;
  writer.Sink(&writer.func);
  const auto bodyLabel = writer.NewId();
  branch.mergeLabel = writer.NewId();
  // A structured selection: the merge block is named ahead of the branch, and the false edge goes
  // straight to it, which is the path a skipped body takes.
  writer.Inst(spirv::OP_SELECTION_MERGE, {branch.mergeLabel, 0});
  writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {test, bodyLabel, branch.mergeLabel});
  writer.Inst(spirv::OP_LABEL, {bodyLabel});
  currentLabel = bodyLabel;
  branch.bodyLabel = bodyLabel;
  branchStack.push_back(branch);
  return true;
}

bool SPIRVShaderBuilder::EmitIfEnd(const ProgramIR& program, const StageIR& list, size_t index,
                                   std::string* error) {
  if (branchStack.empty()) {
    return Fail(error, "a branch end has no matching begin");
  }
  const auto branch = branchStack.back();
  branchStack.pop_back();
  const auto operands = OperandsOf(list, list.nodes[index]);
  const auto beginOperands = OperandsOf(list, list.nodes[branch.beginIndex]);
  const auto testCount = ConditionOperandCount(list.nodes[branch.beginIndex]);
  std::vector<uint32_t> thenValues = {};
  thenValues.reserve(operands.size());
  for (const auto operand : operands) {
    const auto id = ValueIdOf(program, operand, error);
    if (id == 0) {
      return false;
    }
    thenValues.push_back(id);
  }
  std::vector<uint32_t> elseValues = {};
  elseValues.reserve(operands.size());
  for (size_t k = 0; k < operands.size(); ++k) {
    const auto id = ValueIdOf(program, beginOperands[testCount + k], error);
    if (id == 0) {
      return false;
    }
    elseValues.push_back(id);
  }

  writer.Sink(&writer.func);
  // The body ends in whichever block its last statement left open; that block is the parent of
  // every merge's then-side operand.
  const auto thenParent = currentLabel;
  writer.Inst(spirv::OP_BRANCH, {branch.mergeLabel});
  writer.Inst(spirv::OP_LABEL, {branch.mergeLabel});
  currentLabel = branch.mergeLabel;
  for (size_t k = 0; k < operands.size(); ++k) {
    const auto mergeIndex = index + 1 + k;
    if (mergeIndex >= list.nodes.size() || list.nodes[mergeIndex].kind != IRNodeKind::IfMerge ||
        (*results)[mergeIndex] == INVALID_VALUE_ID) {
      return Fail(error, "a branch end has fewer merges than it leaves values");
    }
    const auto id =
        EmitPhi(list.nodes[mergeIndex].type,
                {{elseValues[k], branch.entryLabel}, {thenValues[k], thenParent}}, nullptr, error);
    if (id == 0) {
      return false;
    }
    valueIds[(*results)[mergeIndex]] = id;
  }
  return true;
}

bool SPIRVShaderBuilder::EmitBreakWhen(const ProgramIR& program, const StageIR& list,
                                       const IRNode& node, std::string* error) {
  if (loopStack.empty()) {
    return Fail(error, "a break has no open loop to leave");
  }
  uint32_t leave = 0;
  if (!EmitCondition(program, list, node, &leave, error)) {
    return false;
  }
  const auto operands = OperandsOf(list, node);
  const auto testCount = ConditionOperandCount(node);
  auto& loop = loopStack.back();
  if (operands.size() - testCount != loop.arguments.size()) {
    return Fail(error, "a break leaves a different number of values than the loop carries");
  }
  LoopInfo::Exit exit = {};
  for (size_t k = testCount; k < operands.size(); ++k) {
    const auto id = ValueIdOf(program, operands[k], error);
    if (id == 0) {
      return false;
    }
    exit.values.push_back(id);
  }
  writer.Sink(&writer.func);
  // A block ending in OpBranchConditional needs an OpSelectionMerge, like every other conditional
  // this builder emits. The true arm is the loop's break: it jumps to the loop's merge block from
  // inside the selection, which is the structured form of a break. The false arm continues at the
  // selection's merge block, because the statements after the break still have to emit.
  const auto exitLabel = loop.exitLabel;
  const auto breakLabel = writer.NewId();
  const auto nextLabel = writer.NewId();
  exit.parentLabel = breakLabel;
  loop.exits.push_back(std::move(exit));
  writer.Inst(spirv::OP_SELECTION_MERGE, {nextLabel, 0});
  writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {leave, breakLabel, nextLabel});
  writer.Inst(spirv::OP_LABEL, {breakLabel});
  writer.Inst(spirv::OP_BRANCH, {exitLabel});
  writer.Inst(spirv::OP_LABEL, {nextLabel});
  currentLabel = nextLabel;
  return true;
}

uint32_t SPIRVShaderBuilder::SplatScalar(uint32_t scalar, SLType type, std::string* error) {
  const auto vectorType = TypeId(type, error);
  if (vectorType == 0) {
    return 0;
  }
  size_t components = 0;
  switch (type) {
    case SLType::Float2:
      components = 2;
      break;
    case SLType::Float3:
      components = 3;
      break;
    case SLType::Float4:
      components = 4;
      break;
    default:
      break;
  }
  if (components == 0) {
    Fail(error, "only a float vector can be splatted from a scalar");
    return 0;
  }
  writer.Sink(&writer.func);
  const auto id = writer.NewId();
  std::vector<uint32_t> operands = {vectorType, id};
  for (size_t index = 0; index < components; ++index) {
    operands.push_back(scalar);
  }
  writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, operands);
  return id;
}

uint32_t SPIRVShaderBuilder::EmitFloatMinMax(SLType resultType, IRBinaryOp comparisonOp,
                                             uint32_t left, uint32_t right, std::string* error) {
  const auto type = TypeId(resultType, error);
  if (type == 0) {
    return 0;
  }
  uint32_t conditionType = 0;
  switch (resultType) {
    case SLType::Float:
      conditionType = BoolTypeId(error);
      break;
    case SLType::Float2:
      conditionType = BoolVectorTypeId(2, error);
      break;
    case SLType::Float3:
      conditionType = BoolVectorTypeId(3, error);
      break;
    case SLType::Float4:
      conditionType = BoolVectorTypeId(4, error);
      break;
    default:
      break;
  }
  if (conditionType == 0) {
    Fail(error, "a float min or max has an unsupported result type");
    return 0;
  }
  // The comparison and the select read the operands in the order GLSL's min/max does: min(a, b)
  // yields b when b < a and a otherwise. A mirrored pair would pick the other operand whenever
  // the two compare equal, which is observable for the signed zeros and for NaN, so the text and
  // SPIR-V routes would disagree on the pixels.
  writer.Sink(&writer.func);
  const auto comparison = writer.NewId();
  writer.Inst(
      comparisonOp == IRBinaryOp::Min ? spirv::OP_F_ORD_LESS_THAN : spirv::OP_F_ORD_GREATER_THAN,
      {conditionType, comparison, right, left});
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_SELECT, {type, id, comparison, right, left});
  return id;
}

uint32_t SPIRVShaderBuilder::EmitUintMinMax(IRBinaryOp comparisonOp, SLType resultType,
                                            uint32_t left, uint32_t right, std::string* error) {
  const auto type = TypeId(resultType, error);
  if (type == 0) {
    return 0;
  }
  const auto conditionType =
      TypeId(VectorTypeOf(TypeFamily::Bool, SLTypeComponentCount(resultType)), error);
  if (conditionType == 0) {
    return 0;
  }
  writer.Sink(&writer.func);
  const auto comparison = writer.NewId();
  writer.Inst(comparisonOp == IRBinaryOp::Min ? spirv::OP_U_LESS_THAN : spirv::OP_U_GREATER_THAN,
              {conditionType, comparison, right, left});
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_SELECT, {type, id, comparison, right, left});
  return id;
}

uint32_t SPIRVShaderBuilder::EmitIntMinMax(IRBinaryOp comparisonOp, SLType resultType,
                                           uint32_t left, uint32_t right, std::string* error) {
  const auto type = TypeId(resultType, error);
  if (type == 0) {
    return 0;
  }
  const auto conditionType =
      TypeId(VectorTypeOf(TypeFamily::Bool, SLTypeComponentCount(resultType)), error);
  if (conditionType == 0) {
    return 0;
  }
  // The same operand order as the float path and GLSL's min/max: the comparison reads (right, left)
  // so min(a, b) yields b when b < a and a otherwise.
  writer.Sink(&writer.func);
  const auto comparison = writer.NewId();
  writer.Inst(comparisonOp == IRBinaryOp::Min ? spirv::OP_S_LESS_THAN : spirv::OP_S_GREATER_THAN,
              {conditionType, comparison, right, left});
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_SELECT, {type, id, comparison, right, left});
  return id;
}

/// smoothstep has no GLSL.std.450 instruction: it is the clamp and the polynomial the language
/// defines, t = clamp((x - e0) / (e1 - e0), 0, 1); t * t * (3 - 2 * t), which is the lowering a
/// compiler applies to the builtin as well.
uint32_t SPIRVShaderBuilder::EmitSmoothStep(SLType type, const std::vector<uint32_t>& args,
                                            const std::vector<uint8_t>& scalar,
                                            std::string* error) {
  const auto resultType = TypeId(type, error);
  const auto floatType = TypeId(SLType::Float, error);
  if (resultType == 0 || floatType == 0 || glslStd450Id == 0 || args.size() != 3) {
    Fail(error, "the smoothstep operands are not in place");
    return 0;
  }
  const auto width = static_cast<size_t>(SLTypeComponentCount(type));
  // A scalar edge is widened to the operand's width, the way the IR lets it be written.
  const auto widen = [&](uint32_t id, bool scalar) {
    if (width <= 1 || !scalar) {
      return id;
    }
    writer.Sink(&writer.func);
    const auto vector = writer.NewId();
    std::vector<uint32_t> words = {resultType, vector};
    words.insert(words.end(), width, id);
    writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, words);
    return vector;
  };
  std::vector<uint32_t> operands = {args[0], args[1], args[2]};
  for (size_t index = 0; index < operands.size(); ++index) {
    operands[index] = widen(operands[index], scalar[index] != 0);
  }
  const auto constant = [&](float value) {
    const auto scalar = ConstantId(SLType::Float, FloatBits(value), error);
    if (scalar == 0 || width <= 1) {
      return scalar;
    }
    writer.Sink(&writer.decl);
    const auto vector = writer.NewId();
    std::vector<uint32_t> words = {resultType, vector};
    words.insert(words.end(), width, scalar);
    writer.Inst(spirv::OP_CONSTANT_COMPOSITE, words);
    return vector;
  };
  const auto zero = constant(0.0f);
  const auto one = constant(1.0f);
  const auto two = constant(2.0f);
  const auto three = constant(3.0f);
  if (zero == 0 || one == 0 || two == 0 || three == 0) {
    return 0;
  }
  const auto emit = [&](uint16_t opcode, std::vector<uint32_t> words) {
    writer.Sink(&writer.func);
    const auto id = writer.NewId();
    words.insert(words.begin() + 1, id);
    writer.Inst(opcode, words);
    return id;
  };
  const auto edge = emit(spirv::OP_F_SUB, {resultType, operands[1], operands[0]});
  const auto delta = emit(spirv::OP_F_SUB, {resultType, operands[2], operands[0]});
  const auto scaled = emit(spirv::OP_F_DIV, {resultType, delta, edge});
  const auto clamped =
      emit(spirv::OP_EXT_INST, {resultType, glslStd450Id, 44 /* FClamp */, scaled, zero, one});
  const auto twice = emit(spirv::OP_F_MUL, {resultType, two, clamped});
  const auto slope = emit(spirv::OP_F_SUB, {resultType, three, twice});
  const auto square = emit(spirv::OP_F_MUL, {resultType, clamped, clamped});
  return emit(spirv::OP_F_MUL, {resultType, square, slope});
}

uint32_t SPIRVShaderBuilder::EmitPureNode(const ProgramIR& program, const StageIR& list,
                                          const IRNode& node, std::string* error) {
  const auto operands = OperandsOf(list, node);
  switch (node.kind) {
    case IRNodeKind::ConstFloat:
    case IRNodeKind::ConstInt:
      return ConstantId(node.type, node.aux, error);
    case IRNodeKind::ConstBool: {
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      writer.Sink(&writer.decl);
      const auto id = writer.NewId();
      writer.Inst(node.aux != 0 ? spirv::OP_CONSTANT_TRUE : spirv::OP_CONSTANT_FALSE, {type, id});
      return id;
    }
    case IRNodeKind::Compare: {
      const auto left = ValueIdOf(program, operands[0], error);
      const auto right = ValueIdOf(program, operands[1], error);
      const auto type = TypeId(node.type, error);
      if (left == 0 || right == 0 || type == 0) {
        return 0;
      }
      const auto family = FamilyOf(program.values[operands[0]].type);
      const auto op = static_cast<IRCompareOp>(node.aux);
      uint16_t opcode = 0;
      if (family == TypeFamily::Bool) {
        opcode = op == IRCompareOp::Equal ? spirv::OP_LOGICAL_EQUAL : spirv::OP_LOGICAL_NOT_EQUAL;
      } else if (family == TypeFamily::Unsigned) {
        switch (op) {
          case IRCompareOp::Equal:
            opcode = spirv::OP_I_EQUAL;
            break;
          case IRCompareOp::NotEqual:
            opcode = spirv::OP_I_NOT_EQUAL;
            break;
          case IRCompareOp::Less:
            opcode = spirv::OP_U_LESS_THAN;
            break;
          case IRCompareOp::LessEqual:
            opcode = spirv::OP_U_LESS_THAN_EQUAL;
            break;
          case IRCompareOp::Greater:
            opcode = spirv::OP_U_GREATER_THAN;
            break;
          default:
            opcode = spirv::OP_U_GREATER_THAN_EQUAL;
            break;
        }
      } else if (family == TypeFamily::Int) {
        switch (op) {
          case IRCompareOp::Equal:
            opcode = spirv::OP_I_EQUAL;
            break;
          case IRCompareOp::NotEqual:
            opcode = spirv::OP_I_NOT_EQUAL;
            break;
          case IRCompareOp::Less:
            opcode = spirv::OP_S_LESS_THAN;
            break;
          case IRCompareOp::LessEqual:
            opcode = spirv::OP_S_LESS_THAN_EQUAL;
            break;
          case IRCompareOp::Greater:
            opcode = spirv::OP_S_GREATER_THAN;
            break;
          default:
            opcode = spirv::OP_S_GREATER_THAN_EQUAL;
            break;
        }
      } else {
        switch (op) {
          case IRCompareOp::Equal:
            opcode = spirv::OP_F_ORD_EQUAL;
            break;
          case IRCompareOp::NotEqual:
            opcode = spirv::OP_F_ORD_NOT_EQUAL;
            break;
          case IRCompareOp::Less:
            opcode = spirv::OP_F_ORD_LESS_THAN;
            break;
          case IRCompareOp::LessEqual:
            opcode = spirv::OP_F_ORD_LESS_THAN_EQUAL;
            break;
          case IRCompareOp::Greater:
            opcode = spirv::OP_F_ORD_GREATER_THAN;
            break;
          default:
            opcode = spirv::OP_F_ORD_GREATER_THAN_EQUAL;
            break;
        }
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(opcode, {type, id, left, right});
      return id;
    }
    case IRNodeKind::Logical: {
      std::vector<uint32_t> args = {};
      for (const auto operand : operands) {
        const auto id = ValueIdOf(program, operand, error);
        if (id == 0) {
          return 0;
        }
        args.push_back(id);
      }
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      const auto op = static_cast<IRLogicalOp>(node.aux);
      const uint16_t opcode = op == IRLogicalOp::Not   ? spirv::OP_LOGICAL_NOT
                              : op == IRLogicalOp::And ? spirv::OP_LOGICAL_AND
                                                       : spirv::OP_LOGICAL_OR;
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      std::vector<uint32_t> words = {type, id};
      words.insert(words.end(), args.begin(), args.end());
      writer.Inst(opcode, words);
      return id;
    }
    case IRNodeKind::Convert: {
      const auto sourceType = program.values[operands[0]].type;
      const auto source = ValueIdOf(program, operands[0], error);
      if (source == 0) {
        return 0;
      }
      if (sourceType == node.type) {
        return source;
      }
      // A bool has no numeric form: reading one as a number selects 1 or 0, and reading a number
      // as a bool compares it with zero.
      if (FamilyOf(sourceType) == TypeFamily::Bool || FamilyOf(node.type) == TypeFamily::Bool) {
        const auto targetType = TypeId(node.type, error);
        if (targetType == 0) {
          return 0;
        }
        writer.Sink(&writer.func);
        const auto id = writer.NewId();
        if (FamilyOf(node.type) == TypeFamily::Bool) {
          const auto zero = ConstantId(sourceType, 0, error);
          if (zero == 0) {
            return 0;
          }
          writer.Inst(sourceType == SLType::Int ? spirv::OP_I_NOT_EQUAL : spirv::OP_F_ORD_NOT_EQUAL,
                      {targetType, id, source, zero});
          return id;
        }
        const auto one = ConstantId(node.type, node.type == SLType::Int ? 1u : 0x3F800000u, error);
        const auto zero = ConstantId(node.type, 0, error);
        if (one == 0 || zero == 0) {
          return 0;
        }
        writer.Inst(spirv::OP_SELECT, {targetType, id, source, one, zero});
        return id;
      }
      uint16_t opcode = 0;
      if (FamilyOf(sourceType) == TypeFamily::Int && FamilyOf(node.type) == TypeFamily::Float) {
        opcode = spirv::OP_CONVERT_S_TO_F;
      } else if (FamilyOf(sourceType) == TypeFamily::Float &&
                 FamilyOf(node.type) == TypeFamily::Int) {
        opcode = spirv::OP_CONVERT_F_TO_S;
      } else if (FamilyOf(sourceType) == TypeFamily::Unsigned &&
                 FamilyOf(node.type) == TypeFamily::Float) {
        opcode = spirv::OP_CONVERT_U_TO_F;
      } else if (FamilyOf(sourceType) == TypeFamily::Float &&
                 FamilyOf(node.type) == TypeFamily::Unsigned) {
        opcode = spirv::OP_CONVERT_F_TO_U;
      } else if ((FamilyOf(sourceType) == TypeFamily::Int &&
                  FamilyOf(node.type) == TypeFamily::Unsigned) ||
                 (FamilyOf(sourceType) == TypeFamily::Unsigned &&
                  FamilyOf(node.type) == TypeFamily::Int)) {
        // A signed and an unsigned value of one width hold the same bits.
        opcode = spirv::OP_BITCAST;
      }
      if (opcode == 0) {
        Fail(error, "the conversion is not supported by the SPIR-V builder yet");
        return 0;
      }
      const auto targetType = TypeId(node.type, error);
      if (targetType == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(opcode, {targetType, id, source});
      return id;
    }
    case IRNodeKind::Index: {
      if (SLTypeInfoOf(program.values[operands[0]].type).dimension != 0) {
        const auto* indexNode = program.NodeOf(operands[1]);
        if (indexNode == nullptr || indexNode->kind != IRNodeKind::ConstInt) {
          Fail(error, "a matrix column needs a constant index");
          return 0;
        }
        const auto matrixId = ValueIdOf(program, operands[0], error);
        const auto columnType = TypeId(node.type, error);
        if (matrixId == 0 || columnType == 0) {
          return 0;
        }
        writer.Sink(&writer.func);
        const auto id = writer.NewId();
        writer.Inst(spirv::OP_COMPOSITE_EXTRACT, {columnType, id, matrixId, indexNode->aux});
        return id;
      }
      if (!EnsureUniformBlock(program, error)) {
        return 0;
      }
      const auto array = operands[0];
      const auto member = uniformMemberIndices.find(array);
      if (member == uniformMemberIndices.end()) {
        Fail(error, "the array element reads a value that is not a uniform array");
        return 0;
      }
      const auto memberId = IntConstantId(static_cast<int32_t>(member->second), error);
      const auto elementType = TypeId(node.type, error);
      const auto elementPointer = PointerTypeId(node.type, spirv::STORAGE_UNIFORM, error);
      if (memberId == 0 || elementType == 0 || elementPointer == 0) {
        return 0;
      }
      const auto indexId = ValueIdOf(program, operands[1], error);
      if (indexId == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto accessId = writer.NewId();
      writer.Inst(spirv::OP_ACCESS_CHAIN,
                  {elementPointer, accessId, uniformBlockVariableId, memberId, indexId});
      const auto loadId = writer.NewId();
      writer.Inst(spirv::OP_LOAD, {elementType, loadId, accessId});
      return loadId;
    }
    case IRNodeKind::Builtin: {
      if (stage != ShaderStage::Fragment ||
          static_cast<IRBuiltin>(node.aux) != IRBuiltin::FragCoord) {
        Fail(error, "the builtin read is not supported by the SPIR-V builder yet");
        return 0;
      }
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(spirv::OP_LOAD, {type, id, fragCoordId});
      return id;
    }
    case IRNodeKind::ReadDestinationColor:
      Fail(error,
           "the Vulkan path has no framebuffer color read; the draw samples the "
           "destination instead");
      return 0;
    case IRNodeKind::Sample: {
      if (stage != ShaderStage::Fragment) {
        Fail(error, "implicit-lod texture sampling is only available in fragment shaders");
        return 0;
      }
      const auto sampledImage = LoadSampler(program, operands[0], error);
      const auto coordinate = ValueIdOf(program, operands[1], error);
      if (sampledImage == 0 || coordinate == 0) {
        return 0;
      }
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(spirv::OP_IMAGE_SAMPLE_IMPLICIT_LOD, {type, id, sampledImage, coordinate});
      return id;
    }
    case IRNodeKind::SampleLod: {
      const auto sampledImage = LoadSampler(program, operands[0], error);
      const auto coordinate = ValueIdOf(program, operands[1], error);
      const auto level = ValueIdOf(program, operands[2], error);
      const auto type = TypeId(node.type, error);
      if (sampledImage == 0 || coordinate == 0 || level == 0 || type == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(spirv::OP_IMAGE_SAMPLE_EXPLICIT_LOD,
                  {type, id, sampledImage, coordinate, spirv::IMAGE_OPERAND_LOD, level});
      return id;
    }
    case IRNodeKind::TextureSize: {
      const auto sampledImage = LoadSampler(program, operands[0], error);
      const auto level = ValueIdOf(program, operands[1], error);
      const auto type = TypeId(node.type, error);
      if (sampledImage == 0 || level == 0 || type == 0) {
        return 0;
      }
      if (imageTypeId == 0) {
        Fail(error, "the image type is not declared yet");
        return 0;
      }
      writer.Sink(&writer.func);
      const auto image = writer.NewId();
      writer.Inst(spirv::OP_IMAGE, {imageTypeId, image, sampledImage});
      const auto id = writer.NewId();
      writer.Inst(spirv::OP_IMAGE_QUERY_SIZE_LOD, {type, id, image, level});
      return id;
    }
    case IRNodeKind::SampleGrad: {
      const auto sampledImage = LoadSampler(program, operands[0], error);
      const auto coordinate = ValueIdOf(program, operands[1], error);
      const auto dPdx = ValueIdOf(program, operands[2], error);
      const auto dPdy = ValueIdOf(program, operands[3], error);
      const auto type = TypeId(node.type, error);
      if (sampledImage == 0 || coordinate == 0 || dPdx == 0 || dPdy == 0 || type == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(spirv::OP_IMAGE_SAMPLE_EXPLICIT_LOD,
                  {type, id, sampledImage, coordinate, spirv::IMAGE_OPERAND_GRAD, dPdx, dPdy});
      return id;
    }
    case IRNodeKind::ImageFetch: {
      const auto sampledImage = LoadSampler(program, operands[0], error);
      const auto coordinate = ValueIdOf(program, operands[1], error);
      const auto level = ValueIdOf(program, operands[2], error);
      const auto type = TypeId(node.type, error);
      if (sampledImage == 0 || coordinate == 0 || level == 0 || type == 0) {
        return 0;
      }
      // A fetch reads the image itself rather than the combined sampler.
      if (imageTypeId == 0) {
        Fail(error, "the image type is not declared yet");
        return 0;
      }
      writer.Sink(&writer.func);
      const auto image = writer.NewId();
      writer.Inst(spirv::OP_IMAGE, {imageTypeId, image, sampledImage});
      const auto id = writer.NewId();
      writer.Inst(spirv::OP_IMAGE_FETCH,
                  {type, id, image, coordinate, spirv::IMAGE_OPERAND_LOD, level});
      return id;
    }
    case IRNodeKind::Call: {
      const auto* desc = FindOperator(static_cast<OperatorID>(node.aux));
      if (desc == nullptr) {
        Fail(error, "the operator is missing from the manifest");
        return 0;
      }
      // The linked module from the bundle is an operator's only SPIR-V implementation. A module
      // missing here is a build-contract violation the draw reports, not a case to spell by hand
      // beside the .inc the module was compiled from.
      if (operatorBundle == nullptr) {
        Fail(error, "the program build passed no operator bundle to the SPIR-V builder");
        return 0;
      }
      const auto* artifact = operatorBundle->Find(static_cast<OperatorID>(node.aux));
      if (artifact == nullptr || artifact->spirvCount == 0) {
        Fail(error, "the bundle carries no SPIR-V module for operator " +
                        std::string(desc->debugName != nullptr ? desc->debugName : "?"));
        return 0;
      }
      const auto functionId = ImportFunction(*desc, *artifact, error);
      if (functionId == 0) {
        return 0;
      }
      std::vector<uint32_t> arguments = {};
      arguments.reserve(operands.size());
      for (const auto argument : operands) {
        const auto id = ValueIdOf(program, argument, error);
        if (id == 0) {
          return 0;
        }
        arguments.push_back(id);
      }
      return EmitFunctionCall(node.type, arguments, functionId, error);
    }
    case IRNodeKind::Construct: {
      std::vector<uint32_t> args = {};
      args.reserve(operands.size());
      for (const auto argument : operands) {
        const auto id = ValueIdOf(program, argument, error);
        if (id == 0) {
          return 0;
        }
        args.push_back(id);
      }
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      const auto dimension = MatrixDimension(node.type);
      if (dimension != 0 && args.size() == dimension * dimension) {
        // SPIR-V takes a matrix as its columns, never as a flat list of scalars, so a
        // matN(a, b, ...) constructor packs each column first. GLSL spells the arguments
        // column-major, which is the same order the columns are built in.
        const auto columnType = TypeId(MatrixColumnType(node.type), error);
        if (columnType == 0) {
          return 0;
        }
        writer.Sink(&writer.func);
        std::vector<uint32_t> columns = {};
        for (size_t column = 0; column < dimension; ++column) {
          const auto columnId = writer.NewId();
          std::vector<uint32_t> columnOperands = {columnType, columnId};
          for (size_t row = 0; row < dimension; ++row) {
            columnOperands.push_back(args[column * dimension + row]);
          }
          writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, columnOperands);
          columns.push_back(columnId);
        }
        const auto matrixId = writer.NewId();
        std::vector<uint32_t> matrixOperands = {type, matrixId};
        matrixOperands.insert(matrixOperands.end(), columns.begin(), columns.end());
        writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, matrixOperands);
        return matrixId;
      }
      const auto width = SLTypeComponentCount(node.type);
      if (width > 1 && args.size() == 1) {
        // GLSL's vec4(x) broadcasts one scalar to every component; SPIR-V takes one operand per
        // component, so the single operand repeats before the instruction is emitted.
        args.resize(static_cast<size_t>(width), args[0]);
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      std::vector<uint32_t> words = {type, id};
      words.insert(words.end(), args.begin(), args.end());
      writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, words);
      return id;
    }
    case IRNodeKind::Swizzle: {
      const auto mask = UnpackSwizzleMask(node.aux);
      if (operands.size() != 1 || mask.count == 0) {
        Fail(error, "a swizzle needs one source and a swizzle spelling");
        return 0;
      }
      const auto source = ValueIdOf(program, operands[0], error);
      if (source == 0) {
        return 0;
      }
      std::vector<uint32_t> indices = {};
      for (size_t index = 0; index < mask.count; ++index) {
        const auto component = mask.components[index];
        if (component > 3) {
          Fail(error, "the swizzle contains an unsupported component");
          return 0;
        }
        indices.push_back(component);
      }
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      if (node.type == SLType::Float) {
        if (indices.size() != 1) {
          Fail(error, "a scalar swizzle must select one component");
          return 0;
        }
        writer.Inst(spirv::OP_COMPOSITE_EXTRACT, {type, id, source, indices[0]});
      } else {
        std::vector<uint32_t> words = {type, id, source, source};
        words.insert(words.end(), indices.begin(), indices.end());
        writer.Inst(spirv::OP_VECTOR_SHUFFLE, words);
      }
      return id;
    }
    case IRNodeKind::Binary: {
      const auto left = ValueIdOf(program, operands[0], error);
      const auto right = ValueIdOf(program, operands[1], error);
      if (left == 0 || right == 0) {
        return 0;
      }
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      const auto op = static_cast<IRBinaryOp>(node.aux);
      const auto leftType = program.values[operands[0]].type;
      const auto rightType = program.values[operands[1]].type;
      if (op == IRBinaryOp::Min || op == IRBinaryOp::Max) {
        if (leftType != rightType || leftType != node.type) {
          Fail(error, "a min or max needs two operands of the same type");
          return 0;
        }
        if (IsFloatVector(leftType)) {
          return EmitFloatMinMax(node.type, op, left, right, error);
        }
        if (FamilyOf(leftType) == TypeFamily::Int) {
          return EmitIntMinMax(op, leftType, left, right, error);
        }
        if (FamilyOf(leftType) == TypeFamily::Unsigned) {
          return EmitUintMinMax(op, leftType, left, right, error);
        }
        Fail(error, "a min or max needs two operands of the same float or int type");
        return 0;
      }
      uint16_t opcode = 0;
      uint32_t vectorOperand = left;
      uint32_t scalarOperand = right;
      uint32_t leftOperand = left;
      uint32_t rightOperand = right;
      if (FamilyOf(leftType) == TypeFamily::Unsigned && leftType == rightType &&
          node.type == leftType) {
        switch (op) {
          case IRBinaryOp::Add:
            opcode = spirv::OP_I_ADD;
            break;
          case IRBinaryOp::Sub:
            opcode = spirv::OP_I_SUB;
            break;
          case IRBinaryOp::Mul:
            opcode = spirv::OP_I_MUL;
            break;
          case IRBinaryOp::Div:
            opcode = spirv::OP_U_DIV;
            break;
          case IRBinaryOp::Rem:
            opcode = spirv::OP_U_MOD;
            break;
          case IRBinaryOp::BitAnd:
            opcode = spirv::OP_BITWISE_AND;
            break;
          case IRBinaryOp::BitOr:
            opcode = spirv::OP_BITWISE_OR;
            break;
          case IRBinaryOp::BitXor:
            opcode = spirv::OP_BITWISE_XOR;
            break;
          case IRBinaryOp::ShiftLeft:
            opcode = spirv::OP_SHIFT_LEFT_LOGICAL;
            break;
          case IRBinaryOp::ShiftRight:
            // An unsigned value shifts in zeros.
            opcode = spirv::OP_SHIFT_RIGHT_LOGICAL;
            break;
          default:
            break;
        }
      } else if (FamilyOf(leftType) == TypeFamily::Int && leftType == rightType &&
                 node.type == leftType) {
        switch (op) {
          case IRBinaryOp::Add:
            opcode = spirv::OP_I_ADD;
            break;
          case IRBinaryOp::Sub:
            opcode = spirv::OP_I_SUB;
            break;
          case IRBinaryOp::Mul:
            opcode = spirv::OP_I_MUL;
            break;
          case IRBinaryOp::Div:
            opcode = spirv::OP_S_DIV;
            break;
          case IRBinaryOp::Rem:
            opcode = spirv::OP_S_REM;
            break;
          case IRBinaryOp::BitAnd:
            opcode = spirv::OP_BITWISE_AND;
            break;
          case IRBinaryOp::BitOr:
            opcode = spirv::OP_BITWISE_OR;
            break;
          case IRBinaryOp::BitXor:
            opcode = spirv::OP_BITWISE_XOR;
            break;
          case IRBinaryOp::ShiftLeft:
            opcode = spirv::OP_SHIFT_LEFT_LOGICAL;
            break;
          case IRBinaryOp::ShiftRight:
            // The right shift of a signed int keeps its sign in every text language.
            opcode = spirv::OP_SHIFT_RIGHT_ARITHMETIC;
            break;
          default:
            break;
        }
      } else if (op == IRBinaryOp::Mul && IsFloatVectorType(leftType) &&
                 rightType == SLType::Float) {
        opcode = spirv::OP_VECTOR_TIMES_SCALAR;
      } else if (op == IRBinaryOp::Mul && leftType == SLType::Float &&
                 IsFloatVectorType(rightType)) {
        opcode = spirv::OP_VECTOR_TIMES_SCALAR;
        vectorOperand = right;
        scalarOperand = left;
      } else if (MatrixDimension(leftType) != 0 && MatrixDimension(rightType) != 0) {
        // Two matrices of one dimension: a sum, a difference or a product. SPIR-V gives the product
        // its own opcode; the sum and the difference reuse the float ones, which accept matrix
        // operands. A matrix division has no opcode at all.
        if (leftType != rightType) {
          Fail(error, "the binary operands have incompatible matrix types");
          return 0;
        }
        switch (op) {
          case IRBinaryOp::Add:
            opcode = spirv::OP_F_ADD;
            break;
          case IRBinaryOp::Sub:
            opcode = spirv::OP_F_SUB;
            break;
          case IRBinaryOp::Mul:
            opcode = spirv::OP_MATRIX_TIMES_MATRIX;
            break;
          default:
            Fail(error, "a matrix division is not supported");
            return 0;
        }
      } else if (MatrixDimension(leftType) != 0 && op == IRBinaryOp::Mul &&
                 rightType == SLType::Float) {
        opcode = spirv::OP_MATRIX_TIMES_SCALAR;
      } else if (op == IRBinaryOp::Mul && leftType == SLType::Float &&
                 MatrixDimension(rightType) != 0) {
        // scalar * matrix: SPIR-V spells the product matrix times scalar, so the operands swap. The
        // IR allows the form the text languages print, so the builder lowers it instead of failing.
        opcode = spirv::OP_MATRIX_TIMES_SCALAR;
        leftOperand = right;
        rightOperand = left;
      } else if (MatrixDimension(leftType) != 0 && IsFloatVectorType(rightType)) {
        // mat * vec: the vector's width has to be the matrix's dimension.
        if (op != IRBinaryOp::Mul) {
          Fail(error, "the binary expression is not supported by the SPIR-V builder yet");
          return 0;
        }
        if (MatrixDimension(leftType) != SLTypeComponentCount(rightType)) {
          Fail(error, "a matrix times a vector needs matching dimensions");
          return 0;
        }
        opcode = spirv::OP_MATRIX_TIMES_VECTOR;
      } else if (IsFloatVectorType(leftType) && MatrixDimension(rightType) != 0) {
        if (op != IRBinaryOp::Mul) {
          Fail(error, "the binary expression is not supported by the SPIR-V builder yet");
          return 0;
        }
        if (SLTypeComponentCount(leftType) != MatrixDimension(rightType)) {
          Fail(error, "a vector times a matrix needs matching dimensions");
          return 0;
        }
        opcode = spirv::OP_VECTOR_TIMES_MATRIX;
      } else if (IsFloatVector(leftType) && IsFloatVector(rightType)) {
        if (leftType != rightType) {
          if (node.type == leftType && rightType == SLType::Float) {
            rightOperand = SplatScalar(right, leftType, error);
            if (rightOperand == 0) {
              return 0;
            }
          } else if (node.type == rightType && leftType == SLType::Float) {
            leftOperand = SplatScalar(left, rightType, error);
            if (leftOperand == 0) {
              return 0;
            }
          } else {
            Fail(error, "the binary operands have incompatible float types");
            return 0;
          }
        }
        switch (op) {
          case IRBinaryOp::Add:
            opcode = spirv::OP_F_ADD;
            break;
          case IRBinaryOp::Sub:
            opcode = spirv::OP_F_SUB;
            break;
          case IRBinaryOp::Mul:
            opcode = spirv::OP_F_MUL;
            break;
          case IRBinaryOp::Div:
            opcode = spirv::OP_F_DIV;
            break;
          default:
            break;
        }
      }
      if (opcode == 0) {
        Fail(error, "the binary expression is not supported by the SPIR-V builder yet");
        return 0;
      }
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      if (opcode == spirv::OP_VECTOR_TIMES_SCALAR) {
        writer.Inst(opcode, {type, id, vectorOperand, scalarOperand});
      } else {
        writer.Inst(opcode, {type, id, leftOperand, rightOperand});
      }
      return id;
    }
    case IRNodeKind::Derivative: {
      if (stage != ShaderStage::Fragment) {
        Fail(error, "a derivative is only available in fragment shaders");
        return 0;
      }
      const auto operand = ValueIdOf(program, operands[0], error);
      const auto type = TypeId(node.type, error);
      if (operand == 0 || type == 0) {
        return 0;
      }
      const auto op = static_cast<IRDerivativeOp>(node.aux);
      const uint16_t opcode = op == IRDerivativeOp::Dx   ? spirv::OP_DP_DX
                              : op == IRDerivativeOp::Dy ? spirv::OP_DP_DY
                                                         : spirv::OP_FWIDTH;
      writer.Sink(&writer.func);
      const auto id = writer.NewId();
      writer.Inst(opcode, {type, id, operand});
      return id;
    }
    case IRNodeKind::Math: {
      const auto op = static_cast<IRMathOp>(node.aux);
      const auto type = TypeId(node.type, error);
      if (type == 0) {
        return 0;
      }
      std::vector<uint32_t> args = {};
      args.reserve(operands.size());
      for (const auto operand : operands) {
        const auto id = ValueIdOf(program, operand, error);
        if (id == 0) {
          return 0;
        }
        args.push_back(id);
      }
      writer.Sink(&writer.func);
      if (op == IRMathOp::Mat3FromMat4) {
        // The upper-left 3x3 of a mat4: its first three columns, each narrowed to its first three
        // components, built into a mat3.
        const auto columnType = TypeId(SLType::Float4, error);
        const auto narrowType = TypeId(SLType::Float3, error);
        if (columnType == 0 || narrowType == 0) {
          return 0;
        }
        std::vector<uint32_t> columns = {};
        for (uint32_t column = 0; column < 3; ++column) {
          const auto columnId = writer.NewId();
          writer.Inst(spirv::OP_COMPOSITE_EXTRACT, {columnType, columnId, args[0], column});
          const auto narrowId = writer.NewId();
          writer.Inst(spirv::OP_VECTOR_SHUFFLE,
                      {narrowType, narrowId, columnId, columnId, 0, 1, 2});
          columns.push_back(narrowId);
        }
        const auto id = writer.NewId();
        std::vector<uint32_t> words = {type, id};
        words.insert(words.end(), columns.begin(), columns.end());
        writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, words);
        return id;
      }
      const auto id = writer.NewId();
      if (op == IRMathOp::Negate) {
        writer.Inst(spirv::OP_F_NEGATE, {type, id, args[0]});
        return id;
      }
      // The GLSL.std.450 instruction numbers: Floor 8, Sin 13, Cos 14, Atan2 25, Sqrt 31.
      if (op == IRMathOp::SmoothStep) {
        std::vector<uint8_t> scalar = {};
        for (const auto operand : operands) {
          scalar.push_back(program.values[operand].type == SLType::Float ? 1 : 0);
        }
        return EmitSmoothStep(node.type, args, scalar, error);
      }
      uint32_t instruction = 0;
      switch (op) {
        case IRMathOp::Pow:
          instruction = 26;
          break;
        case IRMathOp::Mix:
          // FMix is the mix of a float vector or scalar by a scalar weight.
          instruction = 73;
          break;
        case IRMathOp::Floor:
          instruction = 8;
          break;
        case IRMathOp::Sin:
          instruction = 13;
          break;
        case IRMathOp::Cos:
          instruction = 14;
          break;
        case IRMathOp::Atan2:
          instruction = 25;
          break;
        case IRMathOp::Sqrt:
          instruction = 31;
          break;
        case IRMathOp::Exp:
          instruction = 27;
          break;
        case IRMathOp::Exp2:
          instruction = 29;
          break;
        case IRMathOp::Log:
          instruction = 28;
          break;
        case IRMathOp::Log2:
          instruction = 30;
          break;
        case IRMathOp::InverseSqrt:
          instruction = 32;
          break;
        case IRMathOp::Tan:
          instruction = 15;
          break;
        case IRMathOp::Asin:
          instruction = 16;
          break;
        case IRMathOp::Acos:
          instruction = 17;
          break;
        case IRMathOp::Atan:
          instruction = 18;
          break;
        default:
          break;
      }
      if (instruction == 0 || glslStd450Id == 0) {
        Fail(error, "the math operation is not supported by the SPIR-V builder yet");
        return 0;
      }
      std::vector<uint32_t> words = {type, id, glslStd450Id, instruction};
      words.insert(words.end(), args.begin(), args.end());
      writer.Inst(spirv::OP_EXT_INST, words);
      return id;
    }
    default:
      break;
  }
  Fail(error, "the node is not a value the SPIR-V builder can emit");
  return 0;
}

bool SPIRVShaderBuilder::EmitNode(const ProgramIR& program, const StageIR& list, size_t index,
                                  std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  const auto& node = list.nodes[index];
  const auto operands = OperandsOf(list, node);
  switch (node.kind) {
    // The region values are emitted by the node that opens or closes their region.
    case IRNodeKind::LoopCounter:
    case IRNodeKind::LoopArg:
    case IRNodeKind::IfMerge:
    case IRNodeKind::LoopResult:
      return true;
    case IRNodeKind::ForBegin:
      return EmitForBegin(program, list, index, error);
    case IRNodeKind::ForEnd:
      return EmitForEnd(program, list, index, error);
    case IRNodeKind::IfBegin:
      return EmitIfBegin(program, list, index, error);
    case IRNodeKind::IfEnd:
      return EmitIfEnd(program, list, index, error);
    case IRNodeKind::BreakWhen:
      return EmitBreakWhen(program, list, node, error);
    case IRNodeKind::DiscardWhen: {
      if (stage != ShaderStage::Fragment) {
        return Fail(error, "a conditional discard is only valid in a fragment shader");
      }
      uint32_t kill = 0;
      if (!EmitCondition(program, list, node, &kill, error)) {
        return false;
      }
      writer.Sink(&writer.func);
      const auto killLabel = writer.NewId();
      const auto mergeLabel = writer.NewId();
      writer.Inst(spirv::OP_SELECTION_MERGE, {mergeLabel, 0});
      writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {kill, killLabel, mergeLabel});
      writer.Inst(spirv::OP_LABEL, {killLabel});
      writer.Inst(spirv::OP_KILL);
      writer.Inst(spirv::OP_LABEL, {mergeLabel});
      currentLabel = mergeLabel;
      return true;
    }
    case IRNodeKind::Discard: {
      if (stage != ShaderStage::Fragment) {
        return Fail(error, "a discard is only valid in a fragment shader");
      }
      const auto coverage = ValueIdOf(program, operands[0], error);
      if (coverage == 0) {
        return false;
      }
      // The three-channel early-out below extracts components 0 to 2, so a narrower condition
      // would read past the value's components.
      const auto conditionType = program.values[operands[0]].type;
      if (conditionType != SLType::Float3 && conditionType != SLType::Float4) {
        return Fail(error, "a discard condition must be a three or four component float value");
      }
      const auto floatType = TypeId(SLType::Float, error);
      const auto boolType = BoolTypeId(error);
      const auto zero = FloatConstantId(0.0f, error);
      if (floatType == 0 || boolType == 0 || zero == 0) {
        return false;
      }
      writer.Sink(&writer.func);
      uint32_t allChannelsClear = 0;
      for (size_t component = 0; component < 3; ++component) {
        const auto channel = writer.NewId();
        writer.Inst(spirv::OP_COMPOSITE_EXTRACT,
                    {floatType, channel, coverage, static_cast<uint32_t>(component)});
        const auto clear = writer.NewId();
        writer.Inst(spirv::OP_F_ORD_LESS_THAN_EQUAL, {boolType, clear, channel, zero});
        if (allChannelsClear == 0) {
          allChannelsClear = clear;
          continue;
        }
        const auto combined = writer.NewId();
        writer.Inst(spirv::OP_LOGICAL_AND, {boolType, combined, allChannelsClear, clear});
        allChannelsClear = combined;
      }
      const auto killLabel = writer.NewId();
      const auto mergeLabel = writer.NewId();
      writer.Inst(spirv::OP_SELECTION_MERGE, {mergeLabel, 0});
      writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {allChannelsClear, killLabel, mergeLabel});
      writer.Inst(spirv::OP_LABEL, {killLabel});
      writer.Inst(spirv::OP_KILL);
      writer.Inst(spirv::OP_LABEL, {mergeLabel});
      currentLabel = mergeLabel;
      return true;
    }
    case IRNodeKind::StoreColorOutput: {
      if (stage != ShaderStage::Fragment) {
        return Fail(error, "the color output is only written from a fragment shader");
      }
      const auto source = ValueIdOf(program, operands[0], error);
      if (source == 0) {
        return false;
      }
      writer.Sink(&writer.func);
      writer.Inst(spirv::OP_STORE, {outputPointerId, source});
      return true;
    }
    case IRNodeKind::StorePosition: {
      if (stage != ShaderStage::Vertex) {
        return Fail(error, "the clip-space position is only written from a vertex shader");
      }
      const auto source = ValueIdOf(program, operands[0], error);
      if (source == 0) {
        return false;
      }
      writer.Sink(&writer.func);
      writer.Inst(spirv::OP_STORE, {outputPointerId, source});
      return true;
    }
    case IRNodeKind::StoreVarying: {
      if (stage != ShaderStage::Vertex) {
        return Fail(error, "varying stores are only valid in vertex shaders");
      }
      const auto variable = EnsureVarying(program, operands[0], error);
      const auto source = ValueIdOf(program, operands[1], error);
      if (variable == 0 || source == 0) {
        return false;
      }
      writer.Sink(&writer.func);
      writer.Inst(spirv::OP_STORE, {variable, source});
      return true;
    }
    default:
      break;
  }
  const auto result = (*results)[index];
  if (result == INVALID_VALUE_ID) {
    return true;
  }
  const auto id = EmitPureNode(program, list, node, error);
  if (id == 0) {
    return false;
  }
  valueIds[result] = id;
  return true;
}

bool SPIRVShaderBuilder::EmitStage(const ProgramIR& program, ShaderStage which,
                                   std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  if (which != stage) {
    return Fail(error, "the builder was asked for the other stage's node list");
  }
  const auto& list = program.Stage(which);
  results = &list.results;
  valueIds.assign(program.values.size(), 0);
  for (size_t index = 0; index < list.nodes.size(); ++index) {
    if (!EmitNode(program, list, index, error)) {
      return false;
    }
  }
  return true;
}

uint32_t SPIRVShaderBuilder::ImportFunction(const OperatorDesc& desc,
                                            const OperatorArtifact& artifact, std::string* error) {
  if (!begun) {
    Fail(error, "the SPIR-V shader builder has not begun");
    return 0;
  }
  if (desc.glslSymbol == nullptr) {
    Fail(error, "the operator manifest has no function name for this operator");
    return 0;
  }
  EnsureLinkageCapability();
  for (const auto& existing : importedFunctions) {
    if (existing.symbol == desc.glslSymbol) {
      return existing.id;
    }
  }
  if (artifact.spirvCount <= 5 || artifact.spirv[0] != 0x07230203u) {
    Fail(error, "the operator bundle carries no SPIR-V image for this operator");
    return 0;
  }
  importedModules.push_back({artifact.spirv, artifact.spirvCount});

  ImportedFunction imported = {};
  imported.symbol = desc.glslSymbol;
  imported.returnTypeId = TypeId(desc.returnType, error);
  if (imported.returnTypeId == 0) {
    return 0;
  }
  for (const auto& param : desc.params) {
    const auto typeId = FunctionParamTypeId(param, error);
    if (typeId == 0) {
      return 0;
    }
    imported.paramTypeIds.push_back(typeId);
  }

  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  imported.functionType = writer.NewId();
  std::vector<uint32_t> functionTypeOperands = {imported.functionType, imported.returnTypeId};
  functionTypeOperands.insert(functionTypeOperands.end(), imported.paramTypeIds.begin(),
                              imported.paramTypeIds.end());
  writer.Inst(spirv::OP_TYPE_FUNCTION, functionTypeOperands);
  imported.id = writer.NewId();
  writer.Sink(saved);
  importedFunctions.push_back(std::move(imported));
  return importedFunctions.back().id;
}

uint32_t SPIRVShaderBuilder::EmitFunctionCall(SLType returnType, const std::vector<uint32_t>& args,
                                              uint32_t functionId, std::string* error) {
  if (!begun) {
    Fail(error, "the SPIR-V shader builder has not begun");
    return 0;
  }
  if (functionId == 0) {
    Fail(error, "the SPIR-V operator function has no id");
    return 0;
  }
  const auto typeId = TypeId(returnType, error);
  if (typeId == 0) {
    return 0;
  }
  const ImportedFunction* imported = nullptr;
  for (const auto& candidate : importedFunctions) {
    if (candidate.id == functionId) {
      imported = &candidate;
      break;
    }
  }
  if (imported == nullptr || imported->paramTypeIds.size() != args.size()) {
    Fail(error, "the SPIR-V operator function arguments do not match its declaration");
    return 0;
  }
  writer.Sink(&writer.func);
  std::vector<uint32_t> callArgs = {};
  for (size_t index = 0; index < args.size(); ++index) {
    if (samplerPointerArgs.count(args[index]) != 0) {
      // The sampler argument is the descriptor variable itself (a UniformConstant pointer) and
      // the imported parameter is exactly that type: it passes straight through, because staging
      // it through a Function-storage local would clash with the storage class.
      callArgs.push_back(args[index]);
      continue;
    }
    // Every other parameter is a Function-storage pointer while the argument is the plain value:
    // stage the value into a matching local and pass the local. The variable joins the entry
    // block at Finish instead of here: inserting it per call shifted the whole function body
    // once per parameter.
    const auto variableId = writer.NewId();
    entryVariables.push_back({(4u << 16) | spirv::OP_VARIABLE, imported->paramTypeIds[index],
                              variableId, spirv::STORAGE_FUNCTION});
    writer.Inst(spirv::OP_STORE, {variableId, args[index]});
    callArgs.push_back(variableId);
  }
  const auto resultId = writer.NewId();
  std::vector<uint32_t> operands = {typeId, resultId, functionId};
  operands.insert(operands.end(), callArgs.begin(), callArgs.end());
  writer.Inst(spirv::OP_FUNCTION_CALL, operands);
  return resultId;
}

std::vector<uint32_t> SPIRVShaderBuilder::Finish(std::string* error) {
  if (!begun || finished) {
    Fail(error, "the SPIR-V shader builder is not in a finishable state");
    return {};
  }
  if (!loopStack.empty()) {
    Fail(error,
         "a for loop is still open when the function ends, so its blocks would be "
         "unreachable");
    return {};
  }
  if (!branchStack.empty()) {
    Fail(error, "a branch is still open when the function ends");
    return {};
  }
  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_RETURN, {});
  writer.Inst(spirv::OP_FUNCTION_END, {});
  auto mainFunction = std::move(writer.func);
  writer.func.clear();
  // A local no instruction names is storage the module does not need. The scan marks every word
  // the function carries, so a variable whose id happens to appear as a literal survives; it never
  // drops one an instruction names.
  std::vector<bool> named(writer.nextId, false);
  for (const auto word : mainFunction) {
    if (word < named.size()) {
      named[word] = true;
    }
  }
  entryVariables.erase(std::remove_if(entryVariables.begin(), entryVariables.end(),
                                      [&named](const std::vector<uint32_t>& variable) {
                                        return variable[2] >= named.size() || !named[variable[2]];
                                      }),
                       entryVariables.end());
  // The remaining locals join the entry block here, newest first.
  if (!entryVariables.empty()) {
    size_t offset = 0;
    while (offset < mainFunction.size()) {
      const auto instruction = mainFunction[offset];
      const auto wordCount = instruction >> 16;
      if (wordCount == 0) {
        break;
      }
      if ((instruction & 0xFFFFu) == spirv::OP_LABEL) {
        std::vector<uint32_t> block = {};
        for (auto variable = entryVariables.rbegin(); variable != entryVariables.rend();
             ++variable) {
          block.insert(block.end(), variable->begin(), variable->end());
        }
        mainFunction.insert(mainFunction.begin() + static_cast<ptrdiff_t>(offset + wordCount),
                            block.begin(), block.end());
        break;
      }
      offset += wordCount;
    }
  }

  for (const auto& imported : importedFunctions) {
    writer.Sink(&writer.ann);
    std::vector<uint32_t> decoration = {imported.id, spirv::DECORATION_LINKAGE_ATTRIBUTES};
    const auto name = spirv::NameWords(imported.symbol.c_str());
    decoration.insert(decoration.end(), name.begin(), name.end());
    decoration.push_back(spirv::LINKAGE_TYPE_IMPORT);
    writer.Inst(spirv::OP_DECORATE, decoration);

    writer.Sink(&writer.func);
    writer.Inst(spirv::OP_FUNCTION, {imported.returnTypeId, imported.id, 0, imported.functionType});
    for (const auto paramType : imported.paramTypeIds) {
      const auto parameterId = writer.NewId();
      writer.Inst(spirv::OP_FUNCTION_PARAMETER, {paramType, parameterId});
    }
    writer.Inst(spirv::OP_FUNCTION_END, {});
  }
  writer.func.insert(writer.func.end(), mainFunction.begin(), mainFunction.end());

  std::vector<uint32_t> out = {};
  writer.Finish(&out);
  if (!importedModules.empty()) {
    std::vector<uint32_t> linked = {};
    std::string linkError = {};
    if (!LinkSPIRVModules({out.data(), out.size()}, importedModules, &linked, &linkError)) {
      Fail(error, linkError);
      return {};
    }
    out = std::move(linked);
  }
  finished = true;
  return out;
}

SPIRVFragmentShaderBuilder::SPIRVFragmentShaderBuilder()
    : SPIRVShaderBuilder(ShaderStage::Fragment) {
}

SPIRVVertexShaderBuilder::SPIRVVertexShaderBuilder() : SPIRVShaderBuilder(ShaderStage::Vertex) {
}

}  // namespace tgfx
