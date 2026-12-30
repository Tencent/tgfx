#!/usr/bin/env python3
##############################################################################
#
#  Tencent is pleased to support the open source community by making tgfx available.
#
#  Copyright (C) 2026 Tencent. All rights reserved.
#
#  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
#  in compliance with the License. You may obtain a copy of the License at
#
#      https://opensource.org/licenses/BSD-3-Clause
#
#  unless required by applicable law or agreed to in writing, software distributed under the
#  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
#  either express or implied. See the license for the specific language governing permissions
#  and limitations under the license.
#
##############################################################################

"""Generates the SPIR-V operand layout header the runtime linker and the shader build tool share.

The source is the SPIR-V grammar that ships with the vendored spirv-headers, so the tables never
drift from the specification the modules are written against. Rerun this script after a
spirv-headers update:

    python3 tools/gen_spirv_layouts.py

It rewrites one file in place:
    src/gpu/spirv/SPIRVOperandLayout.h

The header is a contract-layer header: constants and pure functions, standard library only, so the
host-side shader tool can include it. The layout of an instruction's fixed operands is what a
linker needs to tell an id from a literal. Two things the grammar expresses outside the fixed list
are deliberately not encoded: an operand of a bit-mask kind (ImageOperands, MemoryAccess,
LoopControl, ...) may be followed by parameters when its value is non-zero, and the width of a
context-dependent literal depends on the result type. A decoration or an execution mode names its
parameters through its own table instead.
"""

import argparse
import json
import os
from operator import itemgetter

# The grammar's operand kinds folded onto the encoding the linker interprets. Every kind that is
# not an id, a literal, a string or a pair is an enum; an enum whose enumerants may carry
# parameters is a bit mask, which the linker refuses when it is non-zero.
KINDS = {
    "IdResultType": "ResultType",
    "IdResult": "Result",
    "IdRef": "Ref",
    "IdScope": "Ref",
    "IdMemorySemantics": "Ref",
    "LiteralInteger": "Literal",
    "LiteralExtInstInteger": "Literal",
    "LiteralContextDependentNumber": "Literal",
    "LiteralSpecConstantOpInteger": "Literal",
    "LiteralString": "String",
    "PairIdRefIdRef": "PairRefRef",
    "PairLiteralIntegerIdRef": "PairLitRef",
    "PairIdRefLiteralInteger": "PairRefLit",
}
# Enumerants whose value selects a parameter layout from a table generated for the kind. They differ
# from a bit mask: the value is never zero and its meaning is the enumerant, not a set of bits.
TABLE_KINDS = {"Decoration", "ExecutionMode"}
KIND_ORDER = ["ResultType", "Result", "Ref", "Literal", "String", "Enum", "EnumMask",
              "PairRefRef", "PairLitRef", "PairRefLit", "Enumerant"]
KIND_VALUES = {name: index for index, name in enumerate(KIND_ORDER)}
KIND_SYMBOLS = {
    "ResultType": "R", "Result": "r", "Ref": "i", "Literal": "L", "String": "S", "Enum": "e",
    "EnumMask": "m", "PairRefRef": "(i,i)", "PairLitRef": "(L,i)", "PairRefLit": "(i,L)",
    "Enumerant": "E",
}
QUANTIFIERS = {None: 0, "?": 1, "*": 2}
MAX_OPERANDS = 16
MAX_TABLE_PARAMETERS = 6

# The opcodes a linker accepts: every opcode the frame emitters may produce (the spirv::Writer
# enum) and every opcode the operator modules carry. A module that uses any other opcode is
# refused before a word of it is copied, so a new opcode is a deliberate change here rather than a
# silent misread. The shader build tool checks every operator module against this list.
# OpImageSampleExplicitLod (88) requires ImageOperands parameters the linker cannot remap.
SUPPORTED_OPCODES = [
    1, 3, 4, 5, 6, 11, 12, 14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 30, 32, 33, 41,
    42, 43, 44, 46, 54, 55, 56, 57, 59, 61, 62, 65, 71, 72, 79, 80, 81, 82, 83, 87, 110, 111, 124, 127, 128, 129,
    130, 131, 132, 133, 135, 136, 141, 142, 143, 144, 145, 146, 148, 155, 166, 167, 168, 169, 170, 171,
    173, 175, 177, 179, 180, 183, 184, 185, 186, 188, 190, 199, 207, 208, 245, 246, 247, 248, 249,
    250, 251, 252, 253, 254,
]

LICENSE = """/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////
"""

PREAMBLE = """
#pragma once

#include <cstddef>
#include <cstdint>

namespace tgfx {
namespace spirv {

/// What one operand position of an instruction holds. A linker remaps ResultType and Ref through
/// the module's id map, allocates a fresh id for Result and copies everything else.
enum class OperandKind : uint8_t {
  ResultType = 0,
  Result = 1,
  Ref = 2,
  Literal = 3,
  String = 4,
  /// An enumerant that never takes parameters.
  Enum = 5,
  /// A bit mask whose set bits may be followed by parameters (ImageOperands, MemoryAccess, ...).
  /// No module a linker handles sets one, so a non-zero mask is refused.
  EnumMask = 6,
  /// A (value, parent block) pair: the operands of OpPhi.
  PairRefRef = 7,
  /// A (literal, block) pair: the targets of OpSwitch.
  PairLitRef = 8,
  /// A (value, literal) pair.
  PairRefLit = 9,
  /// A decoration or an execution mode: an enumerant whose value selects the layout of the
  /// parameters that follow it from DECORATION_LAYOUTS or EXECUTION_MODE_LAYOUTS.
  Enumerant = 10,
};

/// How many times an operand position repeats. The grammar quantifies the last position only.
enum class OperandQuantifier : uint8_t { One = 0, Optional = 1, Repeat = 2 };

/// The fixed operand layout of one opcode. Each operand byte packs an OperandKind in its low four
/// bits and an OperandQuantifier in bits four and five.
struct OperandLayout {
  uint16_t opcode;
  uint8_t count;
  uint8_t operands[%d];
};

/// The parameter layout of one decoration, the parameters OpDecorate and OpMemberDecorate carry
/// after the enumerant. The bytes pack the way an OperandLayout's do.
struct DecorationLayout {
  uint16_t decoration;
  uint8_t count;
  uint8_t operands[%d];
};

/// The parameter layout of one execution mode, the parameters OpExecutionMode carries after the
/// mode. The bytes pack the way an OperandLayout's do.
struct ExecutionModeLayout {
  uint16_t mode;
  uint8_t count;
  uint8_t operands[%d];
};
""" % (MAX_OPERANDS, MAX_TABLE_PARAMETERS, MAX_TABLE_PARAMETERS)

LOOKUPS = """
inline OperandKind KindOf(uint8_t operand) {
  return static_cast<OperandKind>(operand & 0x0F);
}

inline OperandQuantifier QuantifierOf(uint8_t operand) {
  return static_cast<OperandQuantifier>((operand >> 4) & 0x03);
}

/// Returns the layout of the opcode, or null when the grammar defines no such opcode.
inline const OperandLayout* FindOperandLayout(uint32_t opcode) {
  size_t begin = 0;
  size_t end = sizeof(OPERAND_LAYOUTS) / sizeof(OPERAND_LAYOUTS[0]);
  while (begin < end) {
    const size_t middle = begin + (end - begin) / 2;
    const auto candidate = static_cast<uint32_t>(OPERAND_LAYOUTS[middle].opcode);
    if (candidate == opcode) {
      return &OPERAND_LAYOUTS[middle];
    }
    if (candidate < opcode) {
      begin = middle + 1;
    } else {
      end = middle;
    }
  }
  return nullptr;
}

/// Returns the parameter layout of the decoration, or null when the grammar defines no such
/// decoration.
inline const DecorationLayout* FindDecorationLayout(uint32_t decoration) {
  size_t begin = 0;
  size_t end = sizeof(DECORATION_LAYOUTS) / sizeof(DECORATION_LAYOUTS[0]);
  while (begin < end) {
    const size_t middle = begin + (end - begin) / 2;
    const auto candidate = static_cast<uint32_t>(DECORATION_LAYOUTS[middle].decoration);
    if (candidate == decoration) {
      return &DECORATION_LAYOUTS[middle];
    }
    if (candidate < decoration) {
      begin = middle + 1;
    } else {
      end = middle;
    }
  }
  return nullptr;
}

/// Returns the parameter layout of the execution mode, or null when the grammar defines no such
/// mode.
inline const ExecutionModeLayout* FindExecutionModeLayout(uint32_t mode) {
  size_t begin = 0;
  size_t end = sizeof(EXECUTION_MODE_LAYOUTS) / sizeof(EXECUTION_MODE_LAYOUTS[0]);
  while (begin < end) {
    const size_t middle = begin + (end - begin) / 2;
    const auto candidate = static_cast<uint32_t>(EXECUTION_MODE_LAYOUTS[middle].mode);
    if (candidate == mode) {
      return &EXECUTION_MODE_LAYOUTS[middle];
    }
    if (candidate < mode) {
      begin = middle + 1;
    } else {
      end = middle;
    }
  }
  return nullptr;
}

/// Whether a linker accepts the opcode.
inline bool IsSupportedOpcode(uint32_t opcode) {
  size_t begin = 0;
  size_t end = sizeof(SUPPORTED_OPCODES) / sizeof(SUPPORTED_OPCODES[0]);
  while (begin < end) {
    const size_t middle = begin + (end - begin) / 2;
    const auto candidate = static_cast<uint32_t>(SUPPORTED_OPCODES[middle]);
    if (candidate == opcode) {
      return true;
    }
    if (candidate < opcode) {
      begin = middle + 1;
    } else {
      end = middle;
    }
  }
  return false;
}

}  // namespace spirv
}  // namespace tgfx
"""


def load_grammar(path):
    with open(path, "r", encoding="utf-8") as source:
        return json.load(source)


def kind_of(grammar_kind, parameterized_enums):
    if grammar_kind in TABLE_KINDS:
        return "Enumerant"
    folded = KINDS.get(grammar_kind)
    if folded is not None:
        return folded
    return "EnumMask" if grammar_kind in parameterized_enums else "Enum"


def layout_text(kinds):
    return " ".join(KIND_SYMBOLS[name] + (quantifier or "") for name, quantifier in kinds) or "(none)"


def encode(kinds):
    return [KIND_VALUES[name] | (QUANTIFIERS[quantifier] << 4) for name, quantifier in kinds]


def enumerant_value(entry):
    """The grammar writes some enumerant values as strings ("0x0001") and some as plain numbers."""
    value = entry["value"]
    return int(value, 0) if isinstance(value, str) else int(value)


def parameterized_enum_kinds(grammar):
    kinds = set()
    for kind in grammar["operand_kinds"]:
        if any(enumerant.get("parameters") for enumerant in kind.get("enumerants", [])):
            kinds.add(kind["kind"])
    return kinds


def align(rows):
    """Pads every row's code part to the widest one so the trailing comments line up. The tables sit
    inside a clang-format off region, so this alignment is the file's own and never reflows."""
    width = max(len(code) for code, _ in rows)
    return ["%s  // %s" % (code.ljust(width), comment) for code, comment in rows]


def generate_operand_layout(grammar, parameterized):
    rows = []
    for instruction in sorted(grammar["instructions"], key=itemgetter("opcode")):
        kinds = [(kind_of(operand["kind"], parameterized), operand.get("quantifier"))
                 for operand in instruction.get("operands", [])]
        if len(kinds) > MAX_OPERANDS:
            raise SystemExit("%s needs %d operand slots" % (instruction["opname"], len(kinds)))
        operands = ", ".join("0x%02X" % value for value in encode(kinds))
        rows.append(("    {%d, %d, {%s}}," % (instruction["opcode"], len(kinds), operands),
                     "%s %s" % (instruction["opname"], layout_text(kinds))))
    return align(rows)


def generate_enumerant_layout(grammar, kind_name):
    """One row per enumerant of the kind: its value and the layout of the parameters that follow it
    in the instruction. Decoration and ExecutionMode are the two kinds an operand names by value."""
    kinds = [kind for kind in grammar["operand_kinds"] if kind["kind"] == kind_name]
    if len(kinds) != 1:
        raise SystemExit("the grammar carries %d %s kinds" % (len(kinds), kind_name))
    rows = []
    for entry in sorted(kinds[0]["enumerants"], key=enumerant_value):
        parameters = entry.get("parameters", [])
        operands = []
        for index, parameter in enumerate(parameters):
            quantifier = parameter.get("quantifier")
            if quantifier is not None and index != len(parameters) - 1:
                raise SystemExit("%s %s quantifies a parameter that is not the last" %
                                 (kind_name, entry["enumerant"]))
            operands.append((kind_of(parameter["kind"], set()), quantifier))
        if len(operands) > MAX_TABLE_PARAMETERS:
            raise SystemExit("%s %s needs %d parameter slots" % (
                kind_name, entry["enumerant"], len(operands)))
        text = ", ".join("0x%02X" % value for value in encode(operands))
        rows.append(("    {%d, %d, {%s}}," % (enumerant_value(entry), len(operands), text),
                     "%s %s" % (entry["enumerant"], layout_text(operands))))
    return align(rows)


def generate_supported(grammar):
    names = {instruction["opcode"]: instruction["opname"] for instruction in grammar["instructions"]}
    rows = []
    for opcode in sorted(SUPPORTED_OPCODES):
        if opcode not in names:
            raise SystemExit("supported opcode %d is not in the grammar" % opcode)
        rows.append(("    %d," % opcode, names[opcode]))
    return align(rows)


def write_if_changed(path, text):
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8", newline="") as existing:
            if existing.read() == text:
                print("unchanged  %s" % path)
                return
    with open(path, "w", encoding="utf-8", newline="\n") as target:
        target.write(text)
    print("written    %s" % path)


def main():
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--grammar", default=os.path.join(
        repo, "third_party", "shaderc", "third_party", "spirv-headers", "include", "spirv",
        "unified1", "spirv.core.grammar.json"))
    parser.add_argument("--out", default=os.path.join(repo, "src", "gpu", "spirv",
                                                      "SPIRVOperandLayout.h"))
    arguments = parser.parse_args()
    grammar = load_grammar(arguments.grammar)
    parameterized = parameterized_enum_kinds(grammar)
    operand_lines = generate_operand_layout(grammar, parameterized)
    decoration_lines = generate_enumerant_layout(grammar, "Decoration")
    execution_lines = generate_enumerant_layout(grammar, "ExecutionMode")
    supported_lines = generate_supported(grammar)
    legend = ("// Generated by tools/gen_spirv_layouts.py from spirv.core.grammar.json (revision %s).\n"
              "// DO NOT EDIT. Legend: R=result type id  r=result id  i=id reference  L=literal\n"
              "// S=string  e=enum  m=bit mask that may take parameters  E=enumerant that selects a\n"
              "// parameter table  ?=optional  *=repeated. The slots past a count are zero.\n" %
              grammar.get("revision", "?"))
    text = (LICENSE + legend + PREAMBLE + "\n" +
            "// The tables are generated and already aligned, so the formatter leaves them alone.\n"
            "// clang-format off\n" +
            "// %d instructions, sorted by opcode.\ninline constexpr OperandLayout OPERAND_LAYOUTS[] = {\n" %
            len(operand_lines) + "\n".join(operand_lines) + "\n};\n\n" +
            "// %d decorations, sorted by value.\ninline constexpr DecorationLayout DECORATION_LAYOUTS[] = {\n" %
            len(decoration_lines) + "\n".join(decoration_lines) + "\n};\n\n" +
            "// %d execution modes, sorted by value.\n"
            "inline constexpr ExecutionModeLayout EXECUTION_MODE_LAYOUTS[] = {\n" %
            len(execution_lines) + "\n".join(execution_lines) + "\n};\n\n" +
            "// The %d opcodes a linker accepts, sorted.\ninline constexpr uint16_t SUPPORTED_OPCODES[] = {\n" %
            len(supported_lines) + "\n".join(supported_lines) + "\n};\n" +
            "// clang-format on\n" + LOOKUPS)
    write_if_changed(arguments.out, text)
    print("instructions=%d decorations=%d execution modes=%d supported=%d" % (
        len(operand_lines), len(decoration_lines), len(execution_lines), len(supported_lines)))


if __name__ == "__main__":
    main()
