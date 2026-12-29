/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "gpu/spirv/SPIRVOperandLayout.h"

namespace tgfx::spirv {

/// The operand word a result id sits in: SPIR-V leads an instruction with its result type and its
/// result, so the index is zero or one and never depends on the operands that follow.
inline int ResultOperandIndex(const OperandLayout& layout) {
  if (layout.count == 0) {
    return -1;
  }
  if (KindOf(layout.operands[0]) == OperandKind::Result) {
    return 0;
  }
  if (KindOf(layout.operands[0]) == OperandKind::ResultType && layout.count > 1 &&
      KindOf(layout.operands[1]) == OperandKind::Result) {
    return 1;
  }
  return -1;
}

/// Visit only ID words, including result IDs. The caller decides whether to collect their
/// positions or remap them. No temporary list is needed by the runtime linker.
template <typename Visitor>
bool VisitIdOperands(uint16_t opcode, const uint32_t* operands, uint32_t operandCount,
                     Visitor visit, std::string* error) {
  const auto* layout = FindOperandLayout(opcode);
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
    const auto kind = KindOf(byte);
    const auto quantifier = QuantifierOf(byte);
    ++consumed;
    if (quantifier == OperandQuantifier::Optional && position >= operandCount) {
      continue;
    }
    if (kind == OperandKind::String) {
      bool terminated = false;
      while (position < operandCount) {
        const auto word = operands[position++];
        if ((word & 0xffu) == 0 || (word & 0xff00u) == 0 || (word & 0xff0000u) == 0 ||
            (word & 0xff000000u) == 0) {
          terminated = true;
          break;
        }
      }
      if (!terminated) {
        *error = "missing or unterminated string for opcode " + std::to_string(opcode);
        return false;
      }
      continue;
    }
    if (kind == OperandKind::Enumerant) {
      if (position >= operandCount) {
        *error = "the operands of opcode " + std::to_string(opcode) + " end before the enumerant";
        return false;
      }
      const auto value = operands[position++];
      if (opcode == 16) {  // OpExecutionMode
        const auto* mode = FindExecutionModeLayout(value);
        if (mode == nullptr) {
          *error = "the execution mode " + std::to_string(value) + " is not in the grammar";
          return false;
        }
        bytes = mode->operands;
        total = mode->count;
      } else {
        const auto* decoration = FindDecorationLayout(value);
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
    const bool repeated = quantifier == OperandQuantifier::Repeat;
    const bool paired = kind == OperandKind::PairRefRef || kind == OperandKind::PairLitRef ||
                        kind == OperandKind::PairRefLit;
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
        if (kind == OperandKind::EnumMask && word != 0) {
          if (opcode == 88 && word == 0x2u) {
            *error = "opcode 88: explicit Lod is unsupported in linkable SPIR-V libraries";
            return false;
          }
          *error = "opcode " + std::to_string(opcode) +
                   " carries a bit mask the shader pipeline does not support";
          return false;
        }
        bool isId = kind == OperandKind::Result || kind == OperandKind::ResultType ||
                    kind == OperandKind::Ref;
        if (paired) {
          isId = index == 0 ? kind != OperandKind::PairLitRef : kind != OperandKind::PairRefLit;
        }
        if (isId && !visit(position)) {
          return false;
        }
        ++position;
      }
    } while (repeated && position < operandCount);
  }
  if (position != operandCount) {
    *error = "the operands of opcode " + std::to_string(opcode) + " are longer than its layout";
    return false;
  }
  return true;
}

}  // namespace tgfx::spirv
