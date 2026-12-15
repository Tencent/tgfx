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

#include "compile/SpirvCanonicalizer.h"
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <spirv-tools/optimizer.hpp>
#endif
#include "gpu/spirv/SPIRVOperandLayout.h"

namespace tgfx {
namespace {

constexpr uint32_t SPIRV_MAGIC_NUMBER = 0x07230203u;
constexpr uint16_t OP_TYPE_POINTER = 32;
constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_FUNCTION_PARAMETER = 55;
constexpr uint16_t OP_FUNCTION_END = 56;
constexpr uint16_t OP_VARIABLE = 59;
constexpr uint16_t OP_LOAD = 61;
constexpr uint16_t OP_STORE = 62;
constexpr uint16_t OP_ACCESS_CHAIN = 65;
constexpr uint16_t OP_IN_BOUNDS_ACCESS_CHAIN = 66;
constexpr uint16_t OP_COPY_OBJECT = 83;
constexpr uint16_t OP_LABEL = 248;
constexpr uint32_t STORAGE_CLASS_FUNCTION = 7;

struct Instruction {
  uint16_t opcode = 0;
  size_t offset = 0;
  size_t wordCount = 0;
};

// Walks the module's instructions, skipping the five-word header. An unparseable word count ends
// the walk with an empty result, which the caller treats as a failure.
std::vector<Instruction> ParseInstructions(const std::vector<uint32_t>& words) {
  std::vector<Instruction> instructions = {};
  if (words.size() < 5 || words[0] != SPIRV_MAGIC_NUMBER) {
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

// Appends one instruction's words to the rebuilt module.
void AppendInstruction(const std::vector<uint32_t>& words, const Instruction& instruction,
                       std::vector<uint32_t>* output) {
  const uint32_t* first = words.data() + instruction.offset;
  const uint32_t* last = first + instruction.wordCount;
  output->insert(output->end(), first, last);
}

bool HasZeroByte(uint32_t word) {
  return (word & 0x000000FFu) == 0 || (word & 0x0000FF00u) == 0 || (word & 0x00FF0000u) == 0 ||
         (word & 0xFF000000u) == 0;
}

// Replaces every id operand that names a rewritten parameter. The grammar's operand layout decides
// which operand positions hold ids: a literal is never touched even when it happens to equal a
// parameter's id.
bool ReplaceParameterIds(std::vector<uint32_t>* words, const Instruction& instruction,
                         const std::map<uint32_t, uint32_t>& replacements, std::string* error) {
  const auto* layout = spirv::FindOperandLayout(instruction.opcode);
  if (layout == nullptr) {
    *error = "the grammar defines no layout for opcode " + std::to_string(instruction.opcode);
    return false;
  }
  uint32_t* operands = words->data() + instruction.offset + 1;
  const uint32_t count = static_cast<uint32_t>(instruction.wordCount - 1);
  uint32_t position = 0;
  size_t consumed = 0;
  size_t total = layout->count;
  const uint8_t* bytes = layout->operands;
  while (consumed < total) {
    const auto byte = bytes[consumed];
    const auto kind = spirv::KindOf(byte);
    const auto quantifier = spirv::QuantifierOf(byte);
    ++consumed;
    if (quantifier == spirv::OperandQuantifier::Optional && position >= count) {
      continue;
    }
    if (kind == spirv::OperandKind::String) {
      while (position < count) {
        const auto word = operands[position++];
        if (HasZeroByte(word)) {
          break;
        }
      }
      continue;
    }
    if (kind == spirv::OperandKind::Enumerant) {
      *error = "opcode " + std::to_string(instruction.opcode) +
               " carries an enumerant inside a function";
      return false;
    }
    const bool repeated = quantifier == spirv::OperandQuantifier::Repeat;
    const bool paired = kind == spirv::OperandKind::PairRefRef ||
                        kind == spirv::OperandKind::PairLitRef ||
                        kind == spirv::OperandKind::PairRefLit;
    do {
      if (position >= count) {
        if (repeated) {
          break;
        }
        *error = "the operands of opcode " + std::to_string(instruction.opcode) +
                 " are shorter than its layout";
        return false;
      }
      const uint32_t wordsInPair = paired ? 2u : 1u;
      for (uint32_t index = 0; index < wordsInPair; ++index) {
        if (position >= count) {
          *error =
              "the operands of opcode " + std::to_string(instruction.opcode) + " end inside a pair";
          return false;
        }
        const uint32_t word = operands[position];
        if (kind == spirv::OperandKind::EnumMask && word != 0) {
          *error = "opcode " + std::to_string(instruction.opcode) +
                   " carries a bit mask this canonicalizer does not read";
          return false;
        }
        bool isId = kind == spirv::OperandKind::Result || kind == spirv::OperandKind::ResultType ||
                    kind == spirv::OperandKind::Ref;
        if (paired) {
          isId = index == 0 ? kind != spirv::OperandKind::PairLitRef
                            : kind != spirv::OperandKind::PairRefLit;
        }
        if (isId) {
          const auto found = replacements.find(word);
          if (found != replacements.end()) {
            operands[position] = found->second;
          }
        }
        ++position;
      }
    } while (repeated && position < count);
  }
  return true;
}

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
// The pass set every translated catalog module is cleaned up with. Inlining and dead-function
// elimination stay out: the dummy entry calls the operators, and each function has to survive as
// the bundle's unit.
bool OptimizeCatalogModule(std::vector<uint32_t>* spirv, std::string* error) {
  spvtools::Optimizer optimizer(SPV_ENV_UNIVERSAL_1_0);
  std::string diagnostic = {};
  optimizer.SetMessageConsumer(
      [&diagnostic](spv_message_level_t, const char*, const spv_position_t&, const char* message) {
        if (message != nullptr) {
          diagnostic = message;
        }
      });
  optimizer.RegisterPass(spvtools::CreateDeadBranchElimPass())
      .RegisterPass(spvtools::CreateMergeReturnPass())
      .RegisterPass(spvtools::CreateAggressiveDCEPass())
      .RegisterPass(spvtools::CreatePrivateToLocalPass())
      .RegisterPass(spvtools::CreateLocalSingleBlockLoadStoreElimPass())
      .RegisterPass(spvtools::CreateLocalSingleStoreElimPass())
      .RegisterPass(spvtools::CreateScalarReplacementPass())
      .RegisterPass(spvtools::CreateLocalAccessChainConvertPass())
      .RegisterPass(spvtools::CreateLocalMultiStoreElimPass())
      .RegisterPass(spvtools::CreateCCPPass())
      .RegisterPass(spvtools::CreateRedundancyEliminationPass())
      .RegisterPass(spvtools::CreateSimplificationPass())
      .RegisterPass(spvtools::CreateBlockMergePass())
      .RegisterPass(spvtools::CreateAggressiveDCEPass());
  std::vector<uint32_t> optimized = {};
  if (!optimizer.Run(spirv->data(), spirv->size(), &optimized) || optimized.empty()) {
    *error = diagnostic.empty() ? "the module failed to optimize before translation" : diagnostic;
    return false;
  }
  *spirv = std::move(optimized);
  return true;
}
#endif

// Copies every parameter a function writes into a function-local variable at the entry block and
// redirects the body's references to that variable, so no function writes its parameters. The
// function keeps its pointer-typed signature (callers unchanged); the body's writes land on its own
// copy, which is the GLSL value-parameter semantics the sources were written against.
bool NormalizeParameterWrites(std::vector<uint32_t>* words, std::string* error) {
  const auto instructions = ParseInstructions(*words);
  if (instructions.empty()) {
    *error = "the module's instructions do not parse";
    return false;
  }
  std::map<uint32_t, uint32_t> pointerPointee = {};
  for (const auto& instruction : instructions) {
    if (instruction.opcode == OP_TYPE_POINTER && instruction.wordCount >= 4) {
      pointerPointee[(*words)[instruction.offset + 1]] = (*words)[instruction.offset + 3];
    }
  }

  std::vector<uint32_t> output = {};
  output.reserve(words->size() + 64);
  for (size_t index = 0; index < 5; ++index) {
    output.push_back((*words)[index]);
  }
  uint32_t bound = (*words)[3];
  size_t position = 0;
  while (position < instructions.size()) {
    const auto& instruction = instructions[position];
    if (instruction.opcode != OP_FUNCTION) {
      AppendInstruction(*words, instruction, &output);
      ++position;
      continue;
    }
    size_t end = position;
    while (end < instructions.size() && instructions[end].opcode != OP_FUNCTION_END) {
      ++end;
    }
    if (end >= instructions.size()) {
      *error = "a function is not terminated";
      return false;
    }
    // Parameters right after OpFunction, then the entry label.
    size_t label = position + 1;
    std::vector<std::pair<uint32_t, uint32_t>> parameters = {};
    while (label <= end && instructions[label].opcode == OP_FUNCTION_PARAMETER) {
      parameters.emplace_back((*words)[instructions[label].offset + 1],
                              (*words)[instructions[label].offset + 2]);
      ++label;
    }
    while (label <= end && instructions[label].opcode != OP_LABEL) {
      ++label;
    }
    if (label > end) {
      *error = "a function has no entry block";
      return false;
    }
    // A function writes a parameter when it stores through the parameter itself or through a
    // pointer derived from it (an access chain reaching one component of the parameter, for
    // instance). `owners` maps each such pointer id to the parameter it came from.
    std::map<uint32_t, uint32_t> owners = {};
    for (const auto& parameter : parameters) {
      owners[parameter.second] = parameter.second;
    }
    std::set<uint32_t> written = {};
    for (size_t k = label; k < end; ++k) {
      const auto& candidate = instructions[k];
      if (candidate.opcode == OP_ACCESS_CHAIN || candidate.opcode == OP_IN_BOUNDS_ACCESS_CHAIN ||
          candidate.opcode == OP_COPY_OBJECT) {
        const uint32_t base = (*words)[candidate.offset + 3];
        const auto found = owners.find(base);
        if (found != owners.end()) {
          owners[(*words)[candidate.offset + 2]] = found->second;
        }
      } else if (candidate.opcode == OP_STORE && candidate.wordCount >= 3) {
        const auto found = owners.find((*words)[candidate.offset + 1]);
        if (found != owners.end()) {
          written.insert(found->second);
        }
      }
    }

    // Copy OpFunction, its parameters and the entry label.
    for (size_t k = position; k <= label; ++k) {
      AppendInstruction(*words, instructions[k], &output);
    }
    // Copy the entry block's leading variable declarations.
    size_t bodyStart = label + 1;
    while (bodyStart < end && instructions[bodyStart].opcode == OP_VARIABLE) {
      AppendInstruction(*words, instructions[bodyStart], &output);
      ++bodyStart;
    }

    // One local per written parameter; the entry block declares the locals, then copies each
    // parameter's value into its local.
    struct ParameterCopy {
      uint32_t typeId = 0;
      uint32_t paramId = 0;
      uint32_t localId = 0;
      uint32_t loadedId = 0;
    };
    std::vector<ParameterCopy> copies = {};
    std::map<uint32_t, uint32_t> replacements = {};
    for (const auto& parameter : parameters) {
      if (written.count(parameter.second) == 0) {
        continue;
      }
      ParameterCopy copy = {};
      copy.typeId = parameter.first;
      copy.paramId = parameter.second;
      copy.localId = bound++;
      copy.loadedId = bound++;
      copies.push_back(copy);
      replacements[copy.paramId] = copy.localId;
    }
    for (const auto& copy : copies) {
      const auto operand = pointerPointee.find(copy.typeId);
      if (operand == pointerPointee.end()) {
        *error = "a parameter pointer type is not declared";
        return false;
      }
    }
    for (const auto& copy : copies) {
      output.push_back((4u << 16) | OP_VARIABLE);
      output.push_back(copy.typeId);
      output.push_back(copy.localId);
      output.push_back(STORAGE_CLASS_FUNCTION);
    }
    for (const auto& copy : copies) {
      output.push_back((4u << 16) | OP_LOAD);
      output.push_back(pointerPointee[copy.typeId]);
      output.push_back(copy.loadedId);
      output.push_back(copy.paramId);
      output.push_back((3u << 16) | OP_STORE);
      output.push_back(copy.localId);
      output.push_back(copy.loadedId);
    }

    // Copy the rest of the function, redirecting every parameter reference to its local.
    for (size_t k = bodyStart; k <= end; ++k) {
      const auto& body = instructions[k];
      const size_t outOffset = output.size();
      AppendInstruction(*words, body, &output);
      if (!replacements.empty()) {
        const Instruction rewritten = {body.opcode, outOffset, body.wordCount};
        if (!ReplaceParameterIds(&output, rewritten, replacements, error)) {
          return false;
        }
      }
    }
    position = end + 1;
  }
  output[3] = bound;
  *words = std::move(output);
  return true;
}

}  // namespace

bool CheckCatalogModule(const std::vector<uint32_t>& words, std::string* error) {
  if (words.size() <= 5 || words[0] != SPIRV_MAGIC_NUMBER) {
    *error = "the module is too small to hold instructions";
    return false;
  }
  std::set<uint32_t> owners = {};
  size_t offset = 5;
  while (offset < words.size()) {
    const auto wordCount = words[offset] >> 16;
    const auto opcode = static_cast<uint16_t>(words[offset] & 0xFFFFu);
    if (wordCount == 0 || offset + wordCount > words.size()) {
      *error = "the module's instructions do not parse";
      return false;
    }
    if (opcode == OP_FUNCTION) {
      owners.clear();
    } else if (opcode == OP_FUNCTION_PARAMETER && wordCount >= 3) {
      owners.insert(words[offset + 2]);
    } else if ((opcode == OP_ACCESS_CHAIN || opcode == OP_IN_BOUNDS_ACCESS_CHAIN ||
                opcode == OP_COPY_OBJECT) &&
               wordCount >= 4) {
      if (owners.count(words[offset + 3]) != 0) {
        owners.insert(words[offset + 2]);
      }
    } else if (opcode == OP_STORE && wordCount >= 3 && owners.count(words[offset + 1]) != 0) {
      *error = "a function writes to its own parameter";
      return false;
    } else if (opcode == OP_FUNCTION_END) {
      owners.clear();
    }
    offset += wordCount;
  }
  return true;
}

bool CanonicalizeCatalogModule(std::vector<uint32_t>* spirv, std::string* error) {
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
  if (!OptimizeCatalogModule(spirv, error)) {
    return false;
  }
#else
  // Without a translator nothing reaches a translation, so the module stays as it is.
#endif
  if (!NormalizeParameterWrites(spirv, error)) {
    return false;
  }
  return CheckCatalogModule(*spirv, error);
}

}  // namespace tgfx
