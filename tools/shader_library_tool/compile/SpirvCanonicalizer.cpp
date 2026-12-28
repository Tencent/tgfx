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
#include "compile/SpirvInstructions.h"
#include "compile/SpirvOptimizer.h"

namespace tgfx {
namespace {

constexpr uint16_t OP_NAME = 5;
constexpr uint16_t OP_TYPE_POINTER = 32;
constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_FUNCTION_PARAMETER = 55;
constexpr uint16_t OP_FUNCTION_END = 56;
constexpr uint16_t OP_VARIABLE = 59;
constexpr uint16_t OP_LOAD = 61;
constexpr uint16_t OP_STORE = 62;
constexpr uint16_t OP_ACCESS_CHAIN = 65;
constexpr uint16_t OP_IN_BOUNDS_ACCESS_CHAIN = 66;
constexpr uint16_t OP_PTR_ACCESS_CHAIN = 67;
constexpr uint16_t OP_IN_BOUNDS_PTR_ACCESS_CHAIN = 70;
constexpr uint16_t OP_COPY_OBJECT = 83;
constexpr uint16_t OP_LABEL = 248;
constexpr uint32_t STORAGE_CLASS_FUNCTION = 7;

// The word a pointer-deriving instruction reads its source pointer from, counted from the
// instruction's own header word. The result type and the result id come first, so the Base is word
// 3 in every kind. The pointer variants add an Element right after the Base, which is why they need
// one more word to be well formed; reading word 4 there would name the Element instead of the Base
// and a write through the derived pointer would go unnoticed.
bool PointerSourceWord(uint16_t opcode, size_t wordCount, size_t* sourceWord) {
  switch (opcode) {
    case OP_ACCESS_CHAIN:
    case OP_IN_BOUNDS_ACCESS_CHAIN:
    case OP_COPY_OBJECT:
      if (wordCount < 4) {
        return false;
      }
      *sourceWord = 3;
      return true;
    case OP_PTR_ACCESS_CHAIN:
    case OP_IN_BOUNDS_PTR_ACCESS_CHAIN:
      if (wordCount < 5) {
        return false;
      }
      *sourceWord = 3;
      return true;
    default:
      return false;
  }
}

// Rewrites every id operand that names a rewritten parameter to its local. The grammar's layout
// decides which operand positions hold ids, so a literal that happens to equal a parameter's id is
// never touched.
bool ReplaceParameterIds(std::vector<uint32_t>* words, const SpirvInstruction& instruction,
                         const std::map<uint32_t, uint32_t>& replacements,
                         std::vector<uint32_t>* idPositions, std::string* error) {
  uint32_t* operands = words->data() + instruction.offset + 1;
  const auto operandCount = static_cast<uint32_t>(instruction.wordCount - 1);
  if (!FindSpirvIdOperands(instruction.opcode, operands, operandCount, idPositions, error)) {
    return false;
  }
  for (const auto position : *idPositions) {
    const auto found = replacements.find(operands[position]);
    if (found != replacements.end()) {
      operands[position] = found->second;
    }
  }
  return true;
}

// Copies every parameter a function writes into a function-local variable at the entry block and
// redirects the body's references to that variable, so no function writes its parameters. The
// function keeps its pointer-typed signature (callers unchanged); the body's writes land on its own
// copy, which is the GLSL value-parameter semantics the sources were written against.
bool NormalizeParameterWrites(std::vector<uint32_t>* words, std::string* error) {
  const auto instructions = ParseSpirvInstructions(*words);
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
  std::vector<uint32_t> idPositions = {};
  size_t position = 0;
  while (position < instructions.size()) {
    const auto& instruction = instructions[position];
    if (instruction.opcode != OP_FUNCTION) {
      AppendSpirvInstruction(*words, instruction, &output);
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
      if (instructions[label].wordCount != 3) {
        *error = "OpFunctionParameter must contain three words";
        return false;
      }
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
      size_t sourceWord = 0;
      if (PointerSourceWord(candidate.opcode, candidate.wordCount, &sourceWord)) {
        const auto found = owners.find((*words)[candidate.offset + sourceWord]);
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
      AppendSpirvInstruction(*words, instructions[k], &output);
    }
    // Copy the entry block's leading variable declarations.
    size_t bodyStart = label + 1;
    while (bodyStart < end && instructions[bodyStart].opcode == OP_VARIABLE) {
      AppendSpirvInstruction(*words, instructions[bodyStart], &output);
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
      if (pointerPointee.find(copy.typeId) == pointerPointee.end()) {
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
      AppendSpirvInstruction(*words, body, &output);
      if (!replacements.empty()) {
        const SpirvInstruction rewritten = {body.opcode, outOffset, body.wordCount};
        if (!ReplaceParameterIds(&output, rewritten, replacements, &idPositions, error)) {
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
  const auto instructions = ParseSpirvInstructions(words);
  if (instructions.empty()) {
    *error = "the module's instructions do not parse";
    return false;
  }
  std::set<uint32_t> owners = {};
  for (const auto& instruction : instructions) {
    const auto opcode = instruction.opcode;
    size_t sourceWord = 0;
    if (opcode == OP_FUNCTION) {
      owners.clear();
    } else if (opcode == OP_FUNCTION_PARAMETER && instruction.wordCount >= 3) {
      owners.insert(words[instruction.offset + 2]);
    } else if (PointerSourceWord(opcode, instruction.wordCount, &sourceWord)) {
      if (owners.count(words[instruction.offset + sourceWord]) != 0) {
        owners.insert(words[instruction.offset + 2]);
      }
    } else if (opcode == OP_STORE && instruction.wordCount >= 3 &&
               owners.count(words[instruction.offset + 1]) != 0) {
      *error = "a function writes to its own parameter";
      return false;
    } else if (opcode == OP_FUNCTION_END) {
      owners.clear();
    }
  }
  return true;
}

bool CanonicalizeCatalogModule(std::vector<uint32_t>* spirv, std::string* error) {
  std::vector<uint32_t> optimized = {};
  if (!OptimizeSpirvModule(*spirv, SpirvPassSet::Translation, &optimized, error)) {
    return false;
  }
  // The section splitter finds each function by its OpName, so a pass list that strips debug info
  // would leave it nothing to find. Failing here names the cause instead of the symptom.
  const auto optimizedInstructions = ParseSpirvInstructions(optimized);
  bool named = false;
  for (const auto& instruction : optimizedInstructions) {
    named = named || instruction.opcode == OP_NAME;
  }
  if (!named) {
    *error = "the optimized module carries no OpName, which the section splitter needs";
    return false;
  }
  *spirv = std::move(optimized);
  if (!NormalizeParameterWrites(spirv, error)) {
    return false;
  }
  return CheckCatalogModule(*spirv, error);
}

}  // namespace tgfx
