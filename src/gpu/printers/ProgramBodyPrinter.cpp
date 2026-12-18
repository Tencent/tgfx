/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied.  see the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ProgramBodyPrinter.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string_view>
#include <unordered_set>
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/IRTypeRules.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t FLOAT_TEXT_SIZE = 32;
constexpr size_t BODY_RESERVE = 1024;

/// Appends the IEEE-754 value with enough digits to read back exactly.
void AppendFloat(std::string* out, float value) {
  char buffer[FLOAT_TEXT_SIZE] = {};
  std::snprintf(buffer, sizeof(buffer), "%.9g", value);
  const auto start = out->size();
  // snprintf follows LC_NUMERIC, so a locale whose decimal separator is not a dot spells a literal
  // no shader language can read. Only the digits, the sign and the exponent markers are kept.
  for (const char* character = buffer; *character != '\0'; ++character) {
    const char c = *character;
    const bool digit = c >= '0' && c <= '9';
    const bool sign = c == '-' || c == '+';
    const bool exponent = c == 'e' || c == 'E';
    out->push_back(digit || sign || exponent ? c : '.');
  }
  // A bare integer literal is an int in every text language; the suffix keeps the constant float.
  if (out->find_first_of(".eE", start) == std::string::npos) {
    out->append(".0");
  }
}

/// The one place a stage body's names come from. Interface names, the stage shell's own
/// identifiers and the names the printer mints all pass through it, so two declarations can never
/// share a spelling. A debug name is kept when nothing has taken it; the first value wins.
/// One hash set holds the taken names: a long body may mint thousands.
class NamePool {
 public:
  void Reserve(std::string_view name) {
    taken_.insert(name);
  }

  bool Holds(std::string_view name) const {
    return taken_.count(name) != 0;
  }

  /// The spelling of one declared value: its debug name when free, otherwise the next v0, v1, ...
  std::string_view KeepOrGenerate(const std::string* hint) {
    if (hint != nullptr && !hint->empty() && !Holds(*hint)) {
      taken_.insert(*hint);
      return *hint;
    }
    std::string_view name = {};
    do {
      name = Minted("v", counter_++);
    } while (Holds(name));
    taken_.insert(name);
    return name;
  }

  /// A name the printer needs for its own local: the prefix itself when free, otherwise the prefix
  /// with the first free number after it.
  std::string_view Claim(const char* prefix) {
    if (!Holds(prefix)) {
      taken_.insert(prefix);
      return prefix;
    }
    std::string_view name = {};
    size_t number = 1;
    do {
      name = Minted(prefix, number++);
    } while (Holds(name));
    taken_.insert(name);
    return name;
  }

 private:
  /// `prefix``number`, stored once and returned as a view.
  std::string_view Minted(const char* prefix, size_t number) {
    minted_.push_back(std::string(prefix) + std::to_string(number));
    return minted_.back();
  }

  std::unordered_set<std::string_view> taken_ = {};
  std::deque<std::string> minted_ = {};
  size_t counter_ = 0;
};

/// Prints one stage's nodes in order.
class StagePrinter {
 public:
  StagePrinter(const ProgramIR& program, ShaderStage which, const TextDialect& dialect,
               std::string* out, std::string* error)
      : program_(program), stage_(program.Stage(which)), dialect_(dialect), out_(out),
        error_(error) {
  }

  bool Run() {
    Prepare();
    out_->reserve(out_->size() + BODY_RESERVE + BODY_RESERVE);
    for (size_t index = 0; index < stage_.nodes.size(); ++index) {
      if (!Emit(index)) {
        return false;
      }
    }
    return true;
  }

 private:
  bool Fail(std::string error) {
    return ::tgfx::Fail(error_, std::move(error));
  }

  const std::string* HintOf(ValueID value) const {
    return program_.DebugNameOf(value);
  }

  const IRNode& NodeOf(ValueID value) const {
    return stage_.nodes[program_.values[value].node];
  }

  /// Whether the text declares the node's result instead of spelling it in place. The builder
  /// recorded the uses and the region dependence; the kind decides the rest.
  bool Declared(const IRNode& node, ValueID result) const {
    const auto& value = program_.values[result];
    // A constant spells in place however often it is read.
    return !IsConstantNode(node.kind) &&
           (IsAlwaysDeclared(node.kind) || value.uses >= 2 ||
            (value.uses == 1 && (value.flags & RegionDependent) != 0));
  }

  /// Names the interface values and reserves the spellings the shell owns. Everything else the
  /// text needs is a fact the builder recorded on the nodes and the values. Interface values and
  /// node results interleave in the value table, so the name table covers the whole program.
  void Prepare() {
    names_.assign(program_.values.size(), {});
    for (const auto& attribute : program_.interface.attributes) {
      names_[attribute.value] = attribute.name;
      pool_.Reserve(attribute.name);
    }
    for (const auto& varying : program_.interface.varyings) {
      names_[varying.value] = varying.name;
      pool_.Reserve(varying.name);
    }
    for (const auto& uniform : program_.interface.uniforms) {
      names_[uniform.value] = uniform.name;
      pool_.Reserve(uniform.name);
    }
    for (const auto& sampler : program_.interface.samplers) {
      names_[sampler.value] = sampler.name;
      pool_.Reserve(sampler.name);
    }
    pool_.Reserve(VertexUniformBlockName);
    pool_.Reserve(FragmentUniformBlockName);
    pool_.Reserve(CUSTOM_COLOR_OUTPUT_NAME);
    for (uint8_t index = 0; index < dialect_.shellLocalCount; ++index) {
      pool_.Reserve(dialect_.shellLocals[index]);
    }
  }

  // ── Spelling one value ──────────────────────────────────────────────────────────────────────

  bool AppendValue(ValueID value, std::string* out) {
    if (value == INVALID_VALUE_ID || value >= program_.values.size()) {
      return Fail("a value has an invalid id");
    }
    if (!names_[value].empty()) {
      out->append(names_[value]);
      return true;
    }
    const auto& info = program_.values[value];
    if (info.kind != IRValueKind::Node || info.node >= stage_.nodes.size()) {
      return Fail("an interface value has no name");
    }
    return AppendExpression(info.node, out);
  }

  bool AppendExpression(size_t index, std::string* out) {
    const auto& node = stage_.nodes[index];
    const auto operands = OperandsOf(stage_, node);
    switch (node.kind) {
      case IRNodeKind::ConstFloat: {
        float number = 0.0f;
        std::memcpy(&number, &node.aux, sizeof(number));
        if (!std::isfinite(number)) {
          return Fail("a non-finite float cannot be emitted as text");
        }
        AppendFloat(out, number);
        return true;
      }
      case IRNodeKind::ConstInt:
        // An unsigned literal carries its suffix, which every language here reads the same way.
        if (FamilyOf(node.type) == TypeFamily::Unsigned) {
          out->append(std::to_string(static_cast<uint32_t>(node.aux)));
          out->append("u");
        } else {
          out->append(std::to_string(static_cast<int32_t>(node.aux)));
        }
        return true;
      case IRNodeKind::ConstBool:
        out->append(node.aux != 0 ? "true" : "false");
        return true;
      case IRNodeKind::Compare: {
        // Every backend spells a comparison with the same infix symbol.
        const char* symbol = nullptr;
        switch (static_cast<IRCompareOp>(node.aux)) {
          case IRCompareOp::Equal:
            symbol = "==";
            break;
          case IRCompareOp::NotEqual:
            symbol = "!=";
            break;
          case IRCompareOp::Less:
            symbol = "<";
            break;
          case IRCompareOp::LessEqual:
            symbol = "<=";
            break;
          case IRCompareOp::Greater:
            symbol = ">";
            break;
          case IRCompareOp::GreaterEqual:
            symbol = ">=";
            break;
        }
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(" ");
        out->append(symbol);
        out->append(" ");
        if (!AppendValue(operands[1], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Derivative: {
        const auto op = static_cast<IRDerivativeOp>(node.aux);
        const char* name = nullptr;
        if (dialect_.language == ShaderLibraryLanguage::GLSL) {
          name = op == IRDerivativeOp::Dx ? "dFdx" : op == IRDerivativeOp::Dy ? "dFdy" : "fwidth";
        } else if (dialect_.language == ShaderLibraryLanguage::WGSL) {
          name = op == IRDerivativeOp::Dx ? "dpdx" : op == IRDerivativeOp::Dy ? "dpdy" : "fwidth";
        } else if (dialect_.language == ShaderLibraryLanguage::HLSL) {
          name = op == IRDerivativeOp::Dx ? "ddx" : op == IRDerivativeOp::Dy ? "ddy" : "fwidth";
        } else {
          // MSL spells the derivatives dfdx and dfdy, and measures the width the same way.
          name = op == IRDerivativeOp::Dx ? "dfdx" : op == IRDerivativeOp::Dy ? "dfdy" : "fwidth";
        }
        out->append(name);
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Logical: {
        const auto op = static_cast<IRLogicalOp>(node.aux);
        if (op == IRLogicalOp::Not) {
          out->append("(!");
          if (!AppendValue(operands[0], out)) {
            return false;
          }
          out->append(")");
          return true;
        }
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(op == IRLogicalOp::And ? " && " : " || ");
        if (!AppendValue(operands[1], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Swizzle:
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(".");
        out->append(SwizzleText(UnpackSwizzleMask(node.aux)));
        return true;
      case IRNodeKind::Construct: {
        const char* typeName = ValueTypeName(dialect_.language, node.type);
        if (typeName == nullptr) {
          return Fail("a constructor has no type name in the target language");
        }
        bool sameArgument = true;
        for (const auto operand : operands) {
          sameArgument = sameArgument && operand == operands[0];
        }
        // The one-operand spelling is a scalar broadcast (vec4(x)); repeating a vector operand is
        // component concatenation (vec4(a, a), a: vec2), which that spelling cannot express. MSL
        // accepts float4(float2) by zero-filling, so the wrong spelling would not even fail to
        // compile there.
        const auto dimension = SLTypeInfoOf(node.type).dimension;
        const bool scalarBroadcast = sameArgument && operands[0] < program_.values.size() &&
                                     TypeWidth(program_.values[operands[0]].type) == 1 &&
                                     dimension == 0;
        out->append(typeName);
        out->append("(");
        if (scalarBroadcast && dialect_.language != ShaderLibraryLanguage::HLSL) {
          if (!AppendValue(operands[0], out)) {
            return false;
          }
        } else {
          for (size_t k = 0; k < operands.size(); ++k) {
            if (k != 0) {
              out->append(", ");
            }
            if (!AppendValue(operands[k], out)) {
              return false;
            }
          }
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Binary: {
        const auto op = static_cast<IRBinaryOp>(node.aux);
        if (op == IRBinaryOp::Min || op == IRBinaryOp::Max) {
          out->append(op == IRBinaryOp::Min ? "min(" : "max(");
          if (!AppendValue(operands[0], out) || !AppendComma(out) ||
              !AppendValue(operands[1], out)) {
            return false;
          }
          out->append(")");
          return true;
        }
        const auto leftType = program_.values[operands[0]].type;
        const auto rightType = program_.values[operands[1]].type;
        const bool matrixProduct = op == IRBinaryOp::Mul &&
                                   dialect_.language == ShaderLibraryLanguage::HLSL &&
                                   (IsMatrixType(leftType) || IsMatrixType(rightType)) &&
                                   TypeWidth(leftType) > 1 && TypeWidth(rightType) > 1;
        if (matrixProduct) {
          // HLSL has no matrix-vector operator: `mat * vec` is a type error and the product is
          // spelled mul(). The operand order matches the SPIRV-Cross spelling (row-major matrix,
          // vector first): the two forms are mathematically equal but compile to different FMA
          // groupings, so only the same order reproduces the reference route's pixels.
          out->append("mul(");
          if (!AppendValue(operands[1], out) || !AppendComma(out) ||
              !AppendValue(operands[0], out)) {
            return false;
          }
          out->append(")");
          return true;
        }
        const char* symbol = nullptr;
        switch (op) {
          case IRBinaryOp::Add:
            symbol = "+";
            break;
          case IRBinaryOp::Sub:
            symbol = "-";
            break;
          case IRBinaryOp::Mul:
            symbol = "*";
            break;
          case IRBinaryOp::Div:
            symbol = "/";
            break;
          case IRBinaryOp::Rem:
            symbol = "%";
            break;
          case IRBinaryOp::BitAnd:
            symbol = "&";
            break;
          case IRBinaryOp::BitOr:
            symbol = "|";
            break;
          case IRBinaryOp::BitXor:
            symbol = "^";
            break;
          case IRBinaryOp::ShiftLeft:
            symbol = "<<";
            break;
          case IRBinaryOp::ShiftRight:
            symbol = ">>";
            break;
          case IRBinaryOp::Min:
          case IRBinaryOp::Max:
            break;
        }
        if (symbol == nullptr) {
          return Fail("the binary operator has no infix spelling");
        }
        const bool isShift = op == IRBinaryOp::ShiftLeft || op == IRBinaryOp::ShiftRight;
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(" ");
        out->append(symbol);
        out->append(" ");
        if (isShift && dialect_.shiftAmountCast != nullptr) {
          // The amount takes the cast the language asks for.
          out->append(dialect_.shiftAmountCast);
          out->append("(");
          if (!AppendValue(operands[1], out)) {
            return false;
          }
          out->append(")");
        } else if (!AppendValue(operands[1], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Math: {
        const auto op = static_cast<IRMathOp>(node.aux);
        if (op == IRMathOp::Negate) {
          out->append("(-");
          if (!AppendValue(operands[0], out)) {
            return false;
          }
          out->append(")");
          return true;
        }
        if (op == IRMathOp::Mat3FromMat4) {
          const char* typeName = ValueTypeName(dialect_.language, node.type);
          if (typeName == nullptr) {
            return Fail("the matrix narrowing has no type name in the target language");
          }
          out->append(typeName);
          out->append("(");
          if (dialect_.language == ShaderLibraryLanguage::GLSL) {
            // GLSL narrows a matrix constructor itself: mat3(m) takes the upper-left 3x3.
            if (!AppendValue(operands[0], out)) {
              return false;
            }
          } else {
            // The other languages have no narrowing constructor, so the first three columns, each
            // narrowed to its first three components, build the matrix explicitly. MSL spells a
            // column through the columns member; the rest index the matrix directly.
            const bool metal = dialect_.language == ShaderLibraryLanguage::MSL;
            for (size_t column = 0; column < 3; ++column) {
              if (column != 0) {
                out->append(", ");
              }
              if (!AppendValue(operands[0], out)) {
                return false;
              }
              out->append(metal ? ".columns[" : "[");
              out->append(std::to_string(column));
              out->append("].xyz");
            }
          }
          out->append(")");
          return true;
        }
        const char* name = nullptr;
        switch (op) {
          case IRMathOp::Floor:
            name = "floor";
            break;
          case IRMathOp::Sqrt:
            name = "sqrt";
            break;
          case IRMathOp::Cos:
            name = "cos";
            break;
          case IRMathOp::Sin:
            name = "sin";
            break;
          case IRMathOp::Atan2:
            name = dialect_.language == ShaderLibraryLanguage::GLSL ? "atan" : "atan2";
            break;
          case IRMathOp::Exp:
            name = "exp";
            break;
          case IRMathOp::Exp2:
            name = "exp2";
            break;
          case IRMathOp::Log:
            name = "log";
            break;
          case IRMathOp::Log2:
            name = "log2";
            break;
          case IRMathOp::Tan:
            name = "tan";
            break;
          case IRMathOp::Asin:
            name = "asin";
            break;
          case IRMathOp::Acos:
            name = "acos";
            break;
          case IRMathOp::Atan:
            name = "atan";
            break;
          case IRMathOp::Pow:
            name = "pow";
            break;
          case IRMathOp::SmoothStep:
            name = "smoothstep";
            break;
          case IRMathOp::Mix:
            name = "mix";
            break;
          case IRMathOp::InverseSqrt:
            // The reciprocal square root is spelled differently in every language.
            name = dialect_.language == ShaderLibraryLanguage::GLSL   ? "inversesqrt"
                   : dialect_.language == ShaderLibraryLanguage::WGSL ? "inverseSqrt"
                                                                      : "rsqrt";
            break;
          default:
            break;
        }
        if (name == nullptr) {
          return Fail("the math operation has no spelling in the target language");
        }
        out->append(name);
        out->append("(");
        for (size_t k = 0; k < operands.size(); ++k) {
          if (k != 0) {
            out->append(", ");
          }
          if (!AppendValue(operands[k], out)) {
            return false;
          }
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Convert: {
        const char* typeName = ValueTypeName(dialect_.language, node.type);
        if (typeName == nullptr) {
          return Fail("a conversion has no type name in the target language");
        }
        out->append(typeName);
        out->append("(");
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::Call: {
        const auto* desc = FindOperator(static_cast<OperatorID>(node.aux));
        if (desc == nullptr || desc->glslSymbol == nullptr) {
          return Fail("the operator has no text symbol");
        }
        out->append(CallSymbolName(dialect_.language, desc->glslSymbol));
        out->append("(");
        for (size_t k = 0; k < operands.size(); ++k) {
          const auto operand = operands[k];
          if (k != 0) {
            out->append(", ");
          }
          // The sampler pair follows the argument's kind; its printed text is never matched.
          if (program_.values[operand].kind == IRValueKind::Sampler) {
            if (names_[operand].empty()) {
              return Fail("a sampler argument has no name");
            }
            out->append(dialect_.samplerArguments(std::string(names_[operand])));
            continue;
          }
          if (!AppendValue(operand, out)) {
            return false;
          }
        }
        out->append(")");
        return true;
      }
      case IRNodeKind::SampleLod:
      case IRNodeKind::ImageFetch: {
        if (!dialect_.supportsRectOrExternalSampler &&
            static_cast<SLType>(node.aux) != SLType::Texture2DSampler) {
          return Fail("this language has no rectangle or external sampler read");
        }
        if (names_[operands[0]].empty()) {
          return Fail("a texture read has no sampler name");
        }
        std::string coordinate = {};
        std::string level = {};
        if (!AppendValue(operands[1], &coordinate) || !AppendValue(operands[2], &level)) {
          return false;
        }
        const bool explicitLevel = node.kind == IRNodeKind::SampleLod;
        const auto append = explicitLevel ? dialect_.appendSampleLod : dialect_.appendFetch;
        if (append == nullptr) {
          return Fail("this language has no explicit texture read");
        }
        append(out, std::string(names_[operands[0]]), coordinate, level);
        return true;
      }
      case IRNodeKind::TextureSize: {
        if (!dialect_.supportsRectOrExternalSampler &&
            static_cast<SLType>(node.aux) != SLType::Texture2DSampler) {
          return Fail("this language has no rectangle or external sampler read");
        }
        if (names_[operands[0]].empty()) {
          return Fail("a texture read has no sampler name");
        }
        std::string level = {};
        if (!AppendValue(operands[1], &level)) {
          return false;
        }
        if (dialect_.appendTextureSize == nullptr) {
          return Fail("this language has no texture size query");
        }
        dialect_.appendTextureSize(out, std::string(names_[operands[0]]), level);
        return true;
      }
      case IRNodeKind::SampleGrad: {
        if (!dialect_.supportsRectOrExternalSampler &&
            static_cast<SLType>(node.aux) != SLType::Texture2DSampler) {
          return Fail("this language has no rectangle or external sampler read");
        }
        if (names_[operands[0]].empty()) {
          return Fail("a texture read has no sampler name");
        }
        std::string coordinate = {};
        std::string dPdx = {};
        std::string dPdy = {};
        if (!AppendValue(operands[1], &coordinate) || !AppendValue(operands[2], &dPdx) ||
            !AppendValue(operands[3], &dPdy)) {
          return false;
        }
        if (dialect_.appendSampleGrad == nullptr) {
          return Fail("this language has no gradient texture read");
        }
        dialect_.appendSampleGrad(out, std::string(names_[operands[0]]), coordinate, dPdx, dPdy);
        return true;
      }
      case IRNodeKind::Sample: {
        if (!dialect_.supportsRectOrExternalSampler &&
            static_cast<SLType>(node.aux) != SLType::Texture2DSampler) {
          return Fail("this language has no rectangle or external sampler read");
        }
        if (names_[operands[0]].empty()) {
          return Fail("a texture read has no sampler name");
        }
        std::string coordinate = {};
        if (!AppendValue(operands[1], &coordinate)) {
          return false;
        }
        dialect_.appendSample(out, std::string(names_[operands[0]]), coordinate);
        return true;
      }
      case IRNodeKind::Builtin:
        out->append(ValueBuiltinName(dialect_.language, static_cast<IRBuiltin>(node.aux)));
        return true;
      case IRNodeKind::Index:
        if (!AppendValue(operands[0], out)) {
          return false;
        }
        out->append("[");
        if (!AppendValue(operands[1], out)) {
          return false;
        }
        out->append("]");
        return true;
      case IRNodeKind::ReadDestinationColor:
        out->append(CUSTOM_COLOR_OUTPUT_NAME);
        return true;
      default:
        return Fail("a node cannot print in place");
    }
  }

  static bool AppendComma(std::string* out) {
    out->append(", ");
    return true;
  }

  static bool IsMatrixType(SLType type) {
    return type == SLType::Float2x2 || type == SLType::Float3x3 || type == SLType::Float4x4;
  }

  bool AppendCondition(const IRNode& node, std::string* out) {
    const auto operands = OperandsOf(stage_, node);
    if (!AppendValue(operands[0], out)) {
      return false;
    }
    // The caller opens the if with its own parentheses, so the operands need no extra pair.
    switch (static_cast<IRConditionOp>(node.aux)) {
      case IRConditionOp::GreaterThanZero:
        out->append(" > 0.0");
        return true;
      case IRConditionOp::Equal:
        out->append(" == ");
        break;
      case IRConditionOp::NotEqual:
        out->append(" != ");
        break;
      case IRConditionOp::LessEqual:
        out->append(" <= ");
        break;
    }
    return AppendValue(operands[1], out);
  }

  // ── Declarations ────────────────────────────────────────────────────────────────────────────

  /// The indent a statement one level deeper carries.
  const char* IndentAt(size_t depth) {
    while (indents_.size() <= depth) {
      indents_.push_back(indents_.empty() ? std::string(dialect_.indent)
                                          : indents_.back() + dialect_.indent);
    }
    return indents_[depth].c_str();
  }

  /// Writes the head of a declaration whose initializer the caller appends. Every name the
  /// printer hands out is a whole string, so its view ends in a null byte.
  bool AppendDeclarationHead(std::string_view name, ValueID value, size_t depth) {
    const auto& info = program_.values[value];
    if (ValueTypeName(dialect_.language, info.type) == nullptr) {
      return Fail("a local has a type the body cannot declare");
    }
    dialect_.appendLocalDeclaration(out_, IndentAt(depth), name.data(), info.type, info.precision,
                                    "");
    return true;
  }

  /// Declares `name` and initializes it with the value.
  bool DeclareValue(ValueID value, std::string_view name, size_t depth) {
    if (!AppendDeclarationHead(name, value, depth)) {
      return false;
    }
    if (!AppendValue(value, out_)) {
      return false;
    }
    out_->append(";\n");
    return true;
  }

  /// Declares the node at `index` under `name`, spelling its expression once.
  bool DeclareNode(size_t index, std::string_view name, size_t depth) {
    const auto result = stage_.results[index];
    if (!AppendDeclarationHead(name, result, depth)) {
      return false;
    }
    if (!AppendExpression(index, out_)) {
      return false;
    }
    out_->append(";\n");
    return true;
  }

  /// Pins a value in a local of the printer's own naming, so a statement can spell it more than
  /// once without evaluating it twice.
  bool Pin(ValueID source, const char* prefix, std::string_view* name) {
    *name = pool_.Claim(prefix);
    return DeclareValue(source, *name, 0);
  }

  /// The name of the text variable a region value lowers to, minted on its first use.
  std::string_view TempName(uint32_t temp, ValueID hintValue) {
    const auto found = std::find_if(tempNames_.begin(), tempNames_.end(),
                                    [temp](const auto& entry) { return entry.first == temp; });
    if (found != tempNames_.end()) {
      return found->second;
    }
    const auto name = pool_.KeepOrGenerate(HintOf(hintValue));
    tempNames_.emplace_back(temp, name);
    return name;
  }

  /// Writes one assignment to a region value. A group of two or more reads its sources into fresh
  /// locals first, so a source that names another variable of the group still sees the value the
  /// group started with.
  bool AssignGroup(const std::vector<std::pair<std::string_view, ValueID>>& group, size_t depth) {
    if (group.size() > 1) {
      std::vector<std::string_view> sources = {};
      sources.reserve(group.size());
      for (const auto& [name, value] : group) {
        auto source = pool_.KeepOrGenerate(nullptr);
        if (!DeclareValue(value, source, depth)) {
          return false;
        }
        sources.push_back(source);
      }
      for (size_t index = 0; index < group.size(); ++index) {
        out_->append(IndentAt(depth));
        out_->append(group[index].first);
        out_->append(" = ");
        out_->append(sources[index]);
        out_->append(";\n");
      }
      return true;
    }
    for (const auto& [name, value] : group) {
      out_->append(IndentAt(depth));
      out_->append(name);
      out_->append(" = ");
      if (!AppendValue(value, out_)) {
        return false;
      }
      out_->append(";\n");
    }
    return true;
  }

  // ── One node ────────────────────────────────────────────────────────────────────────────────

  bool Emit(size_t index) {
    const auto& node = stage_.nodes[index];
    const auto operands = OperandsOf(stage_, node);
    switch (node.kind) {
      case IRNodeKind::IfBegin: {
        // The merges follow the end node the builder linked here; each declares its variable
        // ahead of the branch.
        const auto testCount = ConditionOperandCount(node);
        for (size_t k = testCount; k < operands.size(); ++k) {
          const auto mergeIndex = node.link + 1 + (k - testCount);
          if (mergeIndex >= stage_.nodes.size() ||
              stage_.nodes[mergeIndex].kind != IRNodeKind::IfMerge) {
            return Fail("a branch leaves fewer merges than its end declares");
          }
          const auto mergeValue = stage_.results[mergeIndex];
          const auto name = TempName(stage_.nodes[mergeIndex].temp, mergeValue);
          names_[mergeValue] = name;
          if (!DeclareValue(operands[k], name, 0)) {
            return false;
          }
        }
        out_->append(dialect_.indent);
        out_->append("if (");
        if (!AppendCondition(node, out_)) {
          return false;
        }
        out_->append(") {\n");
        return true;
      }
      case IRNodeKind::IfEnd: {
        std::vector<std::pair<std::string_view, ValueID>> group = {};
        for (size_t k = 0; k < operands.size(); ++k) {
          const auto mergeIndex = index + 1 + k;
          if (mergeIndex >= stage_.nodes.size() ||
              stage_.nodes[mergeIndex].kind != IRNodeKind::IfMerge) {
            return Fail("a branch end has fewer merges than it leaves values");
          }
          group.emplace_back(names_[stage_.results[mergeIndex]], operands[k]);
        }
        if (!AssignGroup(group, 0)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::ForBegin: {
        if (operands.size() < LOOP_HEADER_FIXED_OPERANDS) {
          return Fail("a loop header has no bounds");
        }
        // The counter is the first node the header creates.
        size_t counterIndex = index + 1;
        while (counterIndex < stage_.nodes.size() &&
               stage_.nodes[counterIndex].kind != IRNodeKind::LoopCounter) {
          ++counterIndex;
        }
        if (counterIndex >= stage_.nodes.size()) {
          return Fail("a loop header declares no counter");
        }
        const auto counterValue = stage_.results[counterIndex];
        const auto counter = pool_.KeepOrGenerate(HintOf(counterValue));
        names_[counterValue] = counter;
        for (size_t k = LOOP_HEADER_FIXED_OPERANDS; k < operands.size(); ++k) {
          const auto argValue = operands[k];
          const auto& argNode = NodeOf(argValue);
          if (argNode.kind != IRNodeKind::LoopArg) {
            return Fail("a loop header carries a value that is not a loop argument");
          }
          const auto& name = TempName(argNode.temp, argValue);
          names_[argValue] = name;
          if (!DeclareValue(OperandsOf(stage_, argNode)[0], name, 0)) {
            return false;
          }
        }
        std::string step = {};
        if (!AppendValue(operands[2], &step)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("for (");
        out_->append(dialect_.loopCounterPrefix);
        out_->append(counter);
        out_->append(" = ");
        if (!AppendValue(operands[0], out_)) {
          return false;
        }
        out_->append("; ");
        out_->append(counter);
        out_->append(" <= ");
        if (!AppendValue(operands[1], out_)) {
          return false;
        }
        out_->append("; ");
        // A step of one keeps the shorthand; any other step has to be spelled out or the loop would
        // silently run one iteration per increment.
        if (step != "1" || !dialect_.incrementShorthand) {
          out_->append(counter);
          out_->append(" += ");
          out_->append(step);
        } else {
          out_->append("++");
          out_->append(counter);
        }
        out_->append(") {\n");
        openLoops_.push_back(index);
        return true;
      }
      case IRNodeKind::ForEnd: {
        if (openLoops_.empty()) {
          return Fail("a loop end has no matching begin");
        }
        const auto begin = openLoops_.back();
        openLoops_.pop_back();
        const auto header = OperandsOf(stage_, stage_.nodes[begin]);
        if (LoopArgumentCount(stage_.nodes[begin]) != operands.size()) {
          return Fail("a loop end yields a different number of values than the loop carries");
        }
        std::vector<std::pair<std::string_view, ValueID>> group = {};
        for (size_t k = 0; k < operands.size(); ++k) {
          const auto argValue = header[LOOP_HEADER_FIXED_OPERANDS + k];
          const auto& argNode = NodeOf(argValue);
          const auto& name = TempName(argNode.temp, argValue);
          // The loop result of a changed argument reads the same variable after the loop.
          for (size_t result = index + 1; result < stage_.nodes.size(); ++result) {
            if (stage_.nodes[result].kind != IRNodeKind::LoopResult) {
              break;
            }
            if (stage_.nodes[result].aux == k) {
              names_[stage_.results[result]] = name;
            }
          }
          if (LoopYieldChanged(node, k)) {
            group.emplace_back(name, operands[k]);
          }
        }
        if (!AssignGroup(group, 0)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::StoreColorOutput:
        out_->append(dialect_.indent);
        out_->append(CUSTOM_COLOR_OUTPUT_NAME);
        out_->append(" = ");
        if (!AppendValue(operands[0], out_)) {
          return false;
        }
        out_->append(";\n");
        return true;
      case IRNodeKind::StorePosition: {
        if (dialect_.positionTarget == nullptr) {
          // The language keeps the position under its builtin name.
          out_->append(dialect_.indent);
          out_->append("gl_Position = ");
          if (!AppendValue(operands[0], out_)) {
            return false;
          }
          out_->append(";\n");
          return true;
        }
        if (!dialect_.flipPositionY) {
          out_->append(dialect_.indent);
          out_->append(dialect_.positionTarget);
          out_->append(" = ");
          if (!AppendValue(operands[0], out_)) {
            return false;
          }
          out_->append(";\n");
          return true;
        }
        // The store reads the source four times, so it is pinned in a local first.
        std::string_view source = {};
        if (!Pin(operands[0], "positionSource", &source)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append(dialect_.positionTarget);
        out_->append(" = ");
        out_->append(ValueTypeName(dialect_.language, SLType::Float4));
        out_->append("((");
        out_->append(source);
        out_->append(").x, -(");
        out_->append(source);
        out_->append(").y, (");
        out_->append(source);
        out_->append(").z, (");
        out_->append(source);
        out_->append(").w);\n");
        return true;
      }
      case IRNodeKind::StoreVarying:
        out_->append(dialect_.indent);
        out_->append(names_[operands[0]]);
        out_->append(" = ");
        if (!AppendValue(operands[1], out_)) {
          return false;
        }
        out_->append(";\n");
        return true;
      case IRNodeKind::Discard: {
        // The zero-coverage early-out: a fully transparent premultiplied source writes nothing, so
        // the pixel keeps the destination. The test reads three components, so the source is pinned
        // in a local here.
        std::string_view source = {};
        if (!Pin(operands[0], "discardSource", &source)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append("if (");
        out_->append(source);
        out_->append(".r <= 0.0 && ");
        out_->append(source);
        out_->append(".g <= 0.0 && ");
        out_->append(source);
        out_->append(".b <= 0.0) {\n");
        out_->append(dialect_.indent);
        out_->append(dialect_.indent);
        out_->append(dialect_.discardStatement);
        out_->append("\n");
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::BreakWhen: {
        if (openLoops_.empty()) {
          return Fail("a break has no open loop to leave");
        }
        const auto& beginNode = stage_.nodes[openLoops_.back()];
        const auto header = OperandsOf(stage_, beginNode);
        if (header.size() < LOOP_HEADER_FIXED_OPERANDS) {
          return Fail("a loop header has no bounds");
        }
        const auto testCount = ConditionOperandCount(node);
        if (operands.size() != testCount + LoopArgumentCount(beginNode)) {
          return Fail("a break leaves a different number of values than the loop carries");
        }
        // The IR records what each loop argument holds when the break leaves the loop, while the
        // text variable only learns a new value at the loop end. Writing it here is what keeps a
        // break that follows an assignment from leaving the previous iteration's value behind.
        std::vector<std::pair<std::string_view, ValueID>> group = {};
        for (size_t k = LOOP_HEADER_FIXED_OPERANDS; k < header.size(); ++k) {
          const auto argValue = header[k];
          const auto& argNode = NodeOf(argValue);
          if (argNode.kind != IRNodeKind::LoopArg) {
            return Fail("a loop header carries a value that is not a loop argument");
          }
          const auto exitValue = operands[testCount + k - LOOP_HEADER_FIXED_OPERANDS];
          // The argument's own value is what its variable already holds, whatever the iteration: a
          // loop argument prints as the variable, so the two are one storage.
          if (exitValue == argValue) {
            continue;
          }
          group.emplace_back(TempName(argNode.temp, argValue), exitValue);
        }
        out_->append(dialect_.indent);
        out_->append("if (");
        if (!AppendCondition(node, out_)) {
          return false;
        }
        out_->append(") {\n");
        if (!AssignGroup(group, 1)) {
          return false;
        }
        out_->append(dialect_.indent);
        out_->append(dialect_.indent);
        out_->append(dialect_.breakStatement);
        out_->append("\n");
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      case IRNodeKind::DiscardWhen: {
        out_->append(dialect_.indent);
        out_->append("if (");
        if (!AppendCondition(node, out_)) {
          return false;
        }
        out_->append(") {\n");
        out_->append(dialect_.indent);
        out_->append(dialect_.indent);
        out_->append(dialect_.discardStatement);
        out_->append("\n");
        out_->append(dialect_.indent);
        out_->append("}\n");
        return true;
      }
      default:
        break;
    }
    // Every other kind produces a value: a region value is named by the node that opens its region,
    // and a pure value is declared here when it may not print in place.
    const auto result = stage_.results[index];
    if (result == INVALID_VALUE_ID || IsRegionValue(node.kind)) {
      return true;
    }
    if (node.kind == IRNodeKind::ReadDestinationColor) {
      // Every read of the framebuffer color spells the name the shell binds.
      names_[result] = CUSTOM_COLOR_OUTPUT_NAME;
      return true;
    }
    if (!Declared(node, result)) {
      return true;
    }
    names_[result] = pool_.KeepOrGenerate(HintOf(result));
    return DeclareNode(index, names_[result], 0);
  }

  const ProgramIR& program_;
  const StageIR& stage_;
  const TextDialect& dialect_;
  std::string* out_ = nullptr;
  /// The spelling of each value: an interface name, a kept debug name or a minted one. Views
  /// into the program, the dialect or the pool's own storage.
  std::vector<std::string_view> names_ = {};
  std::vector<std::pair<uint32_t, std::string_view>> tempNames_ = {};
  std::vector<size_t> openLoops_ = {};
  std::vector<std::string> indents_ = {};
  NamePool pool_ = {};
  std::string* error_ = nullptr;
};

}  // namespace

bool ProgramBodyPrinter::Print(const ProgramIR& program, const TextDialect& dialect,
                               std::string* vertexBody, std::string* fragmentBody,
                               std::string* error) {
  return StagePrinter(program, ShaderStage::Vertex, dialect, vertexBody, error).Run() &&
         StagePrinter(program, ShaderStage::Fragment, dialect, fragmentBody, error).Run();
}

}  // namespace tgfx
