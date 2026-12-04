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
#include <utility>

namespace tgfx {
namespace {

bool Fail(std::string* error, std::string message) {
  if (error != nullptr) {
    *error = std::move(message);
  }
  return false;
}

size_t MatrixDimensionOf(SLType type) {
  switch (type) {
    case SLType::Float2x2:
      return 2;
    case SLType::Float3x3:
      return 3;
    case SLType::Float4x4:
      return 4;
    default:
      return 0;
  }
}

std::string NumberOf(SLType type) {
  return std::to_string(static_cast<int>(type));
}

bool IsSampler(SLType type) {
  return type == SLType::Texture2DSampler || type == SLType::Texture2DRectSampler ||
         type == SLType::TextureExternalSampler;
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
  switch (type) {
    case SLType::Float:
    case SLType::Float2:
    case SLType::Float3:
    case SLType::Float4:
    case SLType::Float2x2:
    case SLType::Float3x3:
    case SLType::Float4x4:
    case SLType::Half:
    case SLType::Half2:
    case SLType::Half3:
    case SLType::Half4:
      return TypeFamily::Float;
    case SLType::Int:
    case SLType::Int2:
    case SLType::Int3:
    case SLType::Int4:
      return TypeFamily::Int;
    default:
      return TypeFamily::None;
  }
}

SLType VectorTypeOf(TypeFamily family, size_t width) {
  if (width < 1 || width > 4) {
    return SLType::Void;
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
  if (leftFamily == TypeFamily::Int) {
    if (left != SLType::Int || right != SLType::Int) {
      return Fail(error, "an integer binary operation takes two int scalars");
    }
    *result = SLType::Int;
    return true;
  }
  if (op == IRBinaryOp::Min || op == IRBinaryOp::Max) {
    if (left != right) {
      return Fail(error, "operand 1 of a min or max is " + NumberOf(right) + ", expected " +
                             NumberOf(left));
    }
    if (SLTypeComponentCount(left) < 2) {
      return Fail(error, "a min or max takes two float vectors");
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
  return Fail(error, "operand 1 of the binary operation is " + NumberOf(right) + ", expected " +
                         NumberOf(left));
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
  *result = VectorTypeOf(FamilyOf(source), mask.count);
  if (*result == SLType::Void) {
    return Fail(error, "a swizzle of a half value has no body type");
  }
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
  if (operands.size() == 1 && TypeWidth(operands[0]) == 1) {
    return true;
  }
  size_t supplied = 0;
  for (const auto operand : operands) {
    supplied += TypeWidth(operand);
  }
  if (supplied != targetWidth) {
    return Fail(error, "the constructor takes " + std::to_string(targetWidth) +
                           " components but its operands supply " + std::to_string(supplied));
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
    return Fail(error, "a conversion needs one integer side and one float side");
  }
  if (TypeWidth(source) != TypeWidth(target)) {
    return Fail(error, "a conversion needs matching component counts");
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

bool TypeCheckTernary(IRTernaryOp op, SLType value, SLType low, SLType high, SLType* result,
                      std::string* error) {
  if (result == nullptr) {
    return Fail(error, "the ternary result type is null");
  }
  if (op != IRTernaryOp::Clamp) {
    return Fail(error, "the ternary operator has no type rule yet");
  }
  if (FamilyOf(value) != TypeFamily::Float) {
    return Fail(error, "a clamp needs a float value, not " + NumberOf(value));
  }
  for (const auto bound : {low, high}) {
    if (FamilyOf(bound) != TypeFamily::Float) {
      return Fail(error, "a clamp bound mixes an integer with a float value");
    }
    if (bound != value && bound != SLType::Float) {
      return Fail(error, "a clamp bound is " + NumberOf(bound) +
                             ", expected the value's type or its scalar");
    }
  }
  *result = value;
  return true;
}

bool TypeCheckAssign(SLType dstType, const std::string& swizzle, SLType srcType,
                     std::string* error) {
  auto selected = dstType;
  if (!swizzle.empty()) {
    SwizzleMask mask = {};
    if (!ParseSwizzleMask(swizzle, &mask)) {
      return Fail(error, "an assignment writes a component spelling the destination does not have");
    }
    selected = SLType::Void;
    if (!TypeCheckSwizzle(dstType, mask, &selected, error)) {
      return false;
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
