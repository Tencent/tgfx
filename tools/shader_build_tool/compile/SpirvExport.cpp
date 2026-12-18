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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions and
//  limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "compile/SpirvExport.h"
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "compile/GlslTypeTable.h"
#include "compile/SpirvInstructions.h"
#include "gpu/spirv/SPIRVOperandLayout.h"

namespace tgfx {

namespace {

// The opcodes the reflection and the shape check read.
constexpr uint16_t OP_ENTRY_POINT = 15;
constexpr uint16_t OP_EXECUTION_MODE = 16;
constexpr uint16_t OP_DECORATE = 71;
constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_TYPE_INT = 21;
constexpr uint16_t OP_TYPE_FLOAT = 22;
constexpr uint16_t OP_TYPE_VECTOR = 23;
constexpr uint16_t OP_TYPE_MATRIX = 24;
constexpr uint16_t OP_TYPE_IMAGE = 25;
constexpr uint16_t OP_TYPE_SAMPLED_IMAGE = 27;
constexpr uint16_t OP_TYPE_ARRAY = 28;
constexpr uint16_t OP_TYPE_POINTER = 32;
constexpr uint16_t OP_TYPE_FUNCTION = 33;
constexpr uint16_t DECORATION_LINKAGE_ATTRIBUTES = 41;

// The NUL-terminated literal string in one instruction's operand range. A string that runs past the
// instruction or carries no terminator is malformed SPIR-V, not a name to recover from later words.
bool LiteralStringAt(const std::vector<uint32_t>& words, size_t begin, size_t end,
                     std::string* text) {
  text->clear();
  if (begin >= end || end > words.size()) {
    return false;
  }
  for (size_t index = begin; index < end; ++index) {
    for (int shift = 0; shift < 4; ++shift) {
      const char c = static_cast<char>((words[index] >> (shift * 8)) & 0xFFu);
      if (c == '\0') {
        return true;
      }
      text->push_back(c);
    }
  }
  return false;
}

// The minimum instruction word count each reflected type opcode carries, including its first
// instruction word. Every operand access below is guarded by this table.
size_t MinimumTypeWordCount(uint16_t opcode) {
  switch (opcode) {
    case OP_TYPE_INT:
      return 4;
    case OP_TYPE_FLOAT:
      return 3;
    case OP_TYPE_VECTOR:
    case OP_TYPE_MATRIX:
    case OP_TYPE_ARRAY:
    case OP_TYPE_POINTER:
      return 4;
    case OP_TYPE_IMAGE:
      return 9;
    case OP_TYPE_SAMPLED_IMAGE:
    case OP_TYPE_FUNCTION:
      return 3;
    default:
      return 0;
  }
}

}  // namespace

bool CheckLinkableModule(const std::vector<uint32_t>& words, std::string* error) {
  if (words.size() <= 5 || words[0] != SPIRV_MAGIC_NUMBER) {
    *error = "the module is too small to hold instructions";
    return false;
  }
  size_t functions = 0;
  size_t offset = 5;
  while (offset < words.size()) {
    const auto wordCount = words[offset] >> 16;
    const auto opcode = words[offset] & 0xFFFFu;
    if (wordCount == 0 || offset + wordCount > words.size()) {
      *error = "the module's instructions do not parse";
      return false;
    }
    if (!spirv::IsSupportedOpcode(opcode)) {
      *error = "the module uses opcode " + std::to_string(opcode) +
               ", which the runtime linker does not accept";
      return false;
    }
    if (opcode == OP_FUNCTION) {
      ++functions;
    } else if (opcode == OP_ENTRY_POINT || opcode == OP_EXECUTION_MODE) {
      *error = "the module carries an entry point, which a library module must not";
      return false;
    }
    offset += wordCount;
  }
  if (functions != 1) {
    *error = "the module carries " + std::to_string(functions) + " functions, expected one";
    return false;
  }
  return true;
}

std::vector<OperatorABIType> ReflectFunctionSignature(const std::vector<uint32_t>& words,
                                                      const char* functionName,
                                                      std::string* error) {
  if (error == nullptr) {
    return {};
  }
  const auto instructions = ParseSpirvInstructions(words);
  if (instructions.empty()) {
    *error = "the module's instructions do not parse";
    return {};
  }
  struct TypeInfo {
    uint16_t opcode = 0;
    std::vector<uint32_t> operands;
  };
  std::unordered_map<uint32_t, TypeInfo> types;
  uint32_t targetId = 0;
  for (const auto& instruction : instructions) {
    const uint16_t opcode = instruction.opcode;
    if (opcode == OP_TYPE_INT || opcode == OP_TYPE_FLOAT || opcode == OP_TYPE_VECTOR ||
        opcode == OP_TYPE_MATRIX || opcode == OP_TYPE_IMAGE || opcode == OP_TYPE_SAMPLED_IMAGE ||
        opcode == OP_TYPE_ARRAY || opcode == OP_TYPE_POINTER || opcode == OP_TYPE_FUNCTION) {
      if (instruction.wordCount < MinimumTypeWordCount(opcode)) {
        *error = "a type instruction is truncated and declares too few operands";
        return {};
      }
      TypeInfo info = {};
      info.opcode = opcode;
      for (uint32_t word = 1; word < instruction.wordCount; ++word) {
        info.operands.push_back(words[instruction.offset + word]);
      }
      types[info.operands[0]] = std::move(info);
    } else if (opcode == OP_DECORATE && instruction.wordCount >= 4 &&
               words[instruction.offset + 2] == DECORATION_LINKAGE_ATTRIBUTES) {
      std::string decoration = {};
      if (!LiteralStringAt(words, instruction.offset + 3,
                           instruction.offset + instruction.wordCount, &decoration)) {
        *error = "a linkage decoration carries no NUL-terminated name inside its instruction";
        return {};
      }
      if (decoration == functionName) {
        targetId = words[instruction.offset + 1];
      }
    }
  }
  if (targetId == 0) {
    *error = "the module does not export the function";
    return {};
  }
  uint32_t functionTypeId = 0;
  for (const auto& instruction : instructions) {
    if (instruction.opcode == OP_FUNCTION && instruction.wordCount >= 5 &&
        words[instruction.offset + 2] == targetId) {
      functionTypeId = words[instruction.offset + 4];
    }
  }
  const auto functionType = types.find(functionTypeId);
  if (functionType == types.end() || functionType->second.opcode != OP_TYPE_FUNCTION) {
    *error = "the exported function's type is missing";
    return {};
  }
  std::vector<OperatorABIType> reflected = {};
  // operands[0] is the type's own id, [1] the return type, the rest the parameters (pointers).
  for (size_t index = 2; index < functionType->second.operands.size(); ++index) {
    uint32_t typeId = functionType->second.operands[index];
    const auto pointer = types.find(typeId);
    if (pointer != types.end() && pointer->second.opcode == OP_TYPE_POINTER) {
      typeId = pointer->second.operands[2];
    }
    const auto type = types.find(typeId);
    if (type == types.end()) {
      *error = "a parameter type is not declared";
      return {};
    }
    switch (type->second.opcode) {
      case OP_TYPE_FLOAT:
        reflected.push_back(OperatorABIType::Float);
        break;
      case OP_TYPE_INT:
        // OpTypeInt carries its signedness; an unsigned parameter has no SLType to lower to, so it
        // is rejected here rather than silently read as a signed int.
        if (type->second.operands.size() > 2 && type->second.operands[2] == 0) {
          *error = "an unsigned integer parameter is not supported";
          return {};
        }
        reflected.push_back(OperatorABIType::Int);
        break;
      case OP_TYPE_VECTOR: {
        const uint32_t component = type->second.operands[1];
        const uint32_t count = type->second.operands[2];
        const auto componentType = types.find(component);
        const bool isFloat =
            componentType != types.end() && componentType->second.opcode == OP_TYPE_FLOAT;
        if (!isFloat) {
          if (count == 2) {
            reflected.push_back(OperatorABIType::IVec2);
          } else if (count == 3) {
            reflected.push_back(OperatorABIType::IVec3);
          } else if (count == 4) {
            reflected.push_back(OperatorABIType::IVec4);
          } else {
            *error = "an unsupported integer vector parameter";
            return {};
          }
          break;
        }
        if (count == 2) {
          reflected.push_back(OperatorABIType::Vec2);
        } else if (count == 3) {
          reflected.push_back(OperatorABIType::Vec3);
        } else if (count == 4) {
          reflected.push_back(OperatorABIType::Vec4);
        } else {
          *error = "an unsupported vector parameter";
          return {};
        }
        break;
      }
      case OP_TYPE_ARRAY: {
        // An array of float vec4s is the table's Vec4Array8 (the only array parameter form).
        const uint32_t elementTypeId = type->second.operands[1];
        const auto elementType = types.find(elementTypeId);
        if (elementType != types.end() && elementType->second.opcode == OP_TYPE_VECTOR) {
          const uint32_t component = elementType->second.operands[1];
          const uint32_t componentCount = elementType->second.operands[2];
          const auto componentType = types.find(component);
          const bool isFloat =
              componentType != types.end() && componentType->second.opcode == OP_TYPE_FLOAT;
          if (isFloat && componentCount == 4) {
            reflected.push_back(OperatorABIType::Vec4Array8);
            break;
          }
        }
        *error = "an unsupported array parameter";
        return {};
      }
      case OP_TYPE_MATRIX: {
        const uint32_t column = type->second.operands[1];
        const uint32_t count = type->second.operands[2];
        if (count == 2) {
          reflected.push_back(OperatorABIType::Mat2);
        } else if (count == 3) {
          reflected.push_back(OperatorABIType::Mat3);
        } else if (count == 4) {
          reflected.push_back(OperatorABIType::Mat4);
        } else {
          *error = "an unsupported matrix parameter";
          return {};
        }
        (void)column;
        break;
      }
      case OP_TYPE_SAMPLED_IMAGE:
      case OP_TYPE_IMAGE:
        reflected.push_back(OperatorABIType::SampledImage);
        break;
      default:
        *error = "an unsupported parameter type";
        return {};
    }
  }
  return reflected;
}

namespace {

const char* AbiTypeName(OperatorABIType type) {
  switch (type) {
    case OperatorABIType::Float:
      return "float";
    case OperatorABIType::Int:
      return "int";
    case OperatorABIType::Vec2:
      return "vec2";
    case OperatorABIType::Vec3:
      return "vec3";
    case OperatorABIType::Vec4:
      return "vec4";
    case OperatorABIType::Mat2:
      return "mat2";
    case OperatorABIType::Mat3:
      return "mat3";
    case OperatorABIType::Mat4:
      return "mat4";
    case OperatorABIType::IVec2:
      return "ivec2";
    case OperatorABIType::IVec3:
      return "ivec3";
    case OperatorABIType::IVec4:
      return "ivec4";
    case OperatorABIType::Vec4Array8:
      return "vec4[8]";
    case OperatorABIType::SampledImage:
      return "sampler";
    case OperatorABIType::Unknown:
      return "unknown";
  }
  return "unknown";
}

}  // namespace

OperatorABIType AbiOf(SLType type) {
  return AbiTypeOf(type);
}

OperatorABIType AbiOf(const OperatorModuleParam& param) {
  if (!param.isArray) {
    return AbiOf(param.type);
  }
  // The SPIR-V section skips array parameters today; the spelling stays here so the comparison
  // cannot silently accept an array as its element type once they come back.
  if (param.type == SLType::Float4 && param.arrayCount == 8) {
    return OperatorABIType::Vec4Array8;
  }
  return OperatorABIType::Unknown;
}

bool MatchesDeclaredAbi(const std::vector<OperatorModuleParam>& declared,
                        const std::vector<OperatorABIType>& reflected) {
  if (declared.size() != reflected.size()) {
    return false;
  }
  for (size_t index = 0; index < declared.size(); ++index) {
    if (AbiOf(declared[index]) != reflected[index]) {
      return false;
    }
  }
  return true;
}

std::string DescribeAbi(const std::vector<OperatorABIType>& types) {
  std::string text = {};
  for (const auto& type : types) {
    if (!text.empty()) {
      text += ", ";
    }
    text += AbiTypeName(type);
  }
  return text;
}

std::string DescribeAbi(const std::vector<OperatorModuleParam>& params) {
  std::vector<OperatorABIType> types = {};
  types.reserve(params.size());
  for (const auto& param : params) {
    types.push_back(AbiOf(param));
  }
  return DescribeAbi(types);
}

}  // namespace tgfx
