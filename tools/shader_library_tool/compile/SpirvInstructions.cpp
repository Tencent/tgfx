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

#include "compile/SpirvInstructions.h"
#include <cstring>
#include <string>
#include <vector>
#include "gpu/spirv/SPIRVOperands.h"

namespace tgfx {

std::vector<SpirvInstruction> ParseSpirvInstructions(const std::vector<uint32_t>& words) {
  std::vector<SpirvInstruction> instructions = {};
  if (words.size() < 5 || words[0] != SPIRV_MAGIC_NUMBER || words[4] != 0) {
    return instructions;
  }
  size_t offset = 5;
  while (offset < words.size()) {
    SpirvInstruction instruction = {};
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

void AppendSpirvInstruction(const std::vector<uint32_t>& words, const SpirvInstruction& instruction,
                            std::vector<uint32_t>* output) {
  const uint32_t* first = words.data() + instruction.offset;
  const uint32_t* last = first + instruction.wordCount;
  output->insert(output->end(), first, last);
}

bool FindSpirvResultId(uint16_t opcode, const uint32_t* operands, uint32_t operandCount,
                       uint32_t* resultId, std::string* error) {
  *resultId = 0;
  const auto* layout = spirv::FindOperandLayout(opcode);
  if (layout == nullptr) {
    *error = "the grammar defines no layout for opcode " + std::to_string(opcode);
    return false;
  }
  const int index = spirv::ResultOperandIndex(*layout);
  if (index >= 0 && static_cast<uint32_t>(index) < operandCount) {
    *resultId = operands[index];
  }
  return true;
}

std::vector<uint32_t> EncodeSpirvString(const std::string& text) {
  std::string padded = text;
  padded.push_back('\0');
  while (padded.size() % 4 != 0) {
    padded.push_back('\0');
  }
  std::vector<uint32_t> words(padded.size() / 4, 0);
  std::memcpy(words.data(), padded.data(), padded.size());
  return words;
}

bool FindSpirvIdOperands(uint16_t opcode, const uint32_t* operands, uint32_t operandCount,
                         std::vector<uint32_t>* positions, std::string* error) {
  positions->clear();
  struct CollectPosition {
    std::vector<uint32_t>* positions;
    bool operator()(uint32_t position) const {
      positions->push_back(position);
      return true;
    }
  };
  return spirv::VisitIdOperands(opcode, operands, operandCount, CollectPosition{positions}, error);
}

}  // namespace tgfx
