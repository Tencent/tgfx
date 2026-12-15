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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "SPIRVShaderBuilder.h"
#include <algorithm>
#include "SPIRVInterfaceLayout.h"
#include "gpu/ir/IRTypeRules.h"
#if defined(TGFX_USE_VULKAN)
#include "gpu/spirv/SPIRVLinker.h"
#endif

namespace tgfx {
namespace {

bool Fail(std::string* error, const char* message) {
  if (error != nullptr) {
    *error = message;
  }
  return false;
}

bool Fail(std::string* error, const std::string& message) {
  if (error != nullptr) {
    *error = message;
  }
  return false;
}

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

size_t FloatComponentCount(SLType type) {
  return SLTypeComponentCount(type);
}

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

// ExprPayload carries exactly ten payload types. ConstantBits reads the two constant payloads by
// hand rather than through the exhaustive visitor, so a new constant payload would silently become
// a literal zero; the assert makes the addition a compile error until this chain is extended.
static_assert(std::variant_size_v<ExprPayload> == 10,
              "a new expression payload must be reflected in ConstantBits");

static uint32_t ConstantBits(const IRExpr& expr) {
  if (const auto* constant = ExprData<FloatConstantData>(expr)) {
    return constant->bits;
  }
  if (const auto* constant = ExprData<IntConstantData>(expr)) {
    return constant->bits;
  }
  return 0;
}

uint32_t SPIRVShaderBuilder::ConstantId(const IRExpr& expr, std::string* error) {
  const auto key = (static_cast<uint64_t>(expr.type) << 32) | ConstantBits(expr);
  const auto found = constantIds.find(key);
  if (found != constantIds.end()) {
    return found->second;
  }
  const auto type = TypeId(expr.type, error);
  if (type == 0) {
    return 0;
  }
  auto* saved = writer.sink;
  writer.Sink(&writer.decl);
  const auto id = writer.NewId();
  writer.Inst(spirv::OP_CONSTANT, {type, id, ConstantBits(expr)});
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

uint32_t SPIRVShaderBuilder::EnsureAttribute(const ProgramIR& program, const IRValue& value,
                                             std::string* error) {
  const AttributeIR* attribute = nullptr;
  for (const auto& candidate : program.interface.attributes) {
    if (candidate.value == value.id) {
      attribute = &candidate;
      break;
    }
  }
  if (attribute == nullptr) {
    Fail(error, "the vertex attribute has no interface declaration");
    return 0;
  }
  const auto typeId = TypeId(value.type, error);
  const auto pointer = PointerTypeId(value.type, spirv::STORAGE_INPUT, error);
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

uint32_t SPIRVShaderBuilder::EnsureVarying(const ProgramIR& program, const IRValue& value,
                                           std::string* error) {
  const auto found = varyingVariables.find(value.id);
  if (found != varyingVariables.end()) {
    return found->second;
  }
  const VaryingIR* varying = nullptr;
  for (const auto& candidate : program.interface.varyings) {
    if (candidate.value == value.id) {
      varying = &candidate;
      break;
    }
  }
  if (varying == nullptr) {
    Fail(error, "the varying is missing from the interface");
    return 0;
  }
  const uint32_t storage =
      stage == ShaderStage::Vertex ? spirv::STORAGE_OUTPUT : spirv::STORAGE_INPUT;
  const auto typeId = TypeId(value.type, error);
  const auto pointer = PointerTypeId(value.type, storage, error);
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
  varyingVariables[value.id] = variableId;
  return variableId;
}

bool SPIRVShaderBuilder::StoreVarying(const ProgramIR& program, const LValue& dst, ValueID value,
                                      std::string* error) {
  if (stage != ShaderStage::Vertex) {
    return Fail(error, "varying stores are only valid in vertex shaders");
  }
  if (dst.swizzle.count != 0) {
    return Fail(error, "the SPIR-V builder does not support swizzled varying stores yet");
  }
  if (dst.base == INVALID_VALUE_ID || dst.base >= program.values.size() ||
      program.values[dst.base].kind != IRValueKind::Varying) {
    return Fail(error, "the varying store target is not a varying");
  }
  const auto variable = EnsureVarying(program, program.values[dst.base], error);
  if (variable == 0) {
    return false;
  }
  const auto source = EmitValueAsValue(program, value, error);
  if (source == 0) {
    return false;
  }
  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_STORE, {variable, source});
  return true;
}

bool SPIRVShaderBuilder::LoadCallArgument(const ProgramIR& program, ValueID value, uint32_t* id,
                                          std::string* error) {
  if (!EmitValue(program, value, id, error)) {
    return false;
  }
  const auto& irValue = program.values[value];
  if (irValue.kind == IRValueKind::Local && irValue.definingExpr == INVALID_EXPR_ID) {
    const auto type = TypeId(irValue.type, error);
    if (type == 0) {
      return false;
    }
    writer.Sink(&writer.func);
    const auto loaded = writer.NewId();
    writer.Inst(spirv::OP_LOAD, {type, loaded, *id});
    *id = loaded;
  }
  return true;
}

uint32_t SPIRVShaderBuilder::EmitValueAsValue(const ProgramIR& program, ValueID value,
                                              std::string* error) {
  uint32_t id = 0;
  if (!EmitValue(program, value, &id, error)) {
    return 0;
  }
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    return id;
  }
  const auto& irValue = program.values[value];
  if (irValue.kind == IRValueKind::Local && irValue.definingExpr == INVALID_EXPR_ID) {
    const auto type = TypeId(irValue.type, error);
    if (type == 0) {
      return 0;
    }
    writer.Sink(&writer.func);
    const auto loaded = writer.NewId();
    writer.Inst(spirv::OP_LOAD, {type, loaded, id});
    return loaded;
  }
  return id;
}

uint32_t SPIRVShaderBuilder::EnsureSamplerVariable(const ProgramIR& program, const IRValue& value,
                                                   std::string* error) {
  const auto found = samplerVariables.find(value.id);
  if (found != samplerVariables.end()) {
    return found->second;
  }
  uint32_t binding = 0;
  bool hasBinding = false;
  for (const auto& info : program.interface.samplers) {
    if (info.value == value.id) {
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
  samplerVariables.emplace(value.id, variableId);
  return variableId;
}

uint32_t SPIRVShaderBuilder::LoadSampler(const ProgramIR& program, ValueID sampler,
                                         std::string* error) {
  if (sampler == INVALID_VALUE_ID || sampler >= program.values.size()) {
    Fail(error, "the sampler has an invalid value");
    return 0;
  }
  const auto& samplerValue = program.values[sampler];
  if (samplerValue.kind != IRValueKind::Sampler) {
    Fail(error, "the sample operand is not a sampler");
    return 0;
  }
  if (samplerValue.type != SLType::Texture2DSampler) {
    Fail(error, std::string("the Vulkan path declares every image as a 2D image, so it cannot "
                            "sample a ") +
                    SamplerTypeName(samplerValue.type));
    return 0;
  }
  const auto variableId = EnsureSamplerVariable(program, samplerValue, error);
  if (variableId == 0) {
    return 0;
  }
  const auto sampledType = TypeId(SLType::Texture2DSampler, error);
  if (sampledType == 0) {
    return 0;
  }
  // Never cache the loaded sampled image: an id minted in a loop body does not dominate a later
  // read outside that loop. The descriptor variable is module scope, so a fresh load is always
  // valid here.
  writer.Sink(&writer.func);
  const auto loadId = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {sampledType, loadId, variableId});
  return loadId;
}

uint32_t SPIRVShaderBuilder::IntConstantId(int32_t value, std::string* error) {
  return ConstantId(IRExpr(SLType::Int, IntConstantData{static_cast<uint32_t>(value)}), error);
}

uint32_t SPIRVShaderBuilder::FloatConstantId(float value, std::string* error) {
  return ConstantId(IRExpr(SLType::Float, FloatConstantData{FloatBits(value)}), error);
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
      writer.Inst(spirv::OP_MEMBER_DECORATE, {uniformBlockTypeId, static_cast<uint32_t>(index),
                                              spirv::DECORATION_MATRIX_STRIDE, 16});
      writer.Inst(spirv::OP_MEMBER_DECORATE,
                  {uniformBlockTypeId, static_cast<uint32_t>(index), spirv::DECORATION_COL_MAJOR});
    }
  }
  writer.Sink(saved);
  return true;
}

uint32_t SPIRVShaderBuilder::EmitUniformValue(const ProgramIR& program, const IRValue& value,
                                              std::string* error) {
  if (!EnsureUniformBlock(program, error)) {
    return 0;
  }
  const auto member = uniformMemberIndices.find(value.id);
  if (member == uniformMemberIndices.end()) {
    Fail(error, "the uniform has no member in the SPIR-V block");
    return 0;
  }
  const auto typeId = TypeId(value.type, error);
  const auto pointer = PointerTypeId(value.type, spirv::STORAGE_UNIFORM, error);
  if (typeId == 0 || pointer == 0) {
    return 0;
  }
  const auto memberId = IntConstantId(static_cast<int32_t>(member->second), error);
  if (memberId == 0) {
    return 0;
  }
  if (uniformArrayTypeIds.count(value.id) != 0) {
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

bool SPIRVShaderBuilder::BeginForLoop(const ProgramIR& program, const IRStatement& statement,
                                      std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  // The counter's IR value rides the statement, so a nested loop with a reused counter name
  // cannot resolve to the wrong value.
  const ValueID counterValueId = statement.loopCounter;
  if (counterValueId == INVALID_VALUE_ID || counterValueId >= program.values.size()) {
    return Fail(error, "the for loop counter has no IR value");
  }
  uint32_t counterVariable = 0;
  const auto known = valueIds.find(counterValueId);
  if (known != valueIds.end()) {
    counterVariable = known->second;
  } else {
    return Fail(error, "the for loop counter must be declared with the function locals");
  }
  uint32_t initId = 0;
  uint32_t boundId = 0;
  // The three header operands resolve before the loop structure opens, so every definition they
  // mint dominates all uses inside the loop and after it. The value form also covers a bare
  // local: its storage pointer would otherwise reach the counter store and the guard compare.
  initId = EmitValueAsValue(program, statement.loopInit, error);
  boundId = EmitValueAsValue(program, statement.loopBound, error);
  const auto stepId = EmitValueAsValue(program, statement.loopStep, error);
  if (initId == 0 || boundId == 0 || stepId == 0) {
    return false;
  }
  const auto intType = TypeId(SLType::Int, error);
  const auto boolType = BoolTypeId(error);
  if (intType == 0 || boolType == 0) {
    return false;
  }
  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_STORE, {counterVariable, initId});
  const auto headerLabel = writer.NewId();
  const auto bodyLabel = writer.NewId();
  const auto continueLabel = writer.NewId();
  const auto exitLabel = writer.NewId();
  writer.Inst(spirv::OP_BRANCH, {headerLabel});
  writer.Inst(spirv::OP_LABEL, {headerLabel});
  const auto counter = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {intType, counter, counterVariable});
  const auto guard = writer.NewId();
  writer.Inst(spirv::OP_S_LESS_THAN_EQUAL, {boolType, guard, counter, boundId});
  writer.Inst(spirv::OP_LOOP_MERGE, {exitLabel, continueLabel, 0});
  writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {guard, bodyLabel, exitLabel});
  writer.Inst(spirv::OP_LABEL, {bodyLabel});
  loopStack.push_back({headerLabel, continueLabel, exitLabel, counterVariable, stepId});
  return true;
}

bool SPIRVShaderBuilder::EndForLoop(std::string* error) {
  if (loopStack.empty()) {
    return Fail(error, "a for loop end has no matching begin");
  }
  const auto loop = loopStack.back();
  const auto intType = TypeId(SLType::Int, error);
  if (intType == 0) {
    return false;
  }
  // The increment belongs to its own continue block: a back edge that sits in the body does not
  // post-dominate a continue target that can still branch straight to the merge block.
  writer.Inst(spirv::OP_BRANCH, {loop.continueLabel});
  writer.Inst(spirv::OP_LABEL, {loop.continueLabel});
  const auto counter = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {intType, counter, loop.counterVariable});
  const auto next = writer.NewId();
  writer.Inst(spirv::OP_I_ADD, {intType, next, counter, loop.stepId});
  writer.Inst(spirv::OP_STORE, {loop.counterVariable, next});
  writer.Inst(spirv::OP_BRANCH, {loop.headerLabel});
  writer.Inst(spirv::OP_LABEL, {loop.exitLabel});
  // The loop's blocks are closed: the ids they defined stop dominating anything after them, so
  // the cache drops them and a later read re-emits at its own position.
  for (const auto value : loopStack.back().emittedValues) {
    valueIds.erase(value);
  }
  loopStack.pop_back();
  return true;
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
    const auto name = spirv::NameWords(fragment ? "outputColor" : VERTEX_POSITION_NAME);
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
  begun = true;
  return true;
}

bool SPIRVShaderBuilder::DeclareLocals(const ProgramIR& program, std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  // A local belongs to exactly one stage, so the other stage's locals are never read here and
  // declaring them would only add storage no instruction touches.
  for (const auto& value : program.values) {
    if (value.kind != IRValueKind::Local || value.definingExpr != INVALID_EXPR_ID ||
        value.stage != stage || valueIds.find(value.id) != valueIds.end()) {
      continue;
    }
    const auto pointer = PointerTypeId(value.type, spirv::STORAGE_FUNCTION, error);
    if (pointer == 0) {
      return false;
    }
    const auto variableId = writer.NewId();
    entryVariables.push_back(
        {(4u << 16) | spirv::OP_VARIABLE, pointer, variableId, spirv::STORAGE_FUNCTION});
    valueIds[value.id] = variableId;
  }
  return true;
}

bool SPIRVShaderBuilder::Assign(const ProgramIR& program, const LValue& dst, ValueID value,
                                std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  if (dst.swizzle.count != 0) {
    return AssignSwizzled(program, dst, value, error);
  }
  uint32_t target = 0;
  if (!EmitValue(program, dst.base, &target, error)) {
    return false;
  }
  const auto source = EmitValueAsValue(program, value, error);
  if (source == 0) {
    return false;
  }
  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_STORE, {target, source});
  return true;
}

bool SPIRVShaderBuilder::AssignSwizzled(const ProgramIR& program, const LValue& dst, ValueID value,
                                        std::string* error) {
  uint32_t target = 0;
  if (!EmitValue(program, dst.base, &target, error)) {
    return false;
  }
  const auto baseType = TypeId(program.values[dst.base].type, error);
  if (baseType == 0) {
    return false;
  }
  const auto source = EmitValueAsValue(program, value, error);
  if (source == 0) {
    return false;
  }
  const auto sourceType = program.values[value].type;
  const auto sourceComponents = FloatComponentCount(sourceType);
  if (sourceComponents == 0 || (sourceComponents != 1 && sourceComponents != dst.swizzle.count)) {
    return Fail(error, "a swizzled assignment needs a scalar or a vector of the swizzle's width");
  }
  writer.Sink(&writer.func);
  const auto loaded = writer.NewId();
  writer.Inst(spirv::OP_LOAD, {baseType, loaded, target});
  uint32_t composite = loaded;
  for (size_t index = 0; index < dst.swizzle.count; ++index) {
    const auto componentIndex = dst.swizzle.components[index];
    uint32_t component = source;
    if (sourceType != SLType::Float) {
      const auto floatType = TypeId(SLType::Float, error);
      if (floatType == 0) {
        return false;
      }
      component = writer.NewId();
      writer.Inst(spirv::OP_COMPOSITE_EXTRACT,
                  {floatType, component, source, static_cast<uint32_t>(index)});
    }
    const auto updated = writer.NewId();
    writer.Inst(spirv::OP_COMPOSITE_INSERT,
                {baseType, updated, component, composite, componentIndex});
    composite = updated;
  }
  writer.Inst(spirv::OP_STORE, {target, composite});
  return true;
}

bool SPIRVShaderBuilder::EmitDiscard(const ProgramIR& program, ValueID condition,
                                     std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  if (stage != ShaderStage::Fragment) {
    return Fail(error, "a discard is only valid in a fragment shader");
  }
  const auto coverage = EmitValueAsValue(program, condition, error);
  if (coverage == 0) {
    return false;
  }
  // The three-channel early-out below extracts components 0 to 2, so a narrower condition would
  // read past the value's components.
  const auto conditionType = program.values[condition].type;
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
  return true;
}

bool SPIRVShaderBuilder::EmitTest(const ProgramIR& program, const IRStatement& statement,
                                  uint32_t* result, std::string* error) {
  const auto left = statement.src;
  if (left == INVALID_VALUE_ID || left >= program.values.size()) {
    return Fail(error, "a conditional test reads an unknown value");
  }
  uint32_t leftId = 0;
  uint32_t rightId = 0;
  uint16_t opcode = 0;
  if (statement.condOp == IRConditionOp::GreaterThanZero) {
    if (program.values[left].type != SLType::Float) {
      return Fail(error, "a greater-than-zero test must read one float value");
    }
    leftId = EmitValueAsValue(program, left, error);
    rightId = FloatConstantId(0.0f, error);
    opcode = spirv::OP_F_ORD_GREATER_THAN;
  } else {
    const auto right = statement.condRight;
    if (right == INVALID_VALUE_ID || right >= program.values.size()) {
      return Fail(error, "a conditional test reads an unknown value");
    }
    const bool integer = FamilyOf(program.values[left].type) == TypeFamily::Int;
    leftId = EmitValueAsValue(program, left, error);
    rightId = EmitValueAsValue(program, right, error);
    switch (statement.condOp) {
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
        break;
    }
  }
  const auto boolType = BoolTypeId(error);
  if (leftId == 0 || rightId == 0 || boolType == 0 || opcode == 0) {
    return false;
  }
  writer.Sink(&writer.func);
  *result = writer.NewId();
  writer.Inst(opcode, {boolType, *result, leftId, rightId});
  return true;
}

bool SPIRVShaderBuilder::EmitDiscardWhen(const ProgramIR& program, const IRStatement& statement,
                                         std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  if (stage != ShaderStage::Fragment) {
    return Fail(error, "a conditional discard is only valid in a fragment shader");
  }
  uint32_t kill = 0;
  if (!EmitTest(program, statement, &kill, error)) {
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
  return true;
}

bool SPIRVShaderBuilder::BeginIf(const ProgramIR& program, const IRStatement& statement,
                                 std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  uint32_t test = 0;
  if (!EmitTest(program, statement, &test, error)) {
    return false;
  }
  writer.Sink(&writer.func);
  const auto bodyLabel = writer.NewId();
  const auto mergeLabel = writer.NewId();
  // A structured selection: the merge block is named ahead of the branch, and the false edge goes
  // straight to it, which is the path a skipped body takes.
  writer.Inst(spirv::OP_SELECTION_MERGE, {mergeLabel, 0});
  writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {test, bodyLabel, mergeLabel});
  writer.Inst(spirv::OP_LABEL, {bodyLabel});
  branchStack.push_back({mergeLabel});
  return true;
}

bool SPIRVShaderBuilder::EndIf(std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  if (branchStack.empty()) {
    return Fail(error, "a branch end has no matching begin");
  }
  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_BRANCH, {branchStack.back().mergeLabel});
  writer.Inst(spirv::OP_LABEL, {branchStack.back().mergeLabel});
  // The body's blocks are closed: the ids they defined do not dominate the merge block, so the
  // cache drops them and a later read re-emits at its own position.
  for (const auto value : branchStack.back().emittedValues) {
    valueIds.erase(value);
  }
  branchStack.pop_back();
  return true;
}

bool SPIRVShaderBuilder::EmitBreakWhen(const ProgramIR& program, const IRStatement& statement,
                                       std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  if (loopStack.empty()) {
    return Fail(error, "a break has no open loop to leave");
  }
  uint32_t leave = 0;
  if (!EmitTest(program, statement, &leave, error)) {
    return false;
  }
  const auto& loop = loopStack.back();
  writer.Sink(&writer.func);
  // The loop header already named the exit as its merge block, so this branch needs no selection
  // merge of its own. The false edge continues into a fresh block, because a block ends in exactly
  // one terminator and the statements after the break still have to emit.
  const auto nextLabel = writer.NewId();
  writer.Inst(spirv::OP_BRANCH_CONDITIONAL, {leave, loop.exitLabel, nextLabel});
  writer.Inst(spirv::OP_LABEL, {nextLabel});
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

uint32_t SPIRVShaderBuilder::EmitIntMinMax(IRBinaryOp comparisonOp, uint32_t left, uint32_t right,
                                           std::string* error) {
  const auto type = TypeId(SLType::Int, error);
  if (type == 0) {
    return 0;
  }
  const auto conditionType = BoolTypeId(error);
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

// One overload per payload type: a new payload type without an overload fails the compile here.
struct SPIRVPayloadEmitter {
  SPIRVShaderBuilder* self = nullptr;
  const ProgramIR& program;
  const IRExpr& expr;
  ValueID resultId = INVALID_VALUE_ID;
  std::string* error = nullptr;

  uint32_t operator()(const FloatConstantData& /*payload*/) const {
    return self->ConstantId(expr, error);
  }

  uint32_t operator()(const IntConstantData& /*payload*/) const {
    return self->ConstantId(expr, error);
  }

  uint32_t operator()(const ConvertData& data) const {
    if (data.source == INVALID_VALUE_ID) {
      Fail(error, "a conversion needs one source");
      return 0;
    }
    const auto sourceType = program.values[data.source].type;
    if (sourceType == expr.type) {
      return self->EmitValueAsValue(program, data.source, error);
    }
    uint16_t opcode = 0;
    if (sourceType == SLType::Int && expr.type == SLType::Float) {
      opcode = spirv::OP_CONVERT_S_TO_F;
    } else if (sourceType == SLType::Float && expr.type == SLType::Int) {
      opcode = spirv::OP_CONVERT_F_TO_S;
    }
    if (opcode == 0) {
      Fail(error, "the conversion is not supported by the SPIR-V builder yet");
      return 0;
    }
    const auto source = self->EmitValueAsValue(program, data.source, error);
    if (source == 0) {
      return 0;
    }
    const auto targetType = self->TypeId(expr.type, error);
    if (targetType == 0) {
      return 0;
    }
    self->writer.Sink(&self->writer.func);
    const auto id = self->writer.NewId();
    self->writer.Inst(opcode, {targetType, id, source});
    return id;
  }

  uint32_t operator()(const IndexData& data) const {
    if (!self->EnsureUniformBlock(program, error)) {
      return 0;
    }
    const auto& array = program.values[data.args[0]];
    const auto member = self->uniformMemberIndices.find(array.id);
    if (member == self->uniformMemberIndices.end()) {
      Fail(error, "the array element reads a value that is not a uniform array");
      return 0;
    }
    const auto memberId = self->IntConstantId(static_cast<int32_t>(member->second), error);
    const auto elementType = self->TypeId(expr.type, error);
    const auto elementPointer = self->PointerTypeId(expr.type, spirv::STORAGE_UNIFORM, error);
    if (memberId == 0 || elementType == 0 || elementPointer == 0) {
      return 0;
    }
    // The index is an integer value, never a pointer: a loop counter is a Function-storage local,
    // so EmitValue would hand OpAccessChain its variable id instead of an OpLoad result.
    const auto indexId = self->EmitValueAsValue(program, data.args[1], error);
    if (indexId == 0) {
      return 0;
    }
    self->writer.Sink(&self->writer.func);
    const auto accessId = self->writer.NewId();
    self->writer.Inst(spirv::OP_ACCESS_CHAIN,
                      {elementPointer, accessId, self->uniformBlockVariableId, memberId, indexId});
    const auto loadId = self->writer.NewId();
    self->writer.Inst(spirv::OP_LOAD, {elementType, loadId, accessId});
    return loadId;
  }

  uint32_t operator()(const BuiltinData& data) const {
    if (self->stage != ShaderStage::Fragment || data.builtin != IRBuiltin::FragCoord) {
      Fail(error, "the builtin read is not supported by the SPIR-V builder yet");
      return 0;
    }
    const auto type = self->TypeId(expr.type, error);
    if (type == 0) {
      return 0;
    }
    self->writer.Sink(&self->writer.func);
    const auto id = self->writer.NewId();
    self->writer.Inst(spirv::OP_LOAD, {type, id, self->fragCoordId});
    return id;
  }

  uint32_t operator()(const SampleData& data) const {
    if (self->stage != ShaderStage::Fragment) {
      Fail(error, "implicit-lod texture sampling is only available in fragment shaders");
      return 0;
    }
    const auto sampledImage = self->LoadSampler(program, data.args[0], error);
    uint32_t coordinate = 0;
    if (sampledImage == 0 || !self->EmitValue(program, data.args[1], &coordinate, error)) {
      return 0;
    }
    const auto& coordinateValue = program.values[data.args[1]];
    if (coordinateValue.kind == IRValueKind::Local &&
        coordinateValue.definingExpr == INVALID_EXPR_ID) {
      const auto coordinateType = self->TypeId(coordinateValue.type, error);
      if (coordinateType == 0) {
        return 0;
      }
      self->writer.Sink(&self->writer.func);
      const auto loaded = self->writer.NewId();
      self->writer.Inst(spirv::OP_LOAD, {coordinateType, loaded, coordinate});
      coordinate = loaded;
    }
    const auto type = self->TypeId(expr.type, error);
    if (type == 0) {
      return 0;
    }
    self->writer.Sink(&self->writer.func);
    const auto id = self->writer.NewId();
    self->writer.Inst(spirv::OP_IMAGE_SAMPLE_IMPLICIT_LOD, {type, id, sampledImage, coordinate});
    return id;
  }

  uint32_t operator()(const CallData& data) const {
    const auto* desc = FindOperator(data.op);
    if (desc == nullptr) {
      Fail(error, "the operator is missing from the manifest");
      return 0;
    }
    // The linked module from the bundle is an operator's only SPIR-V implementation. A module
    // missing here is a build-contract violation the draw reports, not a case to spell by hand
    // beside the .inc the module was compiled from.
    if (self->operatorBundle == nullptr) {
      Fail(error, "the program build passed no operator bundle to the SPIR-V builder");
      return 0;
    }
    const auto* artifact = self->operatorBundle->Find(data.op);
    if (artifact == nullptr || artifact->spirvCount == 0) {
      Fail(error, "the bundle carries no SPIR-V module for operator " +
                      std::string(desc->debugName != nullptr ? desc->debugName : "?"));
      return 0;
    }
    const auto functionId = self->ImportFunction(*desc, *artifact, error);
    if (functionId == 0) {
      return 0;
    }
    std::vector<uint32_t> arguments = {};
    for (const auto argument : ExprArgs(program, expr)) {
      uint32_t id = 0;
      if (!self->LoadCallArgument(program, argument, &id, error)) {
        return 0;
      }
      arguments.push_back(id);
    }
    return self->EmitFunctionCall(resultId, expr.type, arguments, functionId, error);
  }

  uint32_t operator()(const ConstructData&) const {
    std::vector<uint32_t> args = {};
    for (const auto argument : ExprArgs(program, expr)) {
      const auto id = self->EmitValueAsValue(program, argument, error);
      if (id == 0) {
        return 0;
      }
      args.push_back(id);
    }
    const auto type = self->TypeId(expr.type, error);
    if (type == 0) {
      return 0;
    }
    const auto dimension = MatrixDimension(expr.type);
    if (dimension != 0 && args.size() == dimension * dimension) {
      // SPIR-V takes a matrix as its columns, never as a flat list of scalars, so a
      // matN(a, b, ...) constructor packs each column first. GLSL spells the arguments
      // column-major, which is the same order the columns are built in.
      const auto columnType = self->TypeId(MatrixColumnType(expr.type), error);
      if (columnType == 0) {
        return 0;
      }
      self->writer.Sink(&self->writer.func);
      std::vector<uint32_t> columns = {};
      for (size_t column = 0; column < dimension; ++column) {
        const auto columnId = self->writer.NewId();
        std::vector<uint32_t> columnOperands = {columnType, columnId};
        for (size_t row = 0; row < dimension; ++row) {
          columnOperands.push_back(args[column * dimension + row]);
        }
        self->writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, columnOperands);
        columns.push_back(columnId);
      }
      const auto matrixId = self->writer.NewId();
      std::vector<uint32_t> matrixOperands = {type, matrixId};
      matrixOperands.insert(matrixOperands.end(), columns.begin(), columns.end());
      self->writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, matrixOperands);
      return matrixId;
    }
    const auto width = SLTypeComponentCount(expr.type);
    if (width > 1 && args.size() == 1) {
      // GLSL's vec4(x) broadcasts one scalar to every component; SPIR-V takes one operand per
      // component, so the single operand repeats before the instruction is emitted.
      args.resize(static_cast<size_t>(width), args[0]);
    }
    self->writer.Sink(&self->writer.func);
    const auto id = self->writer.NewId();
    std::vector<uint32_t> operands = {type, id};
    operands.insert(operands.end(), args.begin(), args.end());
    self->writer.Inst(spirv::OP_COMPOSITE_CONSTRUCT, operands);
    return id;
  }

  uint32_t operator()(const SwizzleData& data) const {
    if (data.source == INVALID_VALUE_ID || data.mask.count == 0) {
      Fail(error, "a swizzle needs one source and a swizzle spelling");
      return 0;
    }
    const auto source = self->EmitValueAsValue(program, data.source, error);
    if (source == 0) {
      return 0;
    }
    std::vector<uint32_t> indices = {};
    for (size_t index = 0; index < data.mask.count; ++index) {
      const auto component = data.mask.components[index];
      if (component > 3) {
        Fail(error, "the swizzle contains an unsupported component");
        return 0;
      }
      indices.push_back(component);
    }
    const auto type = self->TypeId(expr.type, error);
    if (type == 0) {
      return 0;
    }
    self->writer.Sink(&self->writer.func);
    const auto id = self->writer.NewId();
    if (expr.type == SLType::Float) {
      if (indices.size() != 1) {
        Fail(error, "a scalar swizzle must select one component");
        return 0;
      }
      self->writer.Inst(spirv::OP_COMPOSITE_EXTRACT, {type, id, source, indices[0]});
    } else {
      std::vector<uint32_t> operands = {type, id, source, source};
      operands.insert(operands.end(), indices.begin(), indices.end());
      self->writer.Inst(spirv::OP_VECTOR_SHUFFLE, operands);
    }
    return id;
  }

  uint32_t operator()(const BinaryData& data) const {
    const auto left = self->EmitValueAsValue(program, data.args[0], error);
    const auto right = self->EmitValueAsValue(program, data.args[1], error);
    if (left == 0 || right == 0) {
      return 0;
    }
    const auto type = self->TypeId(expr.type, error);
    if (type == 0) {
      return 0;
    }
    uint16_t opcode = 0;
    const auto leftType = program.values[data.args[0]].type;
    const auto rightType = program.values[data.args[1]].type;
    if (data.op == IRBinaryOp::Min || data.op == IRBinaryOp::Max) {
      if (leftType != rightType || leftType != expr.type) {
        Fail(error, "a min or max needs two operands of the same type");
        return 0;
      }
      if (IsFloatVector(leftType)) {
        return self->EmitFloatMinMax(expr.type, data.op, left, right, error);
      }
      if (leftType == SLType::Int) {
        return self->EmitIntMinMax(data.op, left, right, error);
      }
      Fail(error, "a min or max needs two operands of the same float or int type");
      return 0;
    }
    uint32_t vectorOperand = left;
    uint32_t scalarOperand = right;
    uint32_t leftOperand = left;
    uint32_t rightOperand = right;
    if (leftType == SLType::Int && rightType == SLType::Int && expr.type == SLType::Int) {
      switch (data.op) {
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
        default:
          break;
      }
    } else if (data.op == IRBinaryOp::Mul && IsFloatVectorType(leftType) &&
               rightType == SLType::Float) {
      opcode = spirv::OP_VECTOR_TIMES_SCALAR;
    } else if (data.op == IRBinaryOp::Mul && leftType == SLType::Float &&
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
      switch (data.op) {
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
    } else if (MatrixDimension(leftType) != 0 && data.op == IRBinaryOp::Mul &&
               rightType == SLType::Float) {
      opcode = spirv::OP_MATRIX_TIMES_SCALAR;
    } else if (data.op == IRBinaryOp::Mul && leftType == SLType::Float &&
               MatrixDimension(rightType) != 0) {
      // scalar * matrix: SPIR-V spells the product matrix times scalar, so the operands swap. The
      // IR allows the form the text languages print, so the builder lowers it instead of failing.
      opcode = spirv::OP_MATRIX_TIMES_SCALAR;
      leftOperand = right;
      rightOperand = left;
    } else if (MatrixDimension(leftType) != 0 && IsFloatVectorType(rightType)) {
      // mat * vec: the vector's width has to be the matrix's dimension.
      if (data.op != IRBinaryOp::Mul) {
        Fail(error, "the binary expression is not supported by the SPIR-V builder yet");
        return 0;
      }
      if (MatrixDimension(leftType) != SLTypeComponentCount(rightType)) {
        Fail(error, "a matrix times a vector needs matching dimensions");
        return 0;
      }
      opcode = spirv::OP_MATRIX_TIMES_VECTOR;
    } else if (IsFloatVectorType(leftType) && MatrixDimension(rightType) != 0) {
      if (data.op != IRBinaryOp::Mul) {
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
        if (expr.type == leftType && rightType == SLType::Float) {
          rightOperand = self->SplatScalar(right, leftType, error);
          if (rightOperand == 0) {
            return 0;
          }
        } else if (expr.type == rightType && leftType == SLType::Float) {
          leftOperand = self->SplatScalar(left, rightType, error);
          if (leftOperand == 0) {
            return 0;
          }
        } else {
          Fail(error, "the binary operands have incompatible float types");
          return 0;
        }
      }
      switch (data.op) {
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
    self->writer.Sink(&self->writer.func);
    const auto id = self->writer.NewId();
    if (opcode == spirv::OP_VECTOR_TIMES_SCALAR) {
      self->writer.Inst(opcode, {type, id, vectorOperand, scalarOperand});
    } else {
      self->writer.Inst(opcode, {type, id, leftOperand, rightOperand});
    }
    return id;
  }
};

uint32_t SPIRVShaderBuilder::EmitExpr(const ProgramIR& program, const IRExpr& expr,
                                      ValueID resultId, std::string* error) {
  return VisitExpr(expr, SPIRVPayloadEmitter{this, program, expr, resultId, error});
}

bool SPIRVShaderBuilder::EmitValue(const ProgramIR& program, ValueID value, uint32_t* resultId,
                                   std::string* error) {
  if (resultId == nullptr) {
    return Fail(error, "the SPIR-V result id is null");
  }
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    return Fail(error, "the value has an invalid id");
  }
  const auto found = valueIds.find(value);
  if (found != valueIds.end()) {
    *resultId = found->second;
    return true;
  }
  const auto& irValue = program.values[value];
  if (irValue.kind == IRValueKind::Uniform) {
    const auto id = EmitUniformValue(program, irValue, error);
    if (id == 0) {
      return false;
    }
    CacheValueId(program, value, id);
    *resultId = id;
    return true;
  }
  if (irValue.kind == IRValueKind::Attribute) {
    const auto id = EnsureAttribute(program, irValue, error);
    if (id == 0) {
      return false;
    }
    CacheValueId(program, value, id);
    *resultId = id;
    return true;
  }
  if (irValue.kind == IRValueKind::Varying) {
    if (stage != ShaderStage::Fragment) {
      return Fail(error, "vertex varying outputs are store-only values");
    }
    const auto variable = EnsureVarying(program, irValue, error);
    const auto typeId = TypeId(irValue.type, error);
    if (variable == 0 || typeId == 0) {
      return false;
    }
    writer.Sink(&writer.func);
    const auto id = writer.NewId();
    writer.Inst(spirv::OP_LOAD, {typeId, id, variable});
    CacheValueId(program, value, id);
    *resultId = id;
    return true;
  }
  if (irValue.kind == IRValueKind::Sampler) {
    // A linked operator call takes the sampler's descriptor slot itself (the UniformConstant
    // variable), not the loaded value: the imported module's parameter is a UniformConstant
    // pointer, and the texture-sample path keeps using its own loaded id.
    const auto variable = EnsureSamplerVariable(program, irValue, error);
    if (variable == 0) {
      return false;
    }
    samplerPointerArgs.insert(variable);
    CacheValueId(program, value, variable);
    *resultId = variable;
    return true;
  }
  if (irValue.definingExpr == INVALID_EXPR_ID || irValue.definingExpr >= program.exprs.size()) {
    return Fail(error, "the value has no defining expression (kind=" +
                           std::to_string(static_cast<int>(irValue.kind)) + ", name='" +
                           irValue.debugName + "')");
  }
  const auto id = EmitExpr(program, program.exprs[irValue.definingExpr], irValue.id, error);
  if (id == 0) {
    return false;
  }
  CacheValueId(program, value, id);
  *resultId = id;
  return true;
}

void SPIRVShaderBuilder::CacheValueId(const ProgramIR& program, ValueID value, uint32_t id) {
  valueIds.emplace(value, id);
  if (value >= program.values.size()) {
    return;
  }
  // The innermost open block, a branch or a loop, owns the definition: its close drops the id so a
  // later read re-emits where every path defines it.
  std::vector<ValueID>* owner = nullptr;
  if (!branchStack.empty()) {
    owner = &branchStack.back().emittedValues;
  } else if (!loopStack.empty()) {
    owner = &loopStack.back().emittedValues;
  }
  if (owner == nullptr) {
    return;
  }
  const auto kind = program.values[value].kind;
  const bool bodyBound = kind == IRValueKind::Expr || kind == IRValueKind::Uniform ||
                         kind == IRValueKind::Attribute || kind == IRValueKind::Varying;
  if (bodyBound) {
    owner->push_back(value);
  }
}

bool SPIRVShaderBuilder::StoreOutput(const ProgramIR& program, ValueID value, std::string* error) {
  return StoreOutput(program, INVALID_VALUE_ID, value, error);
}

bool SPIRVShaderBuilder::StoreOutput(const ProgramIR& program, ValueID dst, ValueID value,
                                     std::string* error) {
  if (!begun) {
    return Fail(error, "the SPIR-V shader builder has not begun");
  }
  const auto source = EmitValueAsValue(program, value, error);
  if (source == 0) {
    return false;
  }
  uint32_t target = outputPointerId;
  if (stage == ShaderStage::Fragment && dst != INVALID_VALUE_ID && dst < program.values.size() &&
      program.values[dst].role != IRStageRole::FragmentOutput) {
    if (!EmitValue(program, dst, &target, error)) {
      return false;
    }
  }
  writer.Sink(&writer.func);
  writer.Inst(spirv::OP_STORE, {target, source});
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

uint32_t SPIRVShaderBuilder::EmitFunctionCall(ValueID result, SLType returnType,
                                              const std::vector<uint32_t>& args,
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
  valueIds[result] = resultId;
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
