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

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {

inline constexpr uint32_t SPIRV_MAGIC_NUMBER = 0x07230203u;

/// One instruction of a module: where it starts, how many words it spans and what it is.
struct SpirvInstruction {
  uint16_t opcode = 0;
  size_t offset = 0;
  size_t wordCount = 0;
};

/**
 * Walks a module's instructions, skipping the five-word header. The header is checked first: the
 * walkers below index words by instruction offsets, so a non-SPIR-V byte blob must not be walked
 * at all. An unparseable word count ends the walk with an empty result, which the caller treats as
 * a failure.
 * @param words  The module.
 * @return       Every instruction in module order, or empty when the module does not frame as one.
 */
std::vector<SpirvInstruction> ParseSpirvInstructions(const std::vector<uint32_t>& words);

/**
 * Appends one instruction's words to another module, in place.
 * @param words        The module the instruction belongs to.
 * @param instruction  The instruction to append.
 * @param output       The module being built.
 */
void AppendSpirvInstruction(const std::vector<uint32_t>& words, const SpirvInstruction& instruction,
                            std::vector<uint32_t>* output);

/**
 * Collects the operand positions of one instruction that hold an id. The grammar's generated layout
 * decides which positions those are: a literal that happens to equal an id is never reported, and
 * an enumerant (a decoration or an execution mode) switches to the layout of its own parameters.
 * A non-zero bit mask (image or memory operands) is refused rather than guessed at.
 * @param opcode        The instruction's opcode.
 * @param operands      The instruction's operands, without the instruction word.
 * @param operandCount  How many operands the instruction carries.
 * @param positions     Receives the operand positions that hold an id.
 * @param error         Receives the failure reason.
 * @return              True when the operands fit the grammar's layout.
 */
bool FindSpirvIdOperands(uint16_t opcode, const uint32_t* operands, uint32_t operandCount,
                         std::vector<uint32_t>* positions, std::string* error);

/**
 * The id one instruction defines. The grammar puts the result first on every instruction that has
 * one (a Result Type, then the Result), so no full operand walk is needed.
 * @param opcode        The instruction's opcode.
 * @param operands      The instruction's operands, without the instruction word.
 * @param operandCount  How many operands the instruction carries.
 * @param resultId      Receives the defined id, or 0 when the instruction defines none.
 * @param error         Receives the failure reason.
 * @return              True when the grammar defines the opcode.
 */
bool FindSpirvResultId(uint16_t opcode, const uint32_t* operands, uint32_t operandCount,
                       uint32_t* resultId, std::string* error);

/**
 * One literal string as SPIR-V spells it: NUL-terminated and padded to whole words.
 * @param text  The string.
 * @return      The words the string occupies in an instruction.
 */
std::vector<uint32_t> EncodeSpirvString(const std::string& text);

}  // namespace tgfx
