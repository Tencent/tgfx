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

#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// The component count the type rules reason about: one to four for a scalar or vector, the
/// element count for a matrix, and zero for the types that never take part in component arithmetic.
size_t TypeWidth(SLType type);

/// The scalar family of the type.
TypeFamily FamilyOf(SLType type);

/// The scalar or vector type of one family at the given width, or Void outside one to four.
SLType VectorTypeOf(TypeFamily family, size_t width);

/// Parses a swizzle spelling such as "xy" or "rgba". Returns false for an unknown letter or a
/// spelling longer than four components instead of truncating it.
bool ParseSwizzleMask(const std::string& spelling, SwizzleMask* mask);

/// Named DSL masks and runtime spellings must select existing components.
constexpr bool SwizzleFits(SwizzleMask mask, size_t width) {
  if (mask.count == 0 || mask.count > 4) {
    return false;
  }
  for (size_t i = 0; i < mask.count; ++i) {
    if (mask.components[i] >= width) {
      return false;
    }
  }
  return true;
}

/// Common arithmetic contract for typed expressions and dynamic IR. Void denotes an illegal pair.
constexpr SLType BinaryResult(IRBinaryOp op, SLType left, SLType right) {
  const auto& a = SLTypeInfoOf(left);
  const auto& b = SLTypeInfoOf(right);
  if (a.family == TypeFamily::None || a.family != b.family) {
    return SLType::Void;
  }
  if (a.family == TypeFamily::Int && (left != SLType::Int || right != left)) {
    return SLType::Void;
  }
  if (a.dimension || b.dimension) {
    if (op != IRBinaryOp::Mul) {
      return SLType::Void;
    }
    if (left == right || right == SLType::Float) {
      return left;
    }
    if (left == SLType::Float) {
      return right;
    }
    if (a.dimension && a.dimension == b.components) {
      return right;
    }
    if (b.dimension && b.dimension == a.components) {
      return left;
    }
    return SLType::Void;
  }
  switch (op) {
    case IRBinaryOp::Mul:
    case IRBinaryOp::Div:
      if (a.components == 1) {
        return right;
      }
      if (b.components == 1) {
        return left;
      }
      [[fallthrough]];
    case IRBinaryOp::Add:
    case IRBinaryOp::Sub:
    case IRBinaryOp::Min:
    case IRBinaryOp::Max:
      return left == right ? left : SLType::Void;
  }
  return SLType::Void;
}

/// Checks one binary operation and writes the type its operands produce.
bool TypeCheckBinary(IRBinaryOp op, SLType left, SLType right, SLType* result, std::string* error);

/// Checks a component selection against its operand and writes the selected type.
bool TypeCheckSwizzle(SLType source, const SwizzleMask& mask, SLType* result, std::string* error);

/// Checks a constructor: one scalar splats, otherwise the operands must flatten to the target.
bool TypeCheckConstruct(SLType target, const std::vector<SLType>& operands, std::string* error);

/// Checks a numeric conversion: matching widths with one integer side and one float side.
bool TypeCheckConvert(SLType source, SLType target, std::string* error);

/// Checks a texture read and writes its result type.
bool TypeCheckSample(SLType sampler, SLType coordinate, SLType* result, std::string* error);

/// Checks a call's argument types against the operator's declared parameters.
bool TypeCheckCall(const OperatorDesc& desc, const ProgramIR& program, NodeOperands args,
                   std::string* error);

/// Checks that a loop's initial value, bound and step are all int.
bool TypeCheckLoopHeader(SLType init, SLType bound, SLType step, std::string* error);

/// Checks that a branch test compares two values of one numeric type. A matrix is refused: it has
/// no single answer to whether it equals another, and the languages spell its comparison apart.
bool TypeCheckBranchTest(SLType left, SLType right, std::string* error);

}  // namespace tgfx
