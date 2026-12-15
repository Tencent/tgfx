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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "ExprPrinter.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include "gpu/ir/IRTypeRules.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t FLOAT_TEXT_SIZE = 32;

bool Fail(std::string* error, const char* message) {
  if (error != nullptr) {
    *error = message;
  }
  return false;
}

bool IsStaged(const StagedExprs& staged, ValueID value) {
  return value < staged.size() && staged[value] != 0;
}

bool IsMatrix(SLType type) {
  return type == SLType::Float2x2 || type == SLType::Float3x3 || type == SLType::Float4x4;
}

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

bool AppendValue(const ProgramIR& program, const ValueNames& names, const StagedExprs& staged,
                 const TextDialect& dialect, ValueID value, std::string* out, std::string* error);

/// The declared name of a resource, a local or a staged expression.
bool AppendName(const ProgramIR& program, const ValueNames& names, ValueID value, std::string* out,
                std::string* error) {
  // The sampler argument, the texture read and the index payload reach the name directly, so the
  // bound check lives here: every path that spells a value by name goes through it.
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    return Fail(error, "the value has an invalid id");
  }
  const auto& irValue = program.values[value];
  if (value < names.size() && !names[value].empty()) {
    out->append(names[value]);
    return true;
  }
  // An empty table means the caller spells the names itself; the debug name is then the spelling.
  if (names.empty() && !irValue.debugName.empty()) {
    out->append(irValue.debugName);
    return true;
  }
  if (error != nullptr) {
    *error = "a value has no printable name (id=" + std::to_string(value) +
             ", type=" + std::to_string(static_cast<int>(irValue.type)) +
             ", kind=" + std::to_string(static_cast<int>(irValue.kind)) + ")";
  }
  return false;
}

/// The name a sampler is called through: one value in the IR, a texture and a sampler state in
/// the languages that address them separately.
bool AppendSamplerArgument(const ProgramIR& program, const ValueNames& names,
                           const TextDialect& dialect, ValueID sampler, std::string* out,
                           std::string* error) {
  std::string name = {};
  if (!AppendName(program, names, sampler, &name, error)) {
    return false;
  }
  out->append(dialect.samplerArguments(name));
  return true;
}

/// The literal of a constant: an integer prints its bits, a float prints exactly and never a
/// non-finite value.
bool AppendConstant(const ProgramIR& program, const IRValue& value, std::string* out,
                    std::string* error) {
  if (value.definingExpr >= program.exprs.size()) {
    return Fail(error, "a constant has no defining expression");
  }
  const auto& constant = program.exprs[value.definingExpr];
  if (const auto* intConstant = ExprData<IntConstantData>(constant)) {
    out->append(std::to_string(static_cast<int32_t>(intConstant->bits)));
    return true;
  }
  const auto* floatConstant = ExprData<FloatConstantData>(constant);
  if (floatConstant == nullptr) {
    return Fail(error, "a constant has an unsupported expression");
  }
  float number = 0.0f;
  static_assert(sizeof(number) == sizeof(floatConstant->bits));
  std::memcpy(&number, &floatConstant->bits, sizeof(number));
  if (!std::isfinite(number)) {
    return Fail(error, "a non-finite float cannot be emitted as text");
  }
  AppendFloat(out, number);
  return true;
}

/// One expression payload per overload. The visitor fails the compile for a payload type that has
/// no overload, so a new expression kind cannot slip past the printer unnoticed.
struct ExpressionPrinter {
  const ProgramIR& program;
  const ValueNames& names;
  const StagedExprs& staged;
  const TextDialect& dialect;
  const IRExpr& expr;
  std::string* out;
  std::string* error;

  bool append(ValueID value) const {
    return AppendValue(program, names, staged, dialect, value, out, error);
  }

  bool appendComma() const {
    out->append(", ");
    return true;
  }

  bool operator()(const SwizzleData& data) const {
    if (data.source == INVALID_VALUE_ID) {
      return Fail(error, "a component selection needs one operand");
    }
    if (!append(data.source)) {
      return false;
    }
    out->append(".");
    out->append(SwizzleText(data.mask));
    return true;
  }

  bool operator()(const ConstructData&) const {
    const char* typeName = ValueTypeName(dialect.language, expr.type);
    if (typeName == nullptr) {
      return Fail(error, "a construct expression has no type name in the target language");
    }
    const auto arguments = ExprArgs(program, expr);
    if (arguments.empty()) {
      return Fail(error, "a construct expression has no arguments");
    }
    bool sameArgument = true;
    for (const auto argument : arguments) {
      sameArgument = sameArgument && argument == arguments[0];
    }
    // The one-operand spelling is a scalar broadcast (vec4(x)); repeating a vector operand is
    // component concatenation (vec4(a, a), a: vec2), which that spelling cannot express. MSL
    // accepts float4(float2) by zero-filling, so the wrong spelling would not even fail to compile
    // there.
    const size_t dimension = SLTypeInfoOf(expr.type).dimension;
    const bool scalarBroadcast =
        sameArgument && arguments[0] != INVALID_VALUE_ID && arguments[0] < program.values.size() &&
        TypeWidth(program.values[arguments[0]].type) == 1 && dimension == 0;
    out->append(typeName);
    out->append("(");
    // HLSL fills a matrix row by row, so the IR's column order builds the transpose. That is the
    // orientation row_major uniforms and mul(vector, matrix) already consume; a second transpose
    // here would turn every non-symmetric matrix product into G^T * v.
    if (scalarBroadcast && dialect.language != ShaderLibraryLanguage::HLSL) {
      if (!append(arguments[0])) {
        return false;
      }
    } else {
      for (size_t index = 0; index < arguments.size(); ++index) {
        if (index != 0) {
          out->append(", ");
        }
        if (!append(arguments[index])) {
          return false;
        }
      }
    }
    out->append(")");
    return true;
  }

  bool operator()(const BinaryData& data) const {
    if (data.op == IRBinaryOp::Min || data.op == IRBinaryOp::Max) {
      out->append(data.op == IRBinaryOp::Min ? "min(" : "max(");
      if (!append(data.args[0]) || !appendComma() || !append(data.args[1])) {
        return false;
      }
      out->append(")");
      return true;
    }
    // HLSL has no matrix-vector operator: `mat * vec` is a type error and the product is spelled
    // mul(). The operand order matches the SPIRV-Cross spelling (row-major matrix, vector
    // first): the two forms are mathematically equal but compile to different FMA groupings, so
    // only the same order reproduces the reference route's pixels bit for bit.
    const auto leftType = program.values[data.args[0]].type;
    const auto rightType = program.values[data.args[1]].type;
    const bool matrixProduct = data.op == IRBinaryOp::Mul &&
                               dialect.language == ShaderLibraryLanguage::HLSL &&
                               (IsMatrix(leftType) || IsMatrix(rightType)) &&
                               TypeWidth(leftType) > 1 && TypeWidth(rightType) > 1;
    const char* symbol = nullptr;
    switch (data.op) {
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
      case IRBinaryOp::Min:
      case IRBinaryOp::Max:
        break;
    }
    if (matrixProduct) {
      out->append("mul(");
      if (!append(data.args[1]) || !appendComma() || !append(data.args[0])) {
        return false;
      }
      out->append(")");
      return true;
    }
    if (symbol == nullptr) {
      // The min and max forms return above; reaching this point means a new binary op landed
      // without a spelling, and an empty symbol would build garbage instead of failing.
      return Fail(error, "the binary operator has no infix spelling");
    }
    out->append("(");
    if (!append(data.args[0])) {
      return false;
    }
    out->append(" ");
    out->append(symbol);
    out->append(" ");
    if (!append(data.args[1])) {
      return false;
    }
    out->append(")");
    return true;
  }

  bool operator()(const CallData& data) const {
    const auto* desc = FindOperator(data.op);
    if (desc == nullptr || desc->glslSymbol == nullptr) {
      return Fail(error, "the operator has no text symbol");
    }
    const auto arguments = ExprArgs(program, expr);
    if (arguments.size() != desc->params.size()) {
      return Fail(error, "the operator argument count does not match the manifest");
    }
    out->append(CallSymbolName(dialect.language, desc->glslSymbol));
    out->append("(");
    for (size_t index = 0; index < arguments.size(); ++index) {
      const auto argument = arguments[index];
      if (index != 0 && !appendComma()) {
        return false;
      }
      // The sampler pair follows the argument's kind; its printed text is never matched.
      if (argument < program.values.size() &&
          program.values[argument].kind == IRValueKind::Sampler) {
        if (!AppendSamplerArgument(program, names, dialect, argument, out, error)) {
          return false;
        }
        continue;
      }
      if (!append(argument)) {
        return false;
      }
    }
    out->append(")");
    return true;
  }

  bool operator()(const SampleData& data) const {
    // The IR node carries the read itself: the sampler and the coordinate. Only GLSL spells a
    // rectangle or an external read; the other languages reject it rather than sampling the
    // texture as a 2D one, which would read the wrong data without a diagnostic.
    if (!dialect.supportsRectOrExternalSampler && data.samplerType != SLType::Texture2DSampler) {
      return Fail(error, "this language has no rectangle or external sampler read");
    }
    std::string sampler = {};
    std::string coord = {};
    if (!AppendName(program, names, data.args[0], &sampler, error) ||
        !AppendValue(program, names, staged, dialect, data.args[1], &coord, error)) {
      return false;
    }
    // The coordinate may be an expression, so it expands first; the dialect then spells the read
    // around the two texts.
    dialect.appendSample(out, sampler, coord);
    return true;
  }

  bool operator()(const BuiltinData& data) const {
    out->append(ValueBuiltinName(dialect.language, data.builtin));
    return true;
  }

  bool operator()(const ConvertData& data) const {
    if (data.source == INVALID_VALUE_ID) {
      return Fail(error, "a conversion needs one source");
    }
    // The conversion cast is the type name itself in every language, so the shared table spells
    // it and no branch on the language stays here.
    const char* typeName = ValueTypeName(dialect.language, expr.type);
    if (typeName == nullptr) {
      return Fail(error, "a conversion has no type name in the target language");
    }
    out->append(typeName);
    out->append("(");
    if (!append(data.source)) {
      return false;
    }
    out->append(")");
    return true;
  }

  bool operator()(const IndexData& data) const {
    if (!AppendName(program, names, data.args[0], out, error)) {
      return false;
    }
    out->append("[");
    if (!append(data.args[1])) {
      return false;
    }
    out->append("]");
    return true;
  }

  bool operator()(const FloatConstantData&) const {
    return Fail(error, "a constant is spelled by its value, never as an expression");
  }

  bool operator()(const IntConstantData&) const {
    return Fail(error, "a constant is spelled by its value, never as an expression");
  }
};

bool AppendExpression(const ProgramIR& program, const ValueNames& names, const StagedExprs& staged,
                      const TextDialect& dialect, ValueID value, std::string* out,
                      std::string* error) {
  const auto& irValue = program.values[value];
  if (irValue.definingExpr == INVALID_EXPR_ID || irValue.definingExpr >= program.exprs.size()) {
    return Fail(error, "an expression value has no definition");
  }
  const auto& expr = program.exprs[irValue.definingExpr];
  return VisitExpr(expr, ExpressionPrinter{program, names, staged, dialect, expr, out, error});
}

bool AppendValue(const ProgramIR& program, const ValueNames& names, const StagedExprs& staged,
                 const TextDialect& dialect, ValueID value, std::string* out, std::string* error) {
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    return Fail(error, "the value has an invalid id");
  }
  const auto& irValue = program.values[value];
  if (irValue.kind == IRValueKind::Constant) {
    return AppendConstant(program, irValue, out, error);
  }
  // A staged expression reads through the local the body declared ahead of its first use; every
  // other expression expands in place.
  if (irValue.kind == IRValueKind::Expr && !IsStaged(staged, value)) {
    return AppendExpression(program, names, staged, dialect, value, out, error);
  }
  return AppendName(program, names, value, out, error);
}

}  // namespace

bool ExprPrinter::AppendCondition(const ProgramIR& program, const ValueNames& names,
                                  const StagedExprs& staged, const TextDialect& dialect,
                                  const IRStatement& statement, std::string* out,
                                  std::string* error) {
  if (!AppendValue(program, names, staged, dialect, statement.src, out, error)) {
    return false;
  }
  // The caller opens the if with its own parentheses, so the operands need no extra pair.
  const char* spelling = " != ";
  switch (statement.condOp) {
    case IRConditionOp::GreaterThanZero:
      out->append(" > 0.0");
      return true;
    case IRConditionOp::Equal:
      spelling = " == ";
      break;
    case IRConditionOp::NotEqual:
      break;
    case IRConditionOp::LessEqual:
      spelling = " <= ";
      break;
  }
  out->append(spelling);
  return AppendValue(program, names, staged, dialect, statement.condRight, out, error);
}

bool ExprPrinter::Append(const ProgramIR& program, const ValueNames& names,
                         const StagedExprs& staged, const TextDialect& dialect, ValueID value,
                         std::string* out, std::string* error) {
  return AppendValue(program, names, staged, dialect, value, out, error);
}

}  // namespace tgfx
