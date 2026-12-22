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

#include "compile/SpirvSplitter.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "compile/SpirvInstructions.h"

namespace tgfx {
namespace {

constexpr uint16_t OP_SOURCE_CONTINUED = 2;
constexpr uint16_t OP_SOURCE_EXTENSION = 4;
constexpr uint16_t OP_SOURCE = 3;
constexpr uint16_t OP_NAME = 5;
constexpr uint16_t OP_MEMBER_NAME = 6;
constexpr uint16_t OP_STRING = 7;
constexpr uint16_t OP_LINE = 8;
constexpr uint16_t OP_EXTENSION = 10;
constexpr uint16_t OP_EXT_INST_IMPORT = 11;
constexpr uint16_t OP_MEMORY_MODEL = 14;
constexpr uint16_t OP_ENTRY_POINT = 15;
constexpr uint16_t OP_EXECUTION_MODE = 16;
constexpr uint16_t OP_CAPABILITY = 17;
constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_FUNCTION_END = 56;
constexpr uint16_t OP_DECORATE = 71;
constexpr uint16_t OP_MEMBER_DECORATE = 72;
constexpr uint16_t OP_NO_LINE = 317;
constexpr uint16_t CAPABILITY_LINKAGE = 5;
constexpr uint16_t DECORATION_LINKAGE_ATTRIBUTES = 41;
constexpr uint16_t LINKAGE_TYPE_EXPORT = 0;

// Debug information describes the module it was compiled from, not the slice: a kept name would
// point at an id the slice no longer carries, and a line number at text the slice never sees.
bool IsDebugOpcode(uint16_t opcode) {
  return opcode == OP_SOURCE || opcode == OP_SOURCE_CONTINUED || opcode == OP_NAME ||
         opcode == OP_MEMBER_NAME || opcode == OP_STRING || opcode == OP_LINE ||
         opcode == OP_NO_LINE;
}

// The declarations every module carries whatever it defines.
bool IsGlobalDeclaration(uint16_t opcode) {
  return opcode == OP_CAPABILITY || opcode == OP_EXTENSION || opcode == OP_SOURCE_EXTENSION ||
         opcode == OP_EXT_INST_IMPORT || opcode == OP_MEMORY_MODEL;
}

// The GLSL name a compiler-written function name stands for. glslang appends the parameter types
// to the name it writes into the module (`tgfxMix(vf3;vf3;f1;`), so the name ends at the
// parenthesis.
std::string DeclaredName(const std::string& written) {
  const size_t open = written.find('(');
  return open == std::string::npos ? written : written.substr(0, open);
}

// The NUL-terminated literal string that follows the first operand of an OpName.
std::string NameOf(const std::vector<uint32_t>& words, const SpirvInstruction& instruction) {
  std::string name = {};
  for (size_t index = instruction.offset + 2; index < instruction.offset + instruction.wordCount;
       ++index) {
    for (int shift = 0; shift < 4; ++shift) {
      const char character = static_cast<char>((words[index] >> (shift * 8)) & 0xFFu);
      if (character == '\0') {
        return name;
      }
      name.push_back(character);
    }
  }
  return name;
}

}  // namespace

std::set<std::string> UniformExecutionFunctions(const std::vector<uint32_t>& words) {
  std::unordered_map<uint32_t, std::string> names;
  std::set<std::string> functions;
  uint32_t function = 0;
  for (const auto& inst : ParseSpirvInstructions(words)) {
    if (inst.opcode == OP_NAME && inst.wordCount >= 3) {
      names[words[inst.offset + 1]] = DeclaredName(NameOf(words, inst));
    } else if (inst.opcode == OP_FUNCTION && inst.wordCount >= 3) {
      function = words[inst.offset + 2];
    } else if (inst.opcode == 87 || (inst.opcode >= 207 && inst.opcode <= 215)) {
      // OpImageSampleImplicitLod, OpDPdx through OpFwidthCoarse.
      functions.insert(names[function]);
    }
  }
  return functions;
}

std::vector<uint32_t> SliceSpirvFunction(const std::vector<uint32_t>& canonical,
                                         const char* functionName, std::string* error) {
  const auto instructions = ParseSpirvInstructions(canonical);
  if (instructions.empty()) {
    *error = "the catalog module's instructions do not parse";
    return {};
  }

  // What each instruction defines, and the name each debug instruction gives it.
  std::unordered_map<uint32_t, size_t> definitions = {};
  std::unordered_map<uint32_t, std::string> names = {};
  std::string walkError = {};
  for (size_t index = 0; index < instructions.size(); ++index) {
    const auto& instruction = instructions[index];
    const uint32_t* operands = canonical.data() + instruction.offset + 1;
    const auto operandCount = static_cast<uint32_t>(instruction.wordCount - 1);
    uint32_t resultId = 0;
    if (!FindSpirvResultId(instruction.opcode, operands, operandCount, &resultId, &walkError)) {
      *error = walkError;
      return {};
    }
    if (resultId != 0) {
      definitions[resultId] = index;
    }
    if (instruction.opcode == OP_NAME && operandCount >= 2) {
      names[operands[0]] = NameOf(canonical, instruction);
    }
  }

  // The function is found by the name the compiler gave it, in module order so two functions can
  // never compete for one export.
  uint32_t functionId = 0;
  for (const auto& instruction : instructions) {
    if (instruction.opcode != OP_FUNCTION) {
      continue;
    }
    const uint32_t resultId = canonical[instruction.offset + 2];
    const auto name = names.find(resultId);
    if (name != names.end() && DeclaredName(name->second) == functionName) {
      functionId = resultId;
      break;
    }
  }
  if (functionId == 0) {
    size_t namedFunctions = 0;
    for (const auto& instruction : instructions) {
      if (instruction.opcode == OP_FUNCTION &&
          names.count(canonical[instruction.offset + 2]) != 0) {
        ++namedFunctions;
      }
    }
    *error = std::string("the catalog module carries no function named '") + functionName +
             "' (named functions in the module: " + std::to_string(namedFunctions) + ")";
    return {};
  }

  // Reachability from the function: every id its instructions name, then every id those definitions
  // name, and so on. A decoration joins the slice once its target does.
  std::vector<bool> keep(instructions.size(), false);
  std::vector<uint32_t> work = {functionId};
  std::vector<uint32_t> idPositions = {};
  bool decorationsChecked = false;
  while (!work.empty() || !decorationsChecked) {
    while (!work.empty()) {
      const uint32_t id = work.back();
      work.pop_back();
      const auto found = definitions.find(id);
      if (found == definitions.end() || keep[found->second]) {
        continue;
      }
      const size_t index = found->second;
      keep[index] = true;
      size_t last = index;
      if (instructions[index].opcode == OP_FUNCTION) {
        // The whole body belongs to the function, down to and including OpFunctionEnd.
        last = index;
        while (last < instructions.size() && instructions[last].opcode != OP_FUNCTION_END) {
          ++last;
        }
        if (last >= instructions.size()) {
          *error = "a function in the catalog module is not terminated";
          return {};
        }
        for (size_t body = index + 1; body <= last; ++body) {
          keep[body] = true;
        }
      }
      for (size_t member = index; member <= last; ++member) {
        const auto& instruction = instructions[member];
        const uint32_t* operands = canonical.data() + instruction.offset + 1;
        const auto operandCount = static_cast<uint32_t>(instruction.wordCount - 1);
        if (!FindSpirvIdOperands(instruction.opcode, operands, operandCount, &idPositions,
                                 &walkError)) {
          *error = walkError;
          return {};
        }
        for (const auto position : idPositions) {
          work.push_back(operands[position]);
        }
      }
    }
    // Decorations are visited after the ids they decorate are known; one that names a further id
    // puts it back on the work list, which is why the outer loop runs again.
    decorationsChecked = true;
    for (size_t index = 0; index < instructions.size(); ++index) {
      const auto& instruction = instructions[index];
      if (keep[index] ||
          (instruction.opcode != OP_DECORATE && instruction.opcode != OP_MEMBER_DECORATE)) {
        continue;
      }
      const uint32_t target = canonical[instruction.offset + 1];
      const auto found = definitions.find(target);
      if (found == definitions.end() || !keep[found->second]) {
        continue;
      }
      keep[index] = true;
      decorationsChecked = false;
      const uint32_t* operands = canonical.data() + instruction.offset + 1;
      const auto operandCount = static_cast<uint32_t>(instruction.wordCount - 1);
      if (!FindSpirvIdOperands(instruction.opcode, operands, operandCount, &idPositions,
                               &walkError)) {
        *error = walkError;
        return {};
      }
      for (const auto position : idPositions) {
        work.push_back(operands[position]);
      }
    }
  }

  // Emit in module order, which already follows SPIR-V's section layout. The Linkage capability
  // rides behind the first capability and the export decoration ahead of the first annotation (or
  // the first type, when nothing is decorated), so each joins its own section.
  std::vector<uint32_t> output = {};
  output.reserve(canonical.size() / 4 + 32);
  for (size_t index = 0; index < 5; ++index) {
    output.push_back(canonical[index]);
  }
  bool linkageAdded = false;
  bool exportAdded = false;
  for (size_t index = 0; index < instructions.size(); ++index) {
    const auto& instruction = instructions[index];
    const uint16_t opcode = instruction.opcode;
    if (IsGlobalDeclaration(opcode)) {
      AppendSpirvInstruction(canonical, instruction, &output);
      if (opcode == OP_CAPABILITY && !linkageAdded) {
        linkageAdded = true;
        output.push_back((2u << 16) | OP_CAPABILITY);
        output.push_back(CAPABILITY_LINKAGE);
      }
      continue;
    }
    if (opcode == OP_ENTRY_POINT || opcode == OP_EXECUTION_MODE || IsDebugOpcode(opcode)) {
      continue;
    }
    if (!exportAdded) {
      exportAdded = true;
      const auto nameWords = EncodeSpirvString(functionName);
      output.push_back(static_cast<uint32_t>((3 + nameWords.size() + 1) << 16) | OP_DECORATE);
      output.push_back(functionId);
      output.push_back(DECORATION_LINKAGE_ATTRIBUTES);
      output.insert(output.end(), nameWords.begin(), nameWords.end());
      output.push_back(LINKAGE_TYPE_EXPORT);
    }
    if (keep[index]) {
      AppendSpirvInstruction(canonical, instruction, &output);
    }
  }
  if (!exportAdded) {
    *error = "the slice has no annotation or type section to hold the export decoration";
    return {};
  }
  if (ParseSpirvInstructions(output).empty()) {
    *error = "the sliced module no longer parses as SPIR-V instructions";
    return {};
  }
  return output;
}

}  // namespace tgfx
