/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GLSLOperatorEmitter.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

bool Fail(std::string* error, const char* message) {
  if (error != nullptr) {
    *error = message;
  }
  return false;
}

std::string FormatFloat(float value) {
  char buffer[32] = {};
  std::snprintf(buffer, sizeof(buffer), "%.9g", value);
  std::string text = buffer;
  if (text.find_first_of(".eE") == std::string::npos) {
    text += ".0";
  }
  return text;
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

bool ValueName(const ProgramIR& program, const ValueNames& names, ValueID id, std::string* name,
               std::string* error, ShaderLibraryLanguage language);
bool EmitExpression(const ProgramIR& program, const ValueNames& names, ValueID id,
                    std::string* expression, std::string* error, ShaderLibraryLanguage language);

bool ValueName(const ProgramIR& program, const ValueNames& names, ValueID id, std::string* name,
               std::string* error, ShaderLibraryLanguage language) {
  if (id == INVALID_VALUE_ID || id >= program.values.size()) {
    return Fail(error, "an operator argument has an invalid value");
  }
  const auto& value = program.values[id];
  if (value.kind == IRValueKind::Constant) {
    if (value.definingExpr >= program.exprs.size()) {
      return Fail(error, "a constant has no defining expression");
    }
    const auto& constant = program.exprs[value.definingExpr];
    if (const auto* intConstant = ExprData<IntConstantData>(constant)) {
      *name = std::to_string(static_cast<int32_t>(intConstant->bits));
      return true;
    }
    const auto* floatConstant = ExprData<FloatConstantData>(constant);
    if (floatConstant == nullptr) {
      return Fail(error, "a constant has an unsupported expression");
    }
    float valueAsFloat = 0.0f;
    static_assert(sizeof(valueAsFloat) == sizeof(floatConstant->bits));
    std::memcpy(&valueAsFloat, &floatConstant->bits, sizeof(valueAsFloat));
    if (!std::isfinite(valueAsFloat)) {
      return Fail(error, "a non-finite float cannot be emitted as GLSL");
    }
    *name = FormatFloat(valueAsFloat);
    return true;
  }
  if (!names.empty() && id < names.size() && !names[id].empty()) {
    *name = names[id];
    return true;
  }
  // No table means the caller prints for itself (a build-time expression probe): the debug
  // name is all it has, and it is exactly what the caller passed in.
  if (!value.debugName.empty()) {
    *name = value.debugName;
    return true;
  }
  if (value.kind == IRValueKind::Expr) {
    return EmitExpression(program, names, id, name, error, language);
  }
  if (error != nullptr) {
    *error = "an operator argument has no printable name (id=" + std::to_string(id) +
             ", type=" + std::to_string(static_cast<int>(value.type)) +
             ", kind=" + std::to_string(static_cast<int>(value.kind)) + ")";
  }
  return false;
}

bool EmitExpression(const ProgramIR& program, const ValueNames& names, ValueID id,
                    std::string* expression, std::string* error, ShaderLibraryLanguage language) {
  const auto& value = program.values[id];
  if (value.definingExpr == INVALID_EXPR_ID || value.definingExpr >= program.exprs.size()) {
    return Fail(error, "an operator argument expression has no definition");
  }
  const auto& expr = program.exprs[value.definingExpr];
  // One overload per payload type: a new payload type without an overload fails the compile here.
  struct PayloadPrinter {
    const ProgramIR& program;
    const ValueNames& names;
    const IRExpr& expr;
    ValueID id = INVALID_VALUE_ID;
    ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
    std::string* expression = nullptr;
    std::string* error = nullptr;

    bool operator()(const SwizzleData& data) const {
      std::string source = {};
      if (!GLSLOperatorEmitter::EmitValue(program, names, data.args[0], &source, error, language)) {
        return false;
      }
      *expression = source + "." + SwizzleText(data.mask);
      return true;
    }

    bool operator()(const ConstructData& data) const {
      const char* typeName = ValueTypeName(language, expr.type);
      if (typeName == nullptr) {
        return Fail(error, "a construct expression has no GLSL type");
      }
      std::vector<std::string> args(data.args.size());
      bool sameArgument = true;
      for (size_t index = 0; index < data.args.size(); ++index) {
        if (!GLSLOperatorEmitter::EmitValue(program, names, data.args[index], &args[index], error,
                                            language)) {
          return false;
        }
        if (index != 0 && data.args[index] != data.args[0]) {
          sameArgument = false;
        }
      }
      std::string out = typeName;
      out += "(";
      if (data.args.empty()) {
        return Fail(error, "a construct expression has no arguments");
      }
      // GLSL, MSL and WGSL splat a single argument across the constructor's components; HLSL has
      // no such form (float4(1.0) is "incorrect number of arguments"), so every argument is
      // spelled there.
      if (sameArgument && language != ShaderLibraryLanguage::HLSL) {
        out += args[0];
      } else {
        for (size_t index = 0; index < args.size(); ++index) {
          if (index != 0) {
            out += ", ";
          }
          out += args[index];
        }
      }
      out += ")";
      *expression = std::move(out);
      return true;
    }

    bool operator()(const ConvertData& data) const {
      if (data.args.size() != 1) {
        return Fail(error, "a conversion needs one source");
      }
      std::string source = {};
      if (!GLSLOperatorEmitter::EmitValue(program, names, data.args[0], &source, error, language)) {
        return false;
      }
      // The conversion cast is the type name itself in every language, so the shared table
      // spells it and no branch on the language stays here.
      const char* typeName = ValueTypeName(language, expr.type);
      if (typeName == nullptr) {
        return Fail(error, "a conversion has no type name in the target language");
      }
      *expression = std::string(typeName) + "(" + source + ")";
      return true;
    }

    bool operator()(const TernaryData& data) const {
      std::string value = {};
      std::string low = {};
      std::string high = {};
      if (!GLSLOperatorEmitter::EmitValue(program, names, data.args[0], &value, error, language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, data.args[1], &low, error, language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, data.args[2], &high, error, language)) {
        return false;
      }
      // The languages without the scalar-bounds overloads of the clamp builtin cast each bound up
      // to the value's type, the widening GLSL carries for free.
      if (CastsScalarBoundsToVector(language) &&
          program.values[data.args[1]].type == SLType::Float && expr.type != SLType::Float) {
        const char* typeName = ValueTypeName(language, expr.type);
        if (typeName == nullptr) {
          return Fail(error, "a clamp has no bound type in the target language");
        }
        low = std::string(typeName) + "(" + low + ")";
        high = std::string(typeName) + "(" + high + ")";
      }
      *expression = "clamp(" + value + ", " + low + ", " + high + ")";
      return true;
    }

    bool operator()(const IndexData& data) const {
      if (data.args.size() != 2) {
        return Fail(error, "an array element needs an array and an index");
      }
      std::string base = {};
      std::string element = {};
      if (!ValueName(program, names, data.args[0], &base, error, language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, data.args[1], &element, error,
                                          language)) {
        return false;
      }
      *expression = base + "[" + element + "]";
      return true;
    }

    bool operator()(const BinaryData& data) const {
      std::string left = {};
      std::string right = {};
      if (!GLSLOperatorEmitter::EmitValue(program, names, data.args[0], &left, error, language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, data.args[1], &right, error, language)) {
        return false;
      }
      if (data.op == IRBinaryOp::Min || data.op == IRBinaryOp::Max) {
        *expression =
            std::string(data.op == IRBinaryOp::Min ? "min(" : "max(") + left + ", " + right + ")";
        return true;
      }
      // HLSL has no matrix-vector operator: `mat * vec` is a type error and the product is spelled
      // mul(). The operand order matches the SPIRV-Cross spelling (row-major matrix, vector
      // first): the two forms are mathematically equal but compile to different FMA groupings, so
      // only the same order reproduces the reference route's pixels bit for bit.
      if (data.op == IRBinaryOp::Mul && language == ShaderLibraryLanguage::HLSL) {
        const auto leftType =
            data.args[0] < program.values.size() ? program.values[data.args[0]].type : SLType::Void;
        const auto rightType =
            data.args[1] < program.values.size() ? program.values[data.args[1]].type : SLType::Void;
        const bool leftMatrix = leftType == SLType::Float2x2 || leftType == SLType::Float3x3 ||
                                leftType == SLType::Float4x4;
        const bool rightMatrix = rightType == SLType::Float2x2 || rightType == SLType::Float3x3 ||
                                 rightType == SLType::Float4x4;
        if (leftMatrix || rightMatrix) {
          *expression = "mul(" + right + ", " + left + ")";
          return true;
        }
      }
      const char* op = nullptr;
      switch (data.op) {
        case IRBinaryOp::Add:
          op = "+";
          break;
        case IRBinaryOp::Sub:
          op = "-";
          break;
        case IRBinaryOp::Mul:
          op = "*";
          break;
        case IRBinaryOp::Div:
          op = "/";
          break;
        case IRBinaryOp::Min:
        case IRBinaryOp::Max:
          // The min/max forms return before this switch; reaching them here means a new binary op
          // landed without a spelling, and an empty op would build garbage instead of failing.
          if (error != nullptr) {
            *error = "the binary operator has no infix spelling";
          }
          return false;
      }
      *expression = "(" + left + " " + op + " " + right + ")";
      return true;
    }

    bool operator()(const CallData& /*data*/) const {
      return GLSLOperatorEmitter::EmitCall(program, names, id, expression, error, language);
    }

    bool operator()(const SampleData& data) const {
      if (data.args.size() != 2) {
        return Fail(error, "a texture sample needs a sampler and a coordinate");
      }
      std::string sampler = {};
      std::string coord = {};
      if (!ValueName(program, names, data.args[0], &sampler, error, language) ||
          !GLSLOperatorEmitter::EmitValue(program, names, data.args[1], &coord, error, language)) {
        return false;
      }
      if (data.samplerType == SLType::Texture2DRectSampler ||
          data.samplerType == SLType::TextureExternalSampler) {
        // The rect and external readers take the sampler and coordinate alone: no subset clamp and
        // no swizzle code. The channel selection they cannot carry rides as a suffix, which is how
        // the text route spells the same read.
        const char* reader = data.samplerType == SLType::Texture2DRectSampler
                                 ? "tgfxTextureSampleRect"
                                 : "tgfxTextureSampleExternal";
        *expression = std::string(CallSymbolName(language, reader)) + "(" + sampler + ", " + coord +
                      ")" + ReadSwizzleSuffix(data.swizzleCode);
        return true;
      }
      // A plain sample (no swizzle code recorded) reads the sampler's own channels, which the
      // shared reader expresses with the identity swizzle code. The caller has already clamped the
      // coordinate to the draw and strict subsets, so the read itself carries no subset.
      const int32_t swizzleCode = data.swizzleCode < 0 ? 0 : data.swizzleCode;
      // The languages that address the texture and the sampler state as two separate resources
      // take the pair; a combined-sampler language keeps the single name.
      const std::string samplerArguments = SamplerCallArguments(language, sampler);
      *expression = std::string(CallSymbolName(language, "tgfxTextureSample")) + "(" +
                    samplerArguments + ", " + coord + ", " + std::to_string(swizzleCode) + ")";
      return true;
    }

    bool operator()(const BuiltinData& data) const {
      *expression = ValueBuiltinName(language, data.builtin);
      return true;
    }

    // A constant prints through its value, never as an expression.
    bool operator()(const FloatConstantData& /*payload*/) const {
      return Fail(error, "a constant must be named through its value");
    }

    bool operator()(const IntConstantData& /*payload*/) const {
      return Fail(error, "a constant must be named through its value");
    }
  };
  return VisitExpr(expr, PayloadPrinter{program, names, expr, id, language, expression, error});
}

}  // namespace

bool GLSLOperatorEmitter::EmitCall(const ProgramIR& program, const ValueNames& names,
                                   ValueID result, std::string* expression, std::string* error,
                                   ShaderLibraryLanguage language) {
  if (expression == nullptr) {
    return Fail(error, "the output expression is null");
  }
  if (result == INVALID_VALUE_ID || result >= program.values.size()) {
    return Fail(error, "the call result has an invalid value");
  }
  const auto& value = program.values[result];
  if (value.definingExpr == INVALID_EXPR_ID || value.definingExpr >= program.exprs.size()) {
    return Fail(error, "the call result has no defining expression");
  }
  const auto& call = program.exprs[value.definingExpr];
  const auto* callData = ExprData<CallData>(call);
  if (callData == nullptr) {
    return Fail(error, "the value is not defined by an operator call");
  }
  const auto* desc = FindOperator(callData->op);
  const auto& callArgs = callData->args;
  if (desc == nullptr || desc->glslSymbol == nullptr) {
    return Fail(error, "the operator has no GLSL symbol");
  }
  if (callArgs.size() != desc->params.size()) {
    return Fail(error, "the operator argument count does not match the manifest");
  }

  std::string out = CallSymbolName(language, desc->glslSymbol);
  out += "(";
  for (size_t index = 0; index < callArgs.size(); ++index) {
    std::string argument = {};
    // An argument with a defining expression prints the expression inline: the IR printer route
    // has no named staging local for it, and a bare debug name would be undeclared there. Resource
    // and named values keep their names, which the text route declares.
    if (!EmitValue(program, names, callArgs[index], &argument, error, language)) {
      return false;
    }
    // A sampler argument is one value in the IR while the languages that address the texture and
    // the sampler state separately spell it as a pair at the call site.
    for (const auto& sampler : program.interface.samplers) {
      if (sampler.name == argument) {
        argument = SamplerCallArguments(language, argument);
        break;
      }
    }
    if (index != 0) {
      out += ", ";
    }
    out += argument;
  }
  out += ")";
  *expression = std::move(out);
  return true;
}

bool GLSLOperatorEmitter::EmitValue(const ProgramIR& program, const ValueNames& names,
                                    ValueID value, std::string* expression, std::string* error,
                                    ShaderLibraryLanguage language) {
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    return Fail(error, "the value has an invalid id");
  }
  const auto kind = program.values[value].kind;
  if (kind == IRValueKind::Expr) {
    return EmitExpression(program, names, value, expression, error, language);
  }
  return ValueName(program, names, value, expression, error, language);
}

}  // namespace tgfx
