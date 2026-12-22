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
  *result = BinaryResult(op, left, right);
  if (*result != SLType::Void) {
    return true;
  }
  if (FamilyOf(left) != FamilyOf(right)) {
    return Fail(error, "operand 1 of the binary operation mixes an integer with a float value");
  }
  if (op == IRBinaryOp::Div && (MatrixDimensionOf(left) || MatrixDimensionOf(right))) {
    return Fail(error, "a matrix takes no division");
  }
  return Fail(error, "operand 1 of the binary operation is " + NumberOf(right) +
                         ", incompatible with " + NumberOf(left));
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
  if (!SwizzleFits(mask, width)) {
    return Fail(error, "a swizzle reads a component the operand does not have");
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
    if (MatrixDimensionOf(operand)) {
      return Fail(error, "a vector cannot flatten a matrix");
    }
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
  // The text printers spell a conversion of any width, but the SPIR-V builder emits only the
  // scalar forms: a vector conversion that passed here would fail on Vulkan at draw time instead
  // of at build time.
  if (TypeWidth(source) != 1 || TypeWidth(target) != 1) {
    return Fail(error, "only a scalar converts between float and int");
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

bool TypeCheckCall(const OperatorDesc& desc, const ProgramIR& program, NodeOperands args,
                   std::string* error) {
  const char* name = desc.debugName != nullptr ? desc.debugName : "?";
  if (args.size() != desc.params.size()) {
    return Fail(error, std::string("the operator '") + name + "' takes " +
                           std::to_string(desc.params.size()) + " arguments but the call passes " +
                           std::to_string(args.size()));
  }
  for (size_t index = 0; index < args.size(); ++index) {
    if (program.values[args[index]].type != desc.params[index].type) {
      return Fail(error, "argument " + std::to_string(index) + " of '" + name + "' is " +
                             NumberOf(program.values[args[index]].type) + ", expected " +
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

}  // namespace tgfx
