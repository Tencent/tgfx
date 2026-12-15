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
#include "gpu/spirv/SPIRVOperandLayout.h"

namespace tgfx {
namespace {

constexpr uint16_t OP_EXECUTION_MODE = 16;

bool HasZeroByte(uint32_t word) {
  return (word & 0x000000FFu) == 0 || (word & 0x0000FF00u) == 0 || (word & 0x00FF0000u) == 0 ||
         (word & 0xFF000000u) == 0;
}

bool IsIdKind(spirv::OperandKind kind) {
  return kind == spirv::OperandKind::Result || kind == spirv::OperandKind::ResultType ||
         kind == spirv::OperandKind::Ref;
}

}  // namespace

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
  if (layout->count >= 1 && spirv::KindOf(layout->operands[0]) == spirv::OperandKind::Result) {
    if (operandCount >= 1) {
      *resultId = operands[0];
    }
    return true;
  }
  if (layout->count >= 2 && spirv::KindOf(layout->operands[0]) == spirv::OperandKind::ResultType &&
      spirv::KindOf(layout->operands[1]) == spirv::OperandKind::Result) {
    if (operandCount >= 2) {
      *resultId = operands[1];
    }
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
  const auto* layout = spirv::FindOperandLayout(opcode);
  if (layout == nullptr) {
    *error = "the grammar defines no layout for opcode " + std::to_string(opcode);
    return false;
  }
  uint32_t position = 0;
  size_t consumed = 0;
  size_t total = layout->count;
  const uint8_t* bytes = layout->operands;
  while (consumed < total) {
    const auto byte = bytes[consumed];
    const auto kind = spirv::KindOf(byte);
    const auto quantifier = spirv::QuantifierOf(byte);
    ++consumed;
    if (quantifier == spirv::OperandQuantifier::Optional && position >= operandCount) {
      continue;
    }
    if (kind == spirv::OperandKind::String) {
      while (position < operandCount) {
        const auto word = operands[position++];
        if (HasZeroByte(word)) {
          break;
        }
      }
      continue;
    }
    if (kind == spirv::OperandKind::Enumerant) {
      if (position >= operandCount) {
        *error = "the operands of opcode " + std::to_string(opcode) + " end before the enumerant";
        return false;
      }
      const auto value = operands[position++];
      if (opcode == OP_EXECUTION_MODE) {
        const auto* mode = spirv::FindExecutionModeLayout(value);
        if (mode == nullptr) {
          *error = "the execution mode " + std::to_string(value) + " is not in the grammar";
          return false;
        }
        bytes = mode->operands;
        total = mode->count;
      } else {
        const auto* decoration = spirv::FindDecorationLayout(value);
        if (decoration == nullptr) {
          *error = "the decoration " + std::to_string(value) + " is not in the grammar";
          return false;
        }
        bytes = decoration->operands;
        total = decoration->count;
      }
      consumed = 0;
      continue;
    }
    const bool repeated = quantifier == spirv::OperandQuantifier::Repeat;
    const bool paired = kind == spirv::OperandKind::PairRefRef ||
                        kind == spirv::OperandKind::PairLitRef ||
                        kind == spirv::OperandKind::PairRefLit;
    do {
      if (position >= operandCount) {
        if (repeated) {
          break;
        }
        *error =
            "the operands of opcode " + std::to_string(opcode) + " are shorter than its layout";
        return false;
      }
      const uint32_t wordsInPair = paired ? 2u : 1u;
      for (uint32_t index = 0; index < wordsInPair; ++index) {
        if (position >= operandCount) {
          *error = "the operands of opcode " + std::to_string(opcode) + " end inside a pair";
          return false;
        }
        const auto word = operands[position];
        if (kind == spirv::OperandKind::EnumMask && word != 0) {
          *error =
              "opcode " + std::to_string(opcode) + " carries a bit mask this tool does not read";
          return false;
        }
        bool isId = IsIdKind(kind);
        if (paired) {
          isId = index == 0 ? kind != spirv::OperandKind::PairLitRef
                            : kind != spirv::OperandKind::PairRefLit;
        }
        if (isId) {
          positions->push_back(position);
        }
        ++position;
      }
    } while (repeated && position < operandCount);
  }
  return true;
}

}  // namespace tgfx
