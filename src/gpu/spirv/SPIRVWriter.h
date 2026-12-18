/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {
namespace spirv {

/// The opcodes, decorations and enumerants the emitters touch. The opcode block is sorted by
/// number and must match the SPIR-V spec exactly: a wrong value is at best rejected by the
/// validator and at worst silently means a different instruction.
enum : uint16_t {
  OP_NAME = 5,
  OP_MEMBER_NAME = 6,
  OP_EXT_INST_IMPORT = 11,
  OP_EXT_INST = 12,
  OP_MEMORY_MODEL = 14,
  OP_ENTRY_POINT = 15,
  OP_EXECUTION_MODE = 16,
  OP_CAPABILITY = 17,
  OP_TYPE_VOID = 19,
  OP_TYPE_BOOL = 20,
  OP_TYPE_INT = 21,
  OP_TYPE_FLOAT = 22,
  OP_TYPE_VECTOR = 23,
  OP_TYPE_MATRIX = 24,
  OP_TYPE_IMAGE = 25,
  OP_TYPE_SAMPLER = 26,
  OP_TYPE_SAMPLED_IMAGE = 27,
  OP_TYPE_ARRAY = 28,
  OP_TYPE_STRUCT = 30,
  OP_TYPE_POINTER = 32,
  OP_TYPE_FUNCTION = 33,
  OP_CONSTANT_TRUE = 41,
  OP_CONSTANT_FALSE = 42,
  OP_CONSTANT = 43,
  OP_CONSTANT_COMPOSITE = 44,
  OP_FUNCTION = 54,
  OP_FUNCTION_PARAMETER = 55,
  OP_FUNCTION_END = 56,
  OP_FUNCTION_CALL = 57,
  OP_VARIABLE = 59,
  OP_LOAD = 61,
  OP_STORE = 62,
  OP_ACCESS_CHAIN = 65,
  OP_DECORATE = 71,
  OP_MEMBER_DECORATE = 72,
  OP_VECTOR_SHUFFLE = 79,
  OP_COMPOSITE_CONSTRUCT = 80,
  OP_COMPOSITE_EXTRACT = 81,
  OP_COMPOSITE_INSERT = 82,
  OP_CONVERT_F_TO_U = 109,
  OP_CONVERT_U_TO_F = 112,
  OP_BITCAST = 124,
  OP_U_DIV = 134,
  OP_U_MOD = 137,
  OP_U_GREATER_THAN = 172,
  OP_U_GREATER_THAN_EQUAL = 174,
  OP_U_LESS_THAN = 176,
  OP_U_LESS_THAN_EQUAL = 178,
  OP_SHIFT_RIGHT_LOGICAL = 194,
  OP_IMAGE_SAMPLE_IMPLICIT_LOD = 87,
  OP_IMAGE_SAMPLE_EXPLICIT_LOD = 88,
  OP_IMAGE_QUERY_SIZE_LOD = 103,
  OP_IMAGE_FETCH = 95,
  OP_IMAGE = 100,
  /// The image operand a read carries its explicit level under.
  IMAGE_OPERAND_LOD = 2,
  /// The image operand a read carries its explicit gradients under (GradX then GradY).
  IMAGE_OPERAND_GRAD = 4,
  OP_DP_DX = 207,
  OP_DP_DY = 208,
  OP_FWIDTH = 209,
  OP_CONVERT_F_TO_S = 110,
  OP_CONVERT_S_TO_F = 111,
  OP_F_NEGATE = 127,
  OP_I_ADD = 128,
  OP_F_ADD = 129,
  OP_I_SUB = 130,
  OP_F_SUB = 131,
  OP_I_MUL = 132,
  OP_F_MUL = 133,
  OP_S_DIV = 135,
  OP_F_DIV = 136,
  OP_S_REM = 138,
  OP_SHIFT_RIGHT_ARITHMETIC = 195,
  OP_SHIFT_LEFT_LOGICAL = 196,
  OP_BITWISE_OR = 197,
  OP_BITWISE_XOR = 198,
  OP_BITWISE_AND = 199,
  OP_VECTOR_TIMES_SCALAR = 142,
  OP_MATRIX_TIMES_SCALAR = 143,
  OP_VECTOR_TIMES_MATRIX = 144,
  OP_MATRIX_TIMES_VECTOR = 145,
  OP_MATRIX_TIMES_MATRIX = 146,
  OP_DOT = 148,
  OP_LOGICAL_EQUAL = 164,
  OP_LOGICAL_NOT_EQUAL = 165,
  OP_LOGICAL_OR = 166,
  OP_LOGICAL_AND = 167,
  OP_LOGICAL_NOT = 168,
  OP_SELECT = 169,
  OP_I_EQUAL = 170,
  OP_I_NOT_EQUAL = 171,
  OP_S_GREATER_THAN = 173,
  OP_S_GREATER_THAN_EQUAL = 175,
  OP_S_LESS_THAN = 177,
  OP_S_LESS_THAN_EQUAL = 179,
  OP_F_ORD_EQUAL = 180,
  OP_F_ORD_NOT_EQUAL = 182,
  OP_F_ORD_LESS_THAN = 184,
  OP_F_UNORD_NOT_EQUAL = 183,
  OP_F_UNORD_LESS_THAN = 185,
  OP_F_ORD_GREATER_THAN = 186,
  OP_F_ORD_LESS_THAN_EQUAL = 188,
  OP_F_ORD_GREATER_THAN_EQUAL = 190,
  OP_PHI = 245,
  OP_LOOP_MERGE = 246,
  OP_SELECTION_MERGE = 247,
  OP_LABEL = 248,
  OP_BRANCH = 249,
  OP_BRANCH_CONDITIONAL = 250,
  OP_KILL = 252,
  OP_RETURN = 253,
  OP_RETURN_VALUE = 254,
};
enum : uint32_t {
  DECORATION_BLOCK = 2,
  DECORATION_COL_MAJOR = 5,
  DECORATION_ARRAY_STRIDE = 6,
  DECORATION_MATRIX_STRIDE = 7,
  DECORATION_BUILT_IN = 11,
  DECORATION_FLAT = 14,
  DECORATION_LOCATION = 30,
  DECORATION_BINDING = 33,
  DECORATION_DESCRIPTOR_SET = 34,
  DECORATION_OFFSET = 35,
  DECORATION_LINKAGE_ATTRIBUTES = 41,
};
enum : uint32_t { CAPABILITY_SHADER = 1, CAPABILITY_LINKAGE = 5 };
enum : uint32_t { EXECUTION_MODEL_VERTEX = 0, EXECUTION_MODEL_FRAGMENT = 4 };
enum : uint32_t { EXECUTION_MODE_ORIGIN_UPPER_LEFT = 7 };
enum : uint32_t { BUILT_IN_POSITION = 0, BUILT_IN_FRAG_COORD = 15 };
enum : uint32_t {
  STORAGE_UNIFORM_CONSTANT = 0,
  STORAGE_INPUT = 1,
  STORAGE_UNIFORM = 2,
  STORAGE_OUTPUT = 3,
  STORAGE_FUNCTION = 7,
};
enum : uint32_t { LINKAGE_TYPE_EXPORT = 0, LINKAGE_TYPE_IMPORT = 1 };
enum : uint32_t { IMAGE_DIM2_D = 1 };

/**
 * The module's logical sections: SPIR-V requires capabilities, extended-instruction imports, the
 * memory model and entry points, then annotations, then types and constants, then functions —
 * instructions must appear in that order or no validator accepts the module. The writer routes
 * each instruction into its section as it is emitted, so the emission code can interleave types,
 * decorations and entry points freely.
 */
struct Writer {
  std::vector<uint32_t> pre = {};    // capabilities and the memory model
  std::vector<uint32_t> mode = {};   // entry points and execution modes
  std::vector<uint32_t> debug = {};  // names
  std::vector<uint32_t> ann = {};    // decorations
  std::vector<uint32_t> decl = {};   // types, constants, variables
  std::vector<uint32_t> func = {};   // functions
  std::vector<uint32_t>* sink = &pre;
  uint32_t nextId = 1;

  uint32_t NewId() {
    return nextId++;
  }

  void Sink(std::vector<uint32_t>* section) {
    sink = section;
  }

  void Inst(uint16_t opcode, const std::vector<uint32_t>& operands) {
    sink->push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
    sink->insert(sink->end(), operands.begin(), operands.end());
  }

  void Inst(uint16_t opcode) {
    Inst(opcode, {});
  }

  void Finish(std::vector<uint32_t>* out) const {
    out->clear();
    out->reserve(5 + pre.size() + mode.size() + debug.size() + ann.size() + decl.size() +
                 func.size());
    out->push_back(0x07230203u);
    out->push_back(0x00010000u);  // SPIR-V 1.0, the op modules' version
    out->push_back(0);
    out->push_back(nextId);
    out->push_back(0);
    out->insert(out->end(), pre.begin(), pre.end());
    out->insert(out->end(), mode.begin(), mode.end());
    out->insert(out->end(), debug.begin(), debug.end());
    out->insert(out->end(), ann.begin(), ann.end());
    out->insert(out->end(), decl.begin(), decl.end());
    out->insert(out->end(), func.begin(), func.end());
  }
};

/// The canonical type ids one module carries, created once by DeclareCanonicalTypes.
struct Types {
  uint32_t voidId = 0;
  uint32_t boolId = 0;
  uint32_t boolVec4 = 0;
  uint32_t intId = 0;
  uint32_t floatId = 0;
  uint32_t vec2 = 0;
  uint32_t vec3 = 0;
  uint32_t vec4 = 0;
  uint32_t ivec4 = 0;
  uint32_t mat3 = 0;
  uint32_t mat4 = 0;
  uint32_t vec4Array8 = 0;
  uint32_t image = 0;
  uint32_t samplerType = 0;
  uint32_t sampledImage = 0;
};

/// Pads a name to the four-byte word the instruction stream carries.
inline std::vector<uint32_t> NameWords(const char* name) {
  std::string padded = name;
  padded.push_back('\0');
  while (padded.size() % 4 != 0) {
    padded.push_back('\0');
  }
  std::vector<uint32_t> words(padded.size() / 4, 0);
  for (size_t index = 0; index < padded.size(); ++index) {
    words[index / 4] |= static_cast<uint32_t>(static_cast<uint8_t>(padded[index]))
                        << ((index % 4) * 8);
  }
  return words;
}

}  // namespace spirv
}  // namespace tgfx
