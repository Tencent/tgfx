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

/// The compile-time form: the mask resolves inside a constant expression, so a misspelled literal
/// fails the compile instead of the program. `spelling` must be a string literal, which is what
/// lets the length be a template parameter.
template <size_t N>
constexpr bool ParseSwizzleMask(const char (&spelling)[N], SwizzleMask* mask) {
  // N counts the terminating null, so one to four letters is N of two to five.
  if (mask == nullptr || N < 2 || N > 5) {
    return false;
  }
  SwizzleMask parsed = {};
  for (size_t index = 0; index + 1 < N; ++index) {
    uint8_t component = 0;
    switch (spelling[index]) {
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
bool TypeCheckCall(const OperatorDesc& desc, const std::vector<SLType>& argTypes,
                   std::string* error);

/// Checks that a loop's initial value, bound and step are all int.
bool TypeCheckLoopHeader(SLType init, SLType bound, SLType step, std::string* error);

/// Checks that a value of srcType can be written into a destination of dstType, narrowed to the
/// component spelling when one is given: the two sides must share a numeric family.
bool TypeCheckAssign(SLType dstType, const std::string& swizzle, SLType srcType,
                     std::string* error);

}  // namespace tgfx
