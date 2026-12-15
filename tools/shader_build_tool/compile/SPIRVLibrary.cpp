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

#include "compile/SPIRVLibrary.h"
#include <cstring>
#include <set>
#include <unordered_map>
#include <vector>
#include "compile/GlslTypeTable.h"
#include "compile/StageCompiler.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/spirv/SPIRVOperandLayout.h"
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include "spirv-tools/optimizer.hpp"
#endif

namespace tgfx {

std::string BuildOperatorWrapperSource(const char* symbol, SLType returnType,
                                       const std::vector<OperatorModuleParam>& params,
                                       const std::vector<std::string>& includeSources) {
  std::string text = "#version 450\n";
  bool needsLeafSampler = false;
  bool needsRectSampler = false;
  for (const auto& param : params) {
    if (param.type == SLType::Texture2DSampler) {
      needsLeafSampler = true;
    } else if (param.type == SLType::Texture2DRectSampler) {
      needsRectSampler = true;
    }
  }
  if (needsLeafSampler) {
    text += "layout(set = " + std::to_string(TEXTURE_DESCRIPTOR_SET) +
            ", binding = " + std::to_string(DUMMY_LEAF_SAMPLER_BINDING) + ") uniform sampler2D " +
            DUMMY_LEAF_SAMPLER_NAME + ";\n";
  }
  if (needsRectSampler) {
    text += "layout(set = " + std::to_string(TEXTURE_DESCRIPTOR_SET) +
            ", binding = " + std::to_string(DUMMY_RECT_SAMPLER_BINDING) +
            ") uniform sampler2DRect " + DUMMY_RECT_SAMPLER_NAME + ";\n";
  }
  for (const auto& include : includeSources) {
    text += include;
  }
  text += "\nlayout(location = 0) out vec4 dummyOut;\nvoid main() {\n  dummyOut = ";
  std::string widenPrefix = {};
  std::string widenSuffix = {};
  switch (returnType) {
    case SLType::Float:
      widenPrefix = "vec4(";
      widenSuffix = ")";
      break;
    case SLType::Float2:
      widenPrefix = "vec4(";
      widenSuffix = ", 0.0, 0.0)";
      break;
    case SLType::Float3:
      widenPrefix = "vec4(";
      widenSuffix = ", 0.0)";
      break;
    default:
      break;
  }
  text += widenPrefix;
  text += symbol == nullptr ? "" : symbol;
  text += "(";
  for (size_t argument = 0; argument < params.size(); ++argument) {
    if (argument > 0) {
      text += ", ";
    }
    const auto& param = params[argument];
    if (param.isArray) {
      text += "vec4[" + std::to_string(param.arrayCount) + "](";
      for (uint32_t element = 0; element < param.arrayCount; ++element) {
        if (element > 0) {
          text += ", ";
        }
        text += "vec4(1.0)";
      }
      text += ")";
      continue;
    }
    switch (param.type) {
      case SLType::Float:
        text += "0.0";
        break;
      case SLType::Int:
        text += "0";
        break;
      case SLType::Float2:
        text += "vec2(1.0)";
        break;
      case SLType::Float3:
        text += "vec3(1.0)";
        break;
      case SLType::Float4:
        text += "vec4(1.0)";
        break;
      case SLType::Float3x3:
        text += "mat3(1.0)";
        break;
      case SLType::Float4x4:
        text += "mat4(1.0)";
        break;
      case SLType::Int4:
        text += "ivec4(0)";
        break;
      case SLType::Texture2DSampler:
        text += DUMMY_LEAF_SAMPLER_NAME;
        break;
      case SLType::Texture2DRectSampler:
        text += DUMMY_RECT_SAMPLER_NAME;
        break;
      default:
        break;
    }
  }
  text += ")";
  text += widenSuffix;
  text += ";\n}\n";
  return text;
}
namespace {

// The opcodes the surgery touches.
constexpr uint16_t OP_TYPE_VOID = 19;
constexpr uint16_t OP_ENTRY_POINT = 15;
constexpr uint16_t OP_EXECUTION_MODE = 16;
constexpr uint16_t OP_NAME = 5;
constexpr uint16_t OP_MEMBER_NAME = 6;
constexpr uint16_t OP_DECORATE = 71;
constexpr uint16_t OP_CAPABILITY = 17;
constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_VARIABLE = 59;
constexpr uint16_t OP_TYPE_INT = 21;
constexpr uint16_t OP_TYPE_FLOAT = 22;
constexpr uint16_t OP_TYPE_VECTOR = 23;
constexpr uint16_t OP_TYPE_MATRIX = 24;
constexpr uint16_t OP_TYPE_IMAGE = 25;
constexpr uint16_t OP_TYPE_SAMPLED_IMAGE = 27;
constexpr uint16_t OP_TYPE_ARRAY = 28;
constexpr uint16_t OP_TYPE_POINTER = 32;
constexpr uint16_t OP_TYPE_FUNCTION = 33;
constexpr uint16_t OP_FUNCTION_CALL = 57;
constexpr uint16_t OP_FUNCTION_END = 56;
constexpr uint16_t CAPABILITY_LINKAGE = 5;
constexpr uint16_t DECORATION_BINDING = 33;
constexpr uint16_t DECORATION_DESCRIPTOR_SET = 34;
constexpr uint16_t DECORATION_LINKAGE_ATTRIBUTES = 41;
constexpr uint16_t LINKAGE_TYPE_EXPORT = 0;

struct Instruction {
  uint16_t opcode = 0;
  size_t offset = 0;
  size_t wordCount = 0;
};

constexpr uint32_t SPIRV_MAGIC_NUMBER = 0x07230203u;

// Walks the module's instructions, skipping the five-word header. An unparseable word count ends
// the walk with an empty result, which the caller treats as a failure. The header is checked
// first: the surgery indexes words[4] as the schema word and treats everything after it as
// instructions, so a non-SPIR-V byte blob must not be walked at all.
std::vector<Instruction> Parse(const std::vector<uint32_t>& words) {
  std::vector<Instruction> instructions = {};
  if (words.size() < 5 || words[0] != SPIRV_MAGIC_NUMBER || words[4] != 0) {
    return instructions;
  }
  size_t offset = 5;
  while (offset < words.size()) {
    Instruction instruction = {};
    instruction.opcode = static_cast<uint16_t>(words[offset] & 0xFFFFu);
    instruction.wordCount = words[offset] >> 16;
    instruction.offset = offset;
    if (instruction.wordCount == 0 || offset + instruction.wordCount > words.size()) {
      return {};
    }
    instructions.push_back(instruction);
    offset += instruction.wordCount;
  }
  return instructions;
}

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

std::vector<uint32_t> EncodeStringWords(const std::string& text) {
  std::string padded = text;
  padded.push_back('\0');
  while (padded.size() % 4 != 0) {
    padded.push_back('\0');
  }
  std::vector<uint32_t> words(padded.size() / 4, 0);
  std::memcpy(words.data(), padded.data(), padded.size());
  return words;
}

// Copies one instruction's words into the output; the offsets are size_t and the iterators'
// difference type is signed, so the arithmetic goes through one explicit cast.
void AppendWords(std::vector<uint32_t>* out, const std::vector<uint32_t>& words, size_t offset,
                 size_t count) {
  out->insert(out->end(), words.begin() + static_cast<std::ptrdiff_t>(offset),
              words.begin() + static_cast<std::ptrdiff_t>(offset + count));
}

}  // namespace

std::vector<uint32_t> ExportSPIRVFunctionForLinking(const std::vector<uint32_t>& words,
                                                    const char* functionName, std::string* error) {
  if (error == nullptr || words.size() <= 5) {
    if (error != nullptr) {
      *error = "the module is too small to patch";
    }
    return {};
  }
  const auto instructions = Parse(words);
  if (instructions.empty()) {
    *error = "the module's instructions do not parse";
    return {};
  }
  // The entry point names the function to remove; the export target is the one function the entry
  // calls (the wrapper's dummy call reaches the operator and nothing else — the operator's own
  // helpers are called from inside the operator, not from the entry).
  uint32_t entryId = 0;
  for (const auto& instruction : instructions) {
    if (instruction.opcode == OP_ENTRY_POINT && instruction.wordCount >= 3) {
      entryId = words[instruction.offset + 2];
      break;
    }
  }
  if (entryId == 0) {
    *error = "the module declares no entry point";
    return {};
  }
  size_t entryFunctionOffset = 0;
  size_t entryFunctionEnd = 0;
  std::set<uint32_t> callees = {};
  for (const auto& instruction : instructions) {
    if (instruction.opcode != OP_FUNCTION || instruction.wordCount < 3 ||
        words[instruction.offset + 2] != entryId) {
      continue;
    }
    entryFunctionOffset = instruction.offset;
    for (const auto& rest : instructions) {
      if (rest.offset < entryFunctionOffset) {
        continue;
      }
      if (rest.opcode == OP_FUNCTION_CALL && rest.wordCount >= 4) {
        // OpFunctionCall: result type, result id, then the callee.
        callees.insert(words[rest.offset + 3]);
      }
      if (rest.opcode == OP_FUNCTION_END) {
        entryFunctionEnd = rest.offset + rest.wordCount;
        break;
      }
    }
    break;
  }
  if (entryFunctionEnd == 0) {
    *error = "the entry point's function body was not found";
    return {};
  }
  callees.erase(entryId);
  if (callees.size() != 1) {
    *error = "the wrapper's entry must call exactly one function to export";
    return {};
  }
  const uint32_t exportId = *callees.begin();

  std::vector<uint32_t> out = {};
  out.reserve(words.size() + 16);
  bool linkageCapabilityAdded = false;
  bool exportDecorationAdded = false;
  for (const auto& instruction : instructions) {
    const bool insideEntry =
        instruction.offset >= entryFunctionOffset && instruction.offset < entryFunctionEnd;
    // The entry point, its execution mode and its body leave; every OpName goes with them — the
    // names are debug-only, and the ones the body defined would dangle (linkage matches on the
    // LinkageAttributes string, never on a name).
    if (insideEntry || instruction.opcode == OP_ENTRY_POINT ||
        instruction.opcode == OP_EXECUTION_MODE || instruction.opcode == OP_NAME ||
        instruction.opcode == OP_MEMBER_NAME) {
      continue;
    }
    if (instruction.opcode == OP_CAPABILITY) {
      AppendWords(&out, words, instruction.offset, instruction.wordCount);
      if (!linkageCapabilityAdded) {
        linkageCapabilityAdded = true;
        // OpCapability carries the capability as its one operand: two words.
        const uint32_t linkage[] = {(2u << 16) | OP_CAPABILITY, CAPABILITY_LINKAGE};
        out.insert(out.end(), linkage, linkage + 2);
      }
      continue;
    }
    if (!exportDecorationAdded &&
        (instruction.opcode == OP_DECORATE || instruction.opcode == OP_TYPE_VOID)) {
      // The annotation section's start (or the type section, when nothing is decorated): the
      // export decoration joins its own kind there.
      exportDecorationAdded = true;
      const std::vector<uint32_t> nameWords = EncodeStringWords(functionName);
      out.push_back(static_cast<uint32_t>((3 + nameWords.size() + 1) << 16 | OP_DECORATE));
      out.push_back(exportId);
      out.push_back(DECORATION_LINKAGE_ATTRIBUTES);
      out.insert(out.end(), nameWords.begin(), nameWords.end());
      out.push_back(LINKAGE_TYPE_EXPORT);
    }
    AppendWords(&out, words, instruction.offset, instruction.wordCount);
  }
  if (!exportDecorationAdded) {
    *error = "the module has no annotation or type section to hold the export decoration";
    return {};
  }
  // The header's five words carry the id bound, which the surgery does not change: no id is
  // created, and the removed ids simply fall out of use.
  out.insert(out.begin(), words.begin(), words.begin() + 5);
  // The result must still frame as instructions; a mis-sliced word count would otherwise leave a
  // module the runtime linker could only reject with a message that points nowhere.
  if (Parse(out).empty()) {
    *error = "the patched module no longer parses as SPIR-V instructions";
    return {};
  }
  return out;
}

namespace {

// The dummy entry's sampler exists only so the wrapper compiles; the entry is dropped with the
// export patch and the variable must go with it (a sampler at a fixed binding in every module would
// collide after linking). The decoration identifies it rather than the debug name: a compile that
// strips debug info keeps the binding but loses every OpName, and a leftover sampler then surfaces
// as a link failure instead of a build error.
std::vector<uint32_t> DropDummySamplers(const std::vector<uint32_t>& words, bool expectsDummy,
                                        std::string* error) {
  const auto instructions = Parse(words);
  if (instructions.empty()) {
    *error = "the module's instructions do not parse";
    return {};
  }
  std::unordered_map<uint32_t, uint32_t> bindings = {};
  std::unordered_map<uint32_t, uint32_t> sets = {};
  for (const auto& instruction : instructions) {
    if (instruction.opcode != OP_DECORATE || instruction.wordCount < 4) {
      continue;
    }
    const uint32_t targetId = words[instruction.offset + 1];
    const uint32_t decoration = words[instruction.offset + 2];
    const uint32_t value = words[instruction.offset + 3];
    if (decoration == DECORATION_BINDING) {
      bindings[targetId] = value;
    } else if (decoration == DECORATION_DESCRIPTOR_SET) {
      sets[targetId] = value;
    }
  }
  std::set<uint32_t> drop = {};
  for (const auto& pair : bindings) {
    const bool isDummyBinding = pair.second == static_cast<uint32_t>(DUMMY_RECT_SAMPLER_BINDING) ||
                                pair.second == static_cast<uint32_t>(DUMMY_LEAF_SAMPLER_BINDING);
    const auto set = sets.find(pair.first);
    if (isDummyBinding && set != sets.end() &&
        set->second == static_cast<uint32_t>(TEXTURE_DESCRIPTOR_SET)) {
      drop.insert(pair.first);
    }
  }
  if (drop.empty()) {
    if (expectsDummy) {
      *error = "the wrapper's dummy sampler is missing from the module";
      return {};
    }
    return words;
  }
  std::vector<uint32_t> out = {};
  out.reserve(words.size());
  out.insert(out.end(), words.begin(), words.begin() + 5);
  for (const auto& instruction : instructions) {
    const uint32_t firstOperand = instruction.wordCount >= 2 ? words[instruction.offset + 1] : 0;
    if (instruction.opcode == OP_VARIABLE) {
      const uint32_t resultId = instruction.wordCount >= 3 ? words[instruction.offset + 2] : 0;
      if (drop.count(resultId) != 0) {
        continue;
      }
    }
    if ((instruction.opcode == OP_DECORATE || instruction.opcode == OP_NAME) &&
        drop.count(firstOperand) != 0) {
      continue;
    }
    AppendWords(&out, words, instruction.offset, instruction.wordCount);
  }
  return out;
}

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
/// Optimizes one exported library module. The dummy entry point is already gone, so the inliner
/// has nothing to inline into and the exported function survives the dead-function pass; the
/// caller reflects its signature afterwards, which fails the build if that ever stops holding.
std::vector<uint32_t> OptimizeLibraryModule(const std::vector<uint32_t>& words,
                                            std::string* error) {
  // An exported library module carries OpCapability Linkage, which a Vulkan target environment
  // refuses. The runtime validates the linked result against Vulkan 1.0 instead, so the library
  // module is optimized and validated as universal SPIR-V here.
  spvtools::Optimizer optimizer(SPV_ENV_UNIVERSAL_1_0);
  std::string diagnostic = {};
  optimizer.SetMessageConsumer(
      [&diagnostic](spv_message_level_t, const char*, const spv_position_t&, const char* message) {
        if (message != nullptr) {
          diagnostic = message;
        }
      });
  optimizer.RegisterPerformancePasses();
  std::vector<uint32_t> optimized = {};
  if (!optimizer.Run(words.data(), words.size(), &optimized) || optimized.empty()) {
    *error = diagnostic.empty() ? "the exported module failed to optimize" : diagnostic;
    return {};
  }
  return optimized;
}
#endif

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

std::vector<uint32_t> CompileSPIRVLibraryModule(StageCompiler* compiler,
                                                const std::string& wrapperSource,
                                                const char* functionName, const char* shaderName,
                                                std::string* error) {
  if (error == nullptr || compiler == nullptr) {
    return {};
  }
  // The wrapper compiles through the stage compiler's single entry like every other module, so
  // the compile is cached with the rest of the run.
  const auto& stage =
      compiler->compileSpirv(wrapperSource, ShaderStageType::Fragment, shaderName, 0);
  if (!stage.success) {
    *error = stage.error;
    return {};
  }
  const auto& compiled = stage.spirv;
  // The wrapper declares a dummy sampler only when an operator parameter takes one. The source is
  // the tool's own text, so its names are the reliable signal of what the module should carry.
  const bool expectsDummy = wrapperSource.find(DUMMY_LEAF_SAMPLER_NAME) != std::string::npos ||
                            wrapperSource.find(DUMMY_RECT_SAMPLER_NAME) != std::string::npos;
  std::string dummyError;
  auto withoutDummy = DropDummySamplers(compiled, expectsDummy, &dummyError);
  if (withoutDummy.empty()) {
    *error = dummyError;
    return {};
  }
  std::string patchError;
  auto module = ExportSPIRVFunctionForLinking(withoutDummy, functionName, &patchError);
  if (module.empty()) {
    *error = patchError;
    return {};
  }
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
  std::string optimizeError;
  module = OptimizeLibraryModule(module, &optimizeError);
  if (module.empty()) {
    *error = optimizeError;
    return {};
  }
#endif
  std::string checkError;
  if (!CheckLinkableModule(module, &checkError)) {
    *error = checkError;
    return {};
  }
  return module;
}

std::vector<OperatorABIType> ReflectFunctionSignature(const std::vector<uint32_t>& words,
                                                      const char* functionName,
                                                      std::string* error) {
  if (error == nullptr) {
    return {};
  }
  const auto instructions = Parse(words);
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
