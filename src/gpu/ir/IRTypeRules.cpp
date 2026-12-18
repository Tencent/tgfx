///////////////////////////////////////////////////////////////////////////////////////////////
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
///////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

size_t MatrixDimensionOf(SLType type) {
  return SLTypeInfoOf(type).dimension;
}

std::string NumberOf(SLType type) {
  return SLTypeName(type);
}

bool IsSampler(SLType type) {
  return SLTypeInfoOf(type).sampler;
}

}  // namespace

size_t TypeWidth(SLType type) {
  const auto components = SLTypeComponentCount(type);
  if (components != 0) {
    return components;
  }
  const auto dimension = MatrixDimensionOf(type);
  return dimension * dimension;
}

TypeFamily FamilyOf(SLType type) {
  return SLTypeInfoOf(type).family;
}

SLType VectorTypeOf(TypeFamily family, size_t width) {
  if (width < 1 || width > 4) {
    return SLType::Void;
  }
  if (family == TypeFamily::Bool) {
    switch (width) {
      case 1:
        return SLType::Bool;
      case 2:
        return SLType::Bool2;
      case 3:
        return SLType::Bool3;
      default:
        return SLType::Bool4;
    }
  }
  if (family == TypeFamily::Unsigned) {
    switch (width) {
      case 1:
        return SLType::Uint;
      case 2:
        return SLType::Uint2;
      case 3:
        return SLType::Uint3;
      default:
        return SLType::Uint4;
    }
  }
  if (family == TypeFamily::Int) {
    switch (width) {
      case 1:
        return SLType::Int;
      case 2:
        return SLType::Int2;
      case 3:
        return SLType::Int3;
      default:
        return SLType::Int4;
    }
  }
  if (family == TypeFamily::Float) {
    switch (width) {
      case 1:
        return SLType::Float;
      case 2:
        return SLType::Float2;
      case 3:
        return SLType::Float3;
      default:
        return SLType::Float4;
    }
  }
  return SLType::Void;
}

bool ParseSwizzleMask(const std::string& spelling, SwizzleMask* mask) {
  if (mask == nullptr || spelling.empty() || spelling.size() > 4) {
    return false;
  }
  SwizzleMask parsed = {};
  for (const char character : spelling) {
    uint8_t component = 0;
    switch (character) {
      case 'x':
      case 'r':
        component = 0;
        break;
      case 'y':
      case 'g':
        component = 1;
        break;
      case 'z':
      case 'b':
        component = 2;
        break;
      case 'w':
      case 'a':
        component = 3;
        break;
      default:
        return false;
    }
    parsed.components[parsed.count++] = component;
  }
  *mask = parsed;
  return true;
}

bool TypeCheckBinary(IRBinaryOp op, SLType left, SLType right, SLType* result, std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the binary result type is null");
  }
  const auto leftFamily = FamilyOf(left);
  const auto rightFamily = FamilyOf(right);
  if (leftFamily == TypeFamily::None) {
    return Fail(error, "operand 0 of the binary operation is not a number");
  }
  if (rightFamily == TypeFamily::None) {
    return Fail(error, "operand 1 of the binary operation is not a number");
  }
  if (leftFamily != rightFamily) {
    return Fail(error, "operand 1 of the binary operation mixes an integer with a float value");
  }
  if (leftFamily == TypeFamily::Unsigned) {
    // Two unsigned operands of one type: a scalar uint or a vector of one width.
    if (left != right || SLTypeComponentCount(left) == 0) {
      return Fail(error, "an unsigned binary operation takes two operands of one uint type, not " +
                             NumberOf(left) + " and " + NumberOf(right));
    }
    *result = left;
    return true;
  }
  if (leftFamily == TypeFamily::Int) {
    // Two integer operands of one type: a scalar int or a vector of one width.
    if (left != right || SLTypeComponentCount(left) == 0) {
      return Fail(error, "an integer binary operation takes two operands of one int type, not " +
                             NumberOf(left) + " and " + NumberOf(right));
    }
    *result = left;
    return true;
  }
  if (op == IRBinaryOp::Rem || op == IRBinaryOp::BitAnd || op == IRBinaryOp::BitOr ||
      op == IRBinaryOp::BitXor || op == IRBinaryOp::ShiftLeft || op == IRBinaryOp::ShiftRight) {
    return Fail(error, "the remainder, bitwise and shift operations take two int scalars");
  }
  if (op == IRBinaryOp::Div && (MatrixDimensionOf(left) != 0 || MatrixDimensionOf(right) != 0)) {
    return Fail(error, "a matrix takes no division");
  }
  if (op == IRBinaryOp::Min || op == IRBinaryOp::Max) {
    if (left != right) {
      return Fail(error, "operand 1 of a min or max is " + NumberOf(right) + ", expected " +
                             NumberOf(left));
    }
    if (MatrixDimensionOf(left) != 0) {
      return Fail(error, "a min or max takes no matrix operand");
    }
    *result = left;
    return true;
  }
  if (op == IRBinaryOp::Add || op == IRBinaryOp::Sub) {
    // A sum or a difference has no scalar operand form in GLSL: the two sides must match, while a
    // product or a quotient may widen a scalar to the vector it meets.
    if (left != right) {
      return Fail(error, "operand 1 of the binary operation is " + NumberOf(right) + ", expected " +
                             NumberOf(left));
    }
    *result = left;
    return true;
  }
  if (left == right) {
    *result = left;
    return true;
  }
  if (SLTypeComponentCount(left) == 1 && SLTypeComponentCount(right) > 1) {
    *result = right;
    return true;
  }
  if (SLTypeComponentCount(right) == 1 && SLTypeComponentCount(left) > 1) {
    *result = left;
    return true;
  }
  const auto leftDimension = MatrixDimensionOf(left);
  if (leftDimension != 0 && SLTypeComponentCount(right) == leftDimension) {
    *result = right;
    return true;
  }
  const auto rightDimension = MatrixDimensionOf(right);
  if (rightDimension != 0 && SLTypeComponentCount(left) == rightDimension) {
    *result = left;
    return true;
  }
  if (leftDimension != 0 && SLTypeComponentCount(right) == 1) {
    *result = left;
    return true;
  }
  if (rightDimension != 0 && SLTypeComponentCount(left) == 1) {
    *result = right;
    return true;
  }
  return Fail(error, "operand 1 of the binary operation is " + NumberOf(right) + ", expected " +
                         NumberOf(left));
}

bool TypeCheckCompare(IRCompareOp op, SLType left, SLType right, SLType* result,
                      std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the comparison result type is null");
  }
  if (left != right) {
    return Fail(error, "a comparison takes two operands of one type, not " + NumberOf(left) +
                           " and " + NumberOf(right));
  }
  const auto family = FamilyOf(left);
  if (family != TypeFamily::Float && family != TypeFamily::Int && family != TypeFamily::Bool &&
      family != TypeFamily::Unsigned) {
    return Fail(error, "a comparison takes numbers or bools, not " + NumberOf(left));
  }
  const auto width = SLTypeComponentCount(left);
  if (width == 0) {
    return Fail(error, "a comparison takes scalars or vectors, not " + NumberOf(left));
  }
  // Booleans order in no language, so only equality reads them.
  if (family == TypeFamily::Bool && op != IRCompareOp::Equal && op != IRCompareOp::NotEqual) {
    return Fail(error, "a bool is compared for equality only");
  }
  *result = VectorTypeOf(TypeFamily::Bool, width);
  return true;
}

bool TypeCheckLogical(IRLogicalOp op, const std::vector<SLType>& operands, SLType* result,
                      std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the connective result type is null");
  }
  const size_t arity = op == IRLogicalOp::Not ? 1 : 2;
  if (operands.size() != arity) {
    return Fail(error, "the connective takes " + std::to_string(arity) + " operand(s)");
  }
  const auto type = operands[0];
  if (FamilyOf(type) != TypeFamily::Bool) {
    return Fail(error, "the connective takes bool operands, not " + NumberOf(type));
  }
  if (arity == 2 && operands[1] != type) {
    return Fail(error, "operand 1 of the connective is " + NumberOf(operands[1]) + ", expected " +
                           NumberOf(type));
  }
  *result = type;
  return true;
}

bool TypeCheckDerivative(SLType operand, SLType* result, std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the derivative result type is null");
  }
  if (FamilyOf(operand) != TypeFamily::Float || SLTypeComponentCount(operand) == 0) {
    return Fail(error, "a derivative takes a float scalar or vector, not " + NumberOf(operand));
  }
  *result = operand;
  return true;
}

bool TypeCheckMath(IRMathOp op, const std::vector<SLType>& operands, SLType* result,
                   std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the math result type is null");
  }
  if (op == IRMathOp::Mat3FromMat4) {
    if (operands.size() != 1) {
      return Fail(error, "the matrix narrowing takes one operand");
    }
    if (operands[0] != SLType::Float4x4) {
      return Fail(error, "the matrix narrowing takes a mat4 operand, not " + NumberOf(operands[0]));
    }
    *result = SLType::Float3x3;
    return true;
  }
  const size_t arity = op == IRMathOp::Atan2 || op == IRMathOp::Pow        ? 2
                       : op == IRMathOp::SmoothStep || op == IRMathOp::Mix ? 3
                                                                           : 1;
  if (operands.size() != arity) {
    return Fail(error, "the math operation takes " + std::to_string(arity) + " operand(s)");
  }
  // The value decides the shape: the first operand, except for smoothstep where the value comes
  // last and its two edges may be scalars.
  const auto type = operands[op == IRMathOp::SmoothStep ? 2 : 0];
  if (FamilyOf(type) != TypeFamily::Float) {
    return Fail(error, "the math operation takes a float operand, not " + NumberOf(type));
  }
  if (MatrixDimensionOf(type) != 0) {
    return Fail(error, "the math operation takes no matrix operand");
  }
  for (size_t index = 1; index < arity; ++index) {
    // The operands after the first match it, or are a scalar the operation widens to it.
    if (operands[index] != type && operands[index] != SLType::Float) {
      return Fail(error, "operand " + std::to_string(index) + " of the math operation is " +
                             NumberOf(operands[index]) + ", expected " + NumberOf(type) +
                             " or a float");
    }
  }
  *result = type;
  return true;
}

bool TypeCheckSwizzle(SLType source, const SwizzleMask& mask, SLType* result, std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the swizzle result type is null");
  }
  const auto width = SLTypeComponentCount(source);
  if (width == 0) {
    return Fail(error, "a swizzle needs a scalar or vector operand, not " + NumberOf(source));
  }
  if (mask.count == 0 || mask.count > 4) {
    return Fail(error, "a swizzle selects one to four components");
  }
  for (size_t index = 0; index < mask.count; ++index) {
    if (static_cast<size_t>(mask.components[index]) >= width) {
      return Fail(error, "a swizzle reads a component the operand does not have");
    }
  }
  // A half operand selects into the float vector of the same width: the body spellings carry the
  // float and int families only, so the expression cannot stay half typed.
  *result = VectorTypeOf(FamilyOf(source), mask.count);
  return true;
}

bool TypeCheckConstruct(SLType target, const std::vector<SLType>& operands, std::string* error) {
  const auto family = FamilyOf(target);
  const auto targetWidth = TypeWidth(target);
  if (family == TypeFamily::None || targetWidth == 0) {
    return Fail(error, "a constructor needs a numeric target type");
  }
  if (operands.empty()) {
    return Fail(error, "a construct expression has no arguments");
  }
  for (size_t index = 0; index < operands.size(); ++index) {
    if (FamilyOf(operands[index]) != family) {
      return Fail(error, "operand " + std::to_string(index) +
                             " of the constructor mixes an integer with a float value");
    }
    if (TypeWidth(operands[index]) == 0) {
      return Fail(error, "operand " + std::to_string(index) + " of the constructor has no number");
    }
  }
  const auto dimension = MatrixDimensionOf(target);
  if (dimension != 0) {
    // A matrix has two portable spellings only: one scalar per component, or one vector per
    // column. A single scalar means a diagonal matrix in GLSL but is not a matrix constructor the
    // other backends agree on, and mixing the two forms leaves the column boundaries to each
    // backend's own rules.
    bool scalarForm = operands.size() == dimension * dimension;
    bool columnForm = operands.size() == dimension;
    for (const auto operand : operands) {
      scalarForm = scalarForm && TypeWidth(operand) == 1;
      columnForm = columnForm && SLTypeComponentCount(operand) == dimension;
    }
    if (!scalarForm && !columnForm) {
      return Fail(error, "a matrix constructor takes its columns or one scalar per component");
    }
    return true;
  }
  if (operands.size() == 1 && TypeWidth(operands[0]) == 1) {
    return true;
  }
  size_t supplied = 0;
  for (const auto operand : operands) {
    supplied += TypeWidth(operand);
  }
  if (supplied != targetWidth) {
    std::string types = {};
    for (const auto operand : operands) {
      if (!types.empty()) {
        types += ", ";
      }
      types += NumberOf(operand);
    }
    return Fail(error, "the constructor takes " + std::to_string(targetWidth) +
                           " components but its operands supply " + std::to_string(supplied) +
                           " (" + types + ")");
  }
  return true;
}

bool TypeCheckConvert(SLType source, SLType target, std::string* error) {
  const auto sourceFamily = FamilyOf(source);
  const auto targetFamily = FamilyOf(target);
  if (sourceFamily == TypeFamily::None) {
    return Fail(error, "a conversion source is not a number");
  }
  if (targetFamily == TypeFamily::None) {
    return Fail(error, "a conversion target is not a number");
  }
  if (sourceFamily == targetFamily) {
    return Fail(error, "a conversion needs two different families, not two " +
                           std::string(sourceFamily == TypeFamily::Bool       ? "bools"
                                       : sourceFamily == TypeFamily::Int      ? "ints"
                                       : sourceFamily == TypeFamily::Unsigned ? "uints"
                                                                              : "floats"));
  }
  // A conversion keeps its width: int and float convert component by component, and a bool
  // converts one scalar at a time (a bool vector is built component by component by the caller).
  if (TypeWidth(source) != TypeWidth(target) || TypeWidth(source) == 0) {
    return Fail(error, "a conversion keeps the width of its operand");
  }
  if ((sourceFamily == TypeFamily::Bool || targetFamily == TypeFamily::Bool) &&
      TypeWidth(source) != 1) {
    return Fail(error, "a bool converts as a scalar");
  }
  return true;
}

bool TypeCheckSample(SLType sampler, SLType coordinate, SLType* result, std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the texture read result type is null");
  }
  if (!IsSampler(sampler)) {
    return Fail(error, "a texture read needs a sampler operand, not " + NumberOf(sampler));
  }
  if (coordinate != SLType::Float2) {
    return Fail(error, "a texture read needs a float2 coordinate, not " + NumberOf(coordinate));
  }
  *result = SLType::Float4;
  return true;
}

bool TypeCheckSampleLod(SLType sampler, SLType coordinate, SLType level, SLType* result,
                        std::string* error) {
  if (!TypeCheckSample(sampler, coordinate, result, error)) {
    return false;
  }
  if (level != SLType::Float) {
    return Fail(error, "an explicit-level read needs a float level, not " + NumberOf(level));
  }
  return true;
}

bool TypeCheckSampleGrad(SLType sampler, SLType coordinate, SLType dPdx, SLType dPdy,
                         SLType* result, std::string* error) {
  if (!TypeCheckSample(sampler, coordinate, result, error)) {
    return false;
  }
  if (dPdx != SLType::Float2 || dPdy != SLType::Float2) {
    return Fail(error, "a gradient read needs two float2 gradients, not " + NumberOf(dPdx) +
                           " and " + NumberOf(dPdy));
  }
  return true;
}

bool TypeCheckTextureSize(SLType sampler, SLType level, SLType* result, std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the texture size result type is null");
  }
  if (!IsSampler(sampler)) {
    return Fail(error, "a texture size query needs a sampler operand, not " + NumberOf(sampler));
  }
  if (level != SLType::Int) {
    return Fail(error, "a texture size query needs an int level, not " + NumberOf(level));
  }
  *result = SLType::Int2;
  return true;
}

bool TypeCheckImageFetch(SLType sampler, SLType coordinate, SLType level, SLType* result,
                         std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the texel read result type is null");
  }
  if (!IsSampler(sampler)) {
    return Fail(error, "a texel read needs a sampler operand, not " + NumberOf(sampler));
  }
  if (coordinate != SLType::Int2) {
    return Fail(error, "a texel read needs an int2 coordinate, not " + NumberOf(coordinate));
  }
  if (level != SLType::Int) {
    return Fail(error, "a texel read needs an int level, not " + NumberOf(level));
  }
  *result = SLType::Float4;
  return true;
}

bool TypeCheckCall(const OperatorDesc& desc, const std::vector<SLType>& argTypes,
                   std::string* error) {
  const std::string name = desc.debugName != nullptr ? desc.debugName : "?";
  if (argTypes.size() != desc.params.size()) {
    return Fail(error, "the operator '" + name + "' takes " + std::to_string(desc.params.size()) +
                           " arguments but the call passes " + std::to_string(argTypes.size()));
  }
  for (size_t index = 0; index < argTypes.size(); ++index) {
    if (argTypes[index] != desc.params[index].type) {
      return Fail(error, "argument " + std::to_string(index) + " of '" + name + "' is " +
                             NumberOf(argTypes[index]) + ", expected " +
                             NumberOf(desc.params[index].type));
    }
  }
  return true;
}

bool TypeCheckLoopHeader(SLType init, SLType bound, SLType step, std::string* error) {
  if (init != SLType::Int) {
    return Fail(error, "a for loop header needs an integer initial value");
  }
  if (bound != SLType::Int) {
    return Fail(error, "a for loop header needs an integer bound");
  }
  if (step != SLType::Int) {
    return Fail(error, "a for loop header needs an integer step");
  }
  return true;
}

bool TypeCheckBranchTest(SLType left, SLType right, std::string* error) {
  if (FamilyOf(left) == TypeFamily::None || FamilyOf(right) == TypeFamily::None) {
    return Fail(error, "a branch test compares two numbers");
  }
  if (left != right) {
    return Fail(error, "a branch test compares two values of one type");
  }
  if (MatrixDimensionOf(left) != 0) {
    return Fail(error, "a branch test takes no matrix");
  }
  return true;
}

bool TypeCheckAssign(SLType dstType, const SwizzleMask& swizzle, SLType srcType,
                     std::string* error) {
  auto selected = dstType;
  if (swizzle.count != 0) {
    selected = SLType::Void;
    if (!TypeCheckSwizzle(dstType, swizzle, &selected, error)) {
      return false;
    }
    for (size_t index = 0; index < swizzle.count; ++index) {
      for (size_t other = index + 1; other < swizzle.count; ++other) {
        if (swizzle.components[index] == swizzle.components[other]) {
          return Fail(error, "an assignment writes one component twice");
        }
      }
    }
  }
  if (FamilyOf(selected) != FamilyOf(srcType)) {
    return Fail(error, "an assignment mixes an integer with a float value");
  }
  if (TypeWidth(selected) != TypeWidth(srcType)) {
    return Fail(error, "an assignment writes " + std::to_string(TypeWidth(srcType)) +
                           " components into " + std::to_string(TypeWidth(selected)));
  }
  return true;
}

}  // namespace tgfx
