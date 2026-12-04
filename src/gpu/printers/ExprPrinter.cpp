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
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

constexpr size_t kFloatTextSize = 32;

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
  char buffer[kFloatTextSize] = {};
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

/// The channel selection a read applies to its result. The 2D reader carries it as a code
/// argument; the rect and external readers take no code, so the same selection rides as a suffix.
const char* ReadSwizzleSuffix(int32_t code) {
  switch (code) {
    case 1:
      return ".rrrr";
    case 2:
      return ".rrra";
    case 3:
      return ".rgrg";
    case 4:
      return ".aaaa";
    case 5:
      return ".bgra";
    default:
      return "";
  }
}

bool AppendValue(const ProgramIR& program, const ValueNames& names, const StagedExprs& staged,
                 ShaderLibraryLanguage language, ValueID value, std::string* out,
                 std::string* error);

/// The declared name of a resource, a local or a staged expression.
bool AppendName(const ProgramIR& program, const ValueNames& names, ValueID value,
                std::string* out, std::string* error) {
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
                           ShaderLibraryLanguage language, ValueID sampler, std::string* out,
                           std::string* error) {
  std::string name = {};
  if (!AppendName(program, names, sampler, &name, error)) {
    return false;
  }
  out->append(SamplerCallArguments(language, name));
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
  ShaderLibraryLanguage language;
  const IRExpr& expr;
  std::string* out;
  std::string* error;

  bool append(ValueID value) const {
    return AppendValue(program, names, staged, language, value, out, error);
  }

  bool appendComma() const {
    out->append(", ");
    return true;
  }

  bool operator()(const SwizzleData& data) const {
    if (data.args.size() != 1) {
      return Fail(error, "a component selection needs one operand");
    }
    if (!append(data.args[0])) {
      return false;
    }
    out->append(".");
    out->append(SwizzleText(data.mask));
    return true;
  }

  bool operator()(const ConstructData& data) const {
    const char* typeName = ValueTypeName(language, expr.type);
    if (typeName == nullptr) {
      return Fail(error, "a construct expression has no type name in the target language");
    }
    if (data.args.empty()) {
      return Fail(error, "a construct expression has no arguments");
    }
    bool sameArgument = true;
    for (const auto argument : data.args) {
      sameArgument = sameArgument && argument == data.args[0];
    }
    out->append(typeName);
    out->append("(");
    // GLSL, MSL and WGSL splat a single argument across the constructor's components; HLSL has
    // no such form (float4(1.0) is "incorrect number of arguments"), so every argument is
    // spelled there.
    if (sameArgument && language != ShaderLibraryLanguage::HLSL) {
      if (!append(data.args[0])) {
        return false;
      }
    } else {
      for (size_t index = 0; index < data.args.size(); ++index) {
        if (index != 0) {
          out->append(", ");
        }
        if (!append(data.args[index])) {
          return false;
        }
      }
    }
    out->append(")");
    return true;
  }

  bool operator()(const BinaryData& data) const {
    if (data.args.size() != 2) {
      return Fail(error, "a binary expression needs two operands");
    }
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
    const bool matrixProduct =
        data.op == IRBinaryOp::Mul && language == ShaderLibraryLanguage::HLSL &&
        (IsMatrix(program.values[data.args[0]].type) ||
         IsMatrix(program.values[data.args[1]].type));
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

  bool operator()(const TernaryData& data) const {
    if (data.op != IRTernaryOp::Clamp || data.args.size() != 3) {
      return Fail(error, "the ternary operation has no spelling");
    }
    // The languages without the scalar-bounds overloads of the clamp builtin cast each bound up
    // to the value's type, the widening GLSL carries for free.
    const bool castBounds = CastsScalarBoundsToVector(language) &&
                            program.values[data.args[1]].type == SLType::Float &&
                            expr.type != SLType::Float;
    const char* typeName = ValueTypeName(language, expr.type);
    if (castBounds && typeName == nullptr) {
      return Fail(error, "a clamp has no bound type in the target language");
    }
    out->append("clamp(");
    if (!append(data.args[0])) {
      return false;
    }
    for (size_t index = 1; index < 3; ++index) {
      if (!appendComma()) {
        return false;
      }
      if (castBounds) {
        out->append(typeName);
        out->append("(");
      }
      if (!append(data.args[index])) {
        return false;
      }
      if (castBounds) {
        out->append(")");
      }
    }
    out->append(")");
    return true;
  }

  bool operator()(const CallData& data) const {
    const auto* desc = FindOperator(data.op);
    if (desc == nullptr || desc->glslSymbol == nullptr) {
      return Fail(error, "the operator has no text symbol");
    }
    if (data.args.size() != desc->params.size()) {
      return Fail(error, "the operator argument count does not match the manifest");
    }
    out->append(CallSymbolName(language, desc->glslSymbol));
    out->append("(");
    for (size_t index = 0; index < data.args.size(); ++index) {
      const auto argument = data.args[index];
      if (index != 0 && !appendComma()) {
        return false;
      }
      // The sampler pair follows the argument's kind; its printed text is never matched.
      if (argument < program.values.size() &&
          program.values[argument].kind == IRValueKind::Sampler) {
        if (!AppendSamplerArgument(program, names, language, argument, out, error)) {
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
    if (data.args.size() != 2) {
      return Fail(error, "a texture sample needs a sampler and a coordinate");
    }
    // The rect and external readers take the sampler and coordinate alone: no sampler pair and
    // no swizzle code. The channel selection they cannot carry rides as a suffix.
    const char* reader = "tgfxTextureSample";
    if (data.samplerType == SLType::Texture2DRectSampler) {
      reader = "tgfxTextureSampleRect";
    } else if (data.samplerType == SLType::TextureExternalSampler) {
      reader = "tgfxTextureSampleExternal";
    }
    const bool plain2D = data.samplerType == SLType::Texture2DSampler;
    out->append(CallSymbolName(language, reader));
    out->append("(");
    if (plain2D) {
      if (!AppendSamplerArgument(program, names, language, data.args[0], out, error)) {
        return false;
      }
    } else if (!AppendName(program, names, data.args[0], out, error)) {
      return false;
    }
    if (!appendComma() || !append(data.args[1])) {
      return false;
    }
    if (plain2D) {
      // A plain sample (no swizzle code recorded) reads the sampler's own channels, which the
      // shared reader expresses with the identity swizzle code.
      out->append(", ");
      out->append(std::to_string(data.swizzleCode < 0 ? 0 : data.swizzleCode));
    }
    out->append(")");
    if (!plain2D) {
      out->append(ReadSwizzleSuffix(data.swizzleCode));
    }
    return true;
  }

  bool operator()(const BuiltinData& data) const {
    out->append(ValueBuiltinName(language, data.builtin));
    return true;
  }

  bool operator()(const ConvertData& data) const {
    if (data.args.size() != 1) {
      return Fail(error, "a conversion needs one source");
    }
    // The conversion cast is the type name itself in every language, so the shared table spells
    // it and no branch on the language stays here.
    const char* typeName = ValueTypeName(language, expr.type);
    if (typeName == nullptr) {
      return Fail(error, "a conversion has no type name in the target language");
    }
    out->append(typeName);
    out->append("(");
    if (!append(data.args[0])) {
      return false;
    }
    out->append(")");
    return true;
  }

  bool operator()(const IndexData& data) const {
    if (data.args.size() != 2) {
      return Fail(error, "an array element needs an array and an index");
    }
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
                      ShaderLibraryLanguage language, ValueID value, std::string* out,
                      std::string* error) {
  const auto& irValue = program.values[value];
  if (irValue.definingExpr == INVALID_EXPR_ID || irValue.definingExpr >= program.exprs.size()) {
    return Fail(error, "an expression value has no definition");
  }
  const auto& expr = program.exprs[irValue.definingExpr];
  return VisitExpr(expr, ExpressionPrinter{program, names, staged, language, expr, out, error});
}

bool AppendValue(const ProgramIR& program, const ValueNames& names, const StagedExprs& staged,
                 ShaderLibraryLanguage language, ValueID value, std::string* out,
                 std::string* error) {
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
    return AppendExpression(program, names, staged, language, value, out, error);
  }
  return AppendName(program, names, value, out, error);
}

}  // namespace

bool ExprPrinter::Append(const ProgramIR& program, const ValueNames& names,
                         const StagedExprs& staged, ShaderLibraryLanguage language, ValueID value,
                         std::string* out, std::string* error) {
  return AppendValue(program, names, staged, language, value, out, error);
}

}  // namespace tgfx
